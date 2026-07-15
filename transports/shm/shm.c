/*
 * This file is part of fss
 * Copyright (c) Qualcomm Innovation Center, Inc. All Rights Reserved.
 * Author: Mark Burton
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */

/*
 * shm.c — cross-process shared-memory FSS transport, built as a loadable
 * PLUGIN (fss/transport_abi.h).  See shm.h for the public contract and
 * docs/design/shm-transport.md for the design.
 *
 * v0.1: INLINE carriers only, SPSC, one directed channel per instance, named
 * POSIX semaphores as the doorbell.  Only atom BYTES cross the boundary — the
 * carrier's flat data region is memcpy'd into a shared ring slot and the peer
 * is signalled; no C/C++ object, no pointer, ever crosses (design §1).  The
 * carrier META travels too, but amortised: it is per-carrier-TYPE (keyed by id),
 * so the first sender of each id publishes it once into a shared meta table and
 * every later frame is just id + flat bytes — a conformant carrier (id + meta +
 * data) at no per-frame meta cost.  The
 * data copy is therefore a flat memcpy of a trivially-copyable region; a model
 * that hands the SHM path a non-memcpy-safe type (e.g. tlm_generic_payload,
 * whose virtual dtor makes it non-trivially-copyable) is rejected at the
 * C++ SHM-facing API's static_assert — this C core only sees the flat bytes.
 *
 * macOS primitives (proven by docs/design/exploration/shm-spike/shm_spike.c):
 *   - shm_open / ftruncate / mmap and sem_open / sem_post / sem_wait all live
 *     in libSystem — NO -lrt / -lpthread needed on macOS.
 *   - sem_init(pshared=1) is ENOSYS on macOS, so we use NAMED semaphores.
 *   - shm_unlink before shm_open(O_CREAT|O_EXCL) clears a stale name left by a
 *     crashed run (ENOENT on a fresh name is harmless).
 */
#include "shm.h"

#include "fss/carrier.h"
#include "fss/endpoint.h"
#include "fss/c/wire.h"   /* pointer-payload (fss:local-ptr) inlining across the boundary */
#include "fss/c/meta.h"   /* fss_meta_flatten: drop non_serializable atoms + re-hash to the flat id */

#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <semaphore.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

/* ── segment layout (design §3) ───────────────────────────────────────────── */

#define FSS_SHM_MAGIC      0x46535348u   /* "FSSH" */
#define FSS_SHM_VERSION    3u             /* v3: + a published-meta table (carry the carrier meta) */
#define FSS_SHM_RING_SIZE  256u          /* default slot count (power of two)   */
#define SLOT_DATA_CAP      512u          /* per-slot payload capacity (inline OR
                                          * a serialised pointer-carrier, e.g. a
                                          * TLM txn with its txn::Data inlined).
                                          * Must fit the widest control carrier
                                          * (fss_ctrl_instr, 288 B) too.         */

/* Published-meta table (design: a carrier IS id + meta + data, so SHM must
 * carry the meta to be conformant — see docs/spec/01-carrier.md).  But the meta
 * is per-carrier-TYPE (keyed by id), not per-frame, so it is published ONCE into
 * this shared region by the first sender of each id and reused thereafter — the
 * per-frame cost stays id + flat bytes.  Sized for a handful of carrier types on
 * a v0.1 SPSC channel; FSS_SHM_META_BYTES comfortably holds e.g. the can::frame
 * meta (~412 B). */
#define FSS_SHM_META_TYPES 8u
#define FSS_SHM_META_BYTES 2048u   /* holds e.g. the flat TLM meta (~1.1 KB) */

typedef struct {
    uint32_t magic;       /* 0x46535348 */
    uint32_t version;     /* 3 */
    uint32_t ring_size;   /* slot count (each ring) */
    uint32_t meta_count;  /* published meta entries (writer: the request sender) */
    uint64_t head;        /* request ring: writer increments; reader reads */
    uint64_t tail;        /* request ring: reader increments; writer reads */
    uint64_t reply_head;  /* reply ring: reader (receiver) increments       */
    uint64_t reply_tail;  /* reply ring: writer (sender) increments         */
    uint8_t  _pad2[16];   /* round the header to 64 bytes */
} shm_header_t;

/* One published carrier meta, addressed by carrier id. */
typedef struct {
    uint64_t id;                          /* carrier id (0 = empty)    */
    uint32_t size;                        /* meta byte count           */
    uint8_t  bytes[FSS_SHM_META_BYTES];   /* canonical CBOR meta       */
} meta_entry_t;

/* A request slot carries the carrier id + flat data bytes.  On the REPLY ring
 * the same struct also carries the receiver's status: a round-trip send writes
 * the request, the receiver mutates the flat bytes in place (e.g. a write-back
 * Status field) and echoes them back here along with the int it returned. */
typedef struct {
    uint64_t carrier_id;
    uint32_t data_size;
    int32_t  status;     /* reply ring: the receiver's return code (request ring: unused) */
    uint8_t  data[SLOT_DATA_CAP];
} slot_t;

/* ── artefact ABI (fss/artefact_abi.h) ────────────────────────────────────── */
/* open("<node>=<path>[@<inbound-endpoint>]") can now bring an artefact to life
 * locally (dlopen + fss_create) and wire its inbound endpoint as the receive
 * sink — the universal "a transport instantiates the artefact" path
 * (transport_abi.h / artefact_abi.h), the cross-process analogue of inproc's
 * open().  SHM still carries only atom BYTES across the boundary; the hosted
 * artefact runs in THIS (the receiver's) process. */
typedef fss_node_t     *(*fss_create_fn)      (fss_transport_t *, const char *);
typedef void            (*fss_destroy_fn)     (fss_node_t *);
typedef fss_endpoint_t *(*fss_get_endpoint_fn)(fss_node_t *, const char *);

/* ── per-transport state ──────────────────────────────────────────────────── */

typedef struct {
    fss_transport_t  transport;

    char             channel[256];
    int              is_creator;
    int              round_trip;   /* 1 = synchronous request/reply ring enabled */

    void            *map;          /* base of the mmap'd segment */
    size_t           map_size;
    shm_header_t    *hdr;
    slot_t          *slots;        /* request ring */
    slot_t          *reply_slots;  /* reply ring (round_trip only) */
    meta_entry_t    *metas;        /* published-meta table (after the rings) */

    sem_t           *sem_empty;    /* free request slots the writer may fill */
    sem_t           *sem_full;     /* ready request slots the reader may consume */
    sem_t           *sem_reply_empty;  /* free reply slots (round_trip)     */
    sem_t           *sem_reply_full;   /* ready replies the sender may take (round_trip) */

    char             shm_name[256];
    char             sem_empty_name[256];
    char             sem_full_name[256];
    char             sem_reply_empty_name[256];
    char             sem_reply_full_name[256];

    fss_endpoint_t  *sink;         /* receive delivery target (fss_shm_set_sink) */

    pthread_t        reader;
    int              reader_started;
    atomic_int       stop;         /* set on destroy to unblock the reader */

    fss_node_t      *open_sentinel;

    /* Hosted artefact (open("<node>=<path>[@<ep>]")); all NULL when open() took
     * the legacy sentinel form or a bare endpoint was wired via set_sink. */
    void                *art_dl;
    fss_destroy_fn       art_destroy;
    fss_get_endpoint_fn  art_get_endpoint;
    fss_node_t          *art_node;
} shm_state;

/* A non-null, non-dereferenced sentinel returned by open(): SHM does not load
 * artefacts, so there is no real node behind a "node" handle. */
static int g_open_sentinel;

/* ── name construction ────────────────────────────────────────────────────── */

static void make_names(shm_state *s, const char *channel)
{
    snprintf(s->channel,        sizeof(s->channel),        "%s", channel);
    snprintf(s->shm_name,       sizeof(s->shm_name),       "/fss_shm_%s",    channel);
    snprintf(s->sem_empty_name, sizeof(s->sem_empty_name), "/fss_sem_%s_e",  channel);
    snprintf(s->sem_full_name,  sizeof(s->sem_full_name),  "/fss_sem_%s_f",  channel);
    snprintf(s->sem_reply_empty_name, sizeof(s->sem_reply_empty_name), "/fss_sem_%s_re", channel);
    snprintf(s->sem_reply_full_name,  sizeof(s->sem_reply_full_name),  "/fss_sem_%s_rf", channel);
}

/* ── published-meta table ─────────────────────────────────────────────────── */

/* Sender side: publish a (flat) meta once under its (flat) id.  Scans the
 * (small) table; if absent and there is room, appends the entry and bumps
 * meta_count with a release store so the reader, which loads meta_count with
 * acquire, sees fully-written bytes.  Single writer (the request sender), so no
 * lock is needed.  No-op for an empty or over-size meta (the reader then
 * delivers meta_ptr=NULL). */
static void shm_publish_meta(shm_state *s, uint64_t id, const uint8_t *meta, uint32_t size)
{
    if (!meta || !size || size > FSS_SHM_META_BYTES) return;

    uint32_t n = atomic_load_explicit((_Atomic uint32_t *)&s->hdr->meta_count,
                                      memory_order_acquire);
    for (uint32_t i = 0; i < n; i++)
        if (s->metas[i].id == id) return;   /* already published */
    if (n >= FSS_SHM_META_TYPES) return;     /* table full */

    s->metas[n].size = size;
    memcpy(s->metas[n].bytes, meta, size);
    s->metas[n].id = id;
    atomic_store_explicit((_Atomic uint32_t *)&s->hdr->meta_count, n + 1,
                          memory_order_release);
}

/* Reader side: resolve an id to its published meta (bytes live in the mapped
 * segment, valid for the receive call's duration).  Returns NULL if unpublished. */
static const uint8_t *shm_resolve_meta(shm_state *s, uint64_t id, uint32_t *size_out)
{
    uint32_t n = atomic_load_explicit((_Atomic uint32_t *)&s->hdr->meta_count,
                                      memory_order_acquire);
    for (uint32_t i = 0; i < n; i++) {
        if (s->metas[i].id == id) { *size_out = s->metas[i].size; return s->metas[i].bytes; }
    }
    *size_out = 0;
    return NULL;
}

/* ── ring write (design §4: shm_send_fn / send_to share this) ─────────────── */

static int shm_write_slot(shm_state *s, fss_carrier_t *carrier)
{
    if (!carrier) return FSS_SEND_NO_RECEIVER;

    /* FLATTEN, then publish the FLAT meta under the FLAT id.  Crossing a boundary
     * drops every non_serializable atom (core::TypeId — the live-object marker)
     * and re-hashes, so the slot carries the flat id; a receiver therefore never
     * sees the live id and never casts flat bytes as a live object (mirrors
     * zenoh's build_frame).  A self-contained carrier (e.g. can::frame) flattens
     * to itself — same id, same meta. */
    uint64_t flat_id = carrier->id;
    if (carrier->meta_ptr && carrier->meta_size) {
        uint8_t flat_meta[FSS_SHM_META_BYTES];
        long fl = fss_meta_flatten(carrier->meta_ptr, carrier->meta_size,
                                   flat_meta, sizeof(flat_meta), &flat_id);
        if (fl < 0) {
            fprintf(stderr, "fss_shm: meta flatten failed (meta > %u?)\n", FSS_SHM_META_BYTES);
            return 3;
        }
        shm_publish_meta(s, flat_id, flat_meta, (uint32_t)fl);
    }

    /* A pointer-carrier (fss:local-ptr fields, e.g. a TLM txn's txn::Data) is
     * SERIALISED — its pointed-to bytes inlined — into the slot; a self-contained
     * carrier is a verbatim region copy.  Either way the slot holds a flat
     * payload bounded by SLOT_DATA_CAP.  (We serialise with the carrier's OWN
     * meta — real offsets + local-ptr fields — exactly as zenoh's frame_payload.) */
    int has_ptr = carrier->meta_ptr &&
                  fss_carrier_has_pointers(carrier->meta_ptr, carrier->meta_size);
    if (!has_ptr && carrier->data_size > SLOT_DATA_CAP) {
        fprintf(stderr, "fss_shm: carrier data_size %llu exceeds SLOT_DATA_CAP %u\n",
                (unsigned long long)carrier->data_size, SLOT_DATA_CAP);
        return 3;
    }

    if (sem_wait(s->sem_empty) < 0)            /* block if the ring is full */
        return FSS_SEND_UNBOUND;

    uint64_t head = atomic_load_explicit((_Atomic uint64_t *)&s->hdr->head,
                                         memory_order_relaxed);
    slot_t *slot = &s->slots[head % s->hdr->ring_size];

    slot->carrier_id = flat_id;
    slot->status     = 0;
    if (has_ptr) {
        long n = fss_carrier_serialize(carrier->meta_ptr, carrier->meta_size,
                                       carrier, slot->data, SLOT_DATA_CAP);
        if (n < 0) {
            fprintf(stderr, "fss_shm: serialize failed (payload > SLOT_DATA_CAP %u?)\n",
                    SLOT_DATA_CAP);
            sem_post(s->sem_empty);   /* release the slot we reserved */
            return 3;
        }
        slot->data_size = (uint32_t)n;
    } else {
        slot->data_size = (uint32_t)carrier->data_size;
        if (carrier->data_size && carrier->data_ptr)
            memcpy(slot->data, carrier->data_ptr, carrier->data_size);
    }

    /* release: the slot writes above must be visible before the reader, woken
     * by sem_post, observes the advanced head.  (The sem itself is also a
     * barrier; the atomic store documents the SPSC ordering intent.) */
    atomic_store_explicit((_Atomic uint64_t *)&s->hdr->head, head + 1,
                          memory_order_release);

    if (sem_post(s->sem_full) < 0)
        return FSS_SEND_UNBOUND;
    return FSS_SEND_OK;
}

/* Installed as local->send by bind() for a ONE-WAY channel; send_ctx is the
 * shm_state.  Fire-and-forget: no status from the peer, no write-back. */
static int shm_send_fn(void *send_ctx, fss_carrier_t *carrier)
{
    return shm_write_slot((shm_state *)send_ctx, carrier);
}

/* Installed as local->send by bind() for a ROUND-TRIP channel.  Writes the
 * request, then blocks on the reply ring until the receiver has handled it,
 * copies the receiver's (possibly mutated) bytes back over the caller's carrier
 * and returns the receiver's status.  This is the cross-process analogue of the
 * in-proc identity send = peer->receive: synchronous, two-way, with in-place
 * write-back (transport_abi.h "Return-path contract").  SPSC: one outstanding
 * request at a time. */
static int shm_request_reply(void *send_ctx, fss_carrier_t *carrier)
{
    shm_state *s = (shm_state *)send_ctx;
    int rc = shm_write_slot(s, carrier);
    if (rc != FSS_SEND_OK) return rc;

    if (sem_wait(s->sem_reply_full) < 0)       /* await the receiver's reply */
        return FSS_SEND_UNBOUND;

    uint64_t rt = atomic_load_explicit((_Atomic uint64_t *)&s->hdr->reply_tail,
                                       memory_order_relaxed);
    slot_t *rslot = &s->reply_slots[rt % s->hdr->ring_size];

    /* Write the receiver's (possibly mutated) bytes back over the caller's
     * ORIGINAL carrier, then read the status.  A pointer-carrier applies the
     * reply through the meta — read-data lands in the caller's own pointed-to
     * buffers, pointers preserved (the write-back half of the return-path
     * contract); a self-contained carrier copies the region verbatim. */
    if (carrier->meta_ptr &&
        fss_carrier_has_pointers(carrier->meta_ptr, carrier->meta_size)) {
        fss_carrier_apply_reply(carrier->meta_ptr, carrier->meta_size,
                                carrier, rslot->data, rslot->data_size);
    } else if (carrier->data_ptr && carrier->data_size) {
        uint32_t n = rslot->data_size;
        if (n > carrier->data_size) n = (uint32_t)carrier->data_size;
        memcpy(carrier->data_ptr, rslot->data, n);
    }
    int status = rslot->status;

    atomic_store_explicit((_Atomic uint64_t *)&s->hdr->reply_tail, rt + 1,
                          memory_order_release);
    sem_post(s->sem_reply_empty);              /* free the reply slot */
    return status;
}

/* ── reader thread (design §4) ────────────────────────────────────────────── */

static void *shm_reader(void *arg)
{
    shm_state *s = (shm_state *)arg;
    for (;;) {
        if (sem_wait(s->sem_full) < 0) {
            if (errno == EINTR) continue;
            break;
        }
        if (atomic_load_explicit(&s->stop, memory_order_acquire))
            break;   /* destroy posted sem_full once to release us */

        uint64_t tail = atomic_load_explicit((_Atomic uint64_t *)&s->hdr->tail,
                                             memory_order_relaxed);
        slot_t *slot = &s->slots[tail % s->hdr->ring_size];

        /* Reconstruct a local carrier.  Attach the published (flat) meta for this
         * id — so a meta-driven receiver (e.g. the SystemC binding) can map the
         * carrier, the same as in-proc / zenoh.  A pointer-carrier's slot bytes
         * are the SERIALISED form: DESERIALISE into local region+scratch (the
         * carrier's data home for this call) and repoint its local-ptr fields; a
         * self-contained carrier points straight into the slot.  The receive may
         * MUTATE these bytes in place (e.g. write back a Status field / read data);
         * on a round-trip channel we re-serialise and echo them back. */
        fss_carrier_t c;
        c.id        = slot->carrier_id;
        uint32_t meta_sz = 0;
        c.meta_ptr  = (void *)shm_resolve_meta(s, slot->carrier_id, &meta_sz);
        c.meta_size = meta_sz;

        uint8_t region[SLOT_DATA_CAP], scratch[SLOT_DATA_CAP];
        int has_ptr = c.meta_ptr && fss_carrier_has_pointers(c.meta_ptr, c.meta_size);
        if (has_ptr) {
            long rn = fss_carrier_deserialize(c.meta_ptr, c.meta_size,
                                              slot->data, slot->data_size,
                                              region, sizeof(region),
                                              scratch, sizeof(scratch));
            if (rn < 0) {
                fprintf(stderr, "fss_shm: deserialize failed\n");
                goto advance;   /* drop a malformed frame rather than deliver garbage */
            }
            c.data_ptr  = region;
            c.data_size = (uint64_t)rn;
        } else {
            c.data_ptr  = slot->data;
            c.data_size = slot->data_size;
        }

        int status = FSS_SEND_NO_RECEIVER;
        if (s->sink && s->sink->receive)
            status = s->sink->receive(s->sink->self, &c);

        if (s->round_trip) {
            /* Echo the (possibly mutated) carrier + status onto the reply ring,
             * unblocking the sender waiting in shm_request_reply.  Re-serialise a
             * pointer-carrier (the receiver may have written read-data into its
             * pointed-to bytes); copy the region verbatim otherwise. */
            if (sem_wait(s->sem_reply_empty) == 0) {
                uint64_t rh = atomic_load_explicit((_Atomic uint64_t *)&s->hdr->reply_head,
                                                   memory_order_relaxed);
                slot_t *rslot = &s->reply_slots[rh % s->hdr->ring_size];
                rslot->carrier_id = slot->carrier_id;
                rslot->status     = status;
                if (has_ptr) {
                    long rn = fss_carrier_serialize(c.meta_ptr, c.meta_size,
                                                    &c, rslot->data, SLOT_DATA_CAP);
                    rslot->data_size = (rn < 0) ? 0 : (uint32_t)rn;
                } else {
                    rslot->data_size = (uint32_t)c.data_size;
                    if (c.data_size)
                        memcpy(rslot->data, c.data_ptr, c.data_size);
                }
                atomic_store_explicit((_Atomic uint64_t *)&s->hdr->reply_head, rh + 1,
                                      memory_order_release);
                sem_post(s->sem_reply_full);
            }
        }

    advance:
        atomic_store_explicit((_Atomic uint64_t *)&s->hdr->tail, tail + 1,
                              memory_order_release);
        sem_post(s->sem_empty);   /* free the slot */
    }
    return NULL;
}

/* ── segment + semaphore setup ────────────────────────────────────────────── */

static int shm_setup(shm_state *s, const char *channel, int is_creator, int round_trip)
{
    make_names(s, channel);
    s->is_creator = is_creator;
    s->round_trip = round_trip;
    /* One ring for one-way; a second (reply) ring of equal size for round-trip;
     * plus the published-meta table at the tail of the segment. */
    size_t n_rings = round_trip ? 2u : 1u;
    s->map_size   = sizeof(shm_header_t)
                  + n_rings * (size_t)FSS_SHM_RING_SIZE * sizeof(slot_t)
                  + (size_t)FSS_SHM_META_TYPES * sizeof(meta_entry_t);

    int fd;
    if (is_creator) {
        /* Clear stale names from a crashed run, then create exclusively. */
        shm_unlink(s->shm_name);
        sem_unlink(s->sem_empty_name);
        sem_unlink(s->sem_full_name);
        sem_unlink(s->sem_reply_empty_name);
        sem_unlink(s->sem_reply_full_name);

        fd = shm_open(s->shm_name, O_CREAT | O_EXCL | O_RDWR, 0600);
        if (fd < 0) { perror("fss_shm: shm_open(create)"); return -1; }
        if (ftruncate(fd, (off_t)s->map_size) < 0) {
            perror("fss_shm: ftruncate");
            close(fd); shm_unlink(s->shm_name); return -1;
        }
    } else {
        /* Attacher: the segment may exist but not yet be ftruncate'd to full
         * size (mapping past EOF then touching it raises SIGBUS).  Require the
         * full size before mapping; otherwise fail so the caller retries. */
        fd = shm_open(s->shm_name, O_RDWR, 0600);
        if (fd < 0) return -1;          /* creator not ready — caller retries */
        struct stat st;
        if (fstat(fd, &st) < 0 || (size_t)st.st_size < s->map_size) {
            close(fd); return -1;       /* not sized yet — caller retries */
        }
    }

    s->map = mmap(NULL, s->map_size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    close(fd);
    if (s->map == MAP_FAILED) {
        perror("fss_shm: mmap");
        s->map = NULL;
        if (is_creator) shm_unlink(s->shm_name);
        return -1;
    }

    s->hdr   = (shm_header_t *)s->map;
    s->slots = (slot_t *)((uint8_t *)s->map + sizeof(shm_header_t));
    /* Reply ring (round_trip): immediately after the request ring. */
    s->reply_slots = round_trip ? &s->slots[FSS_SHM_RING_SIZE] : NULL;
    /* Published-meta table: immediately after the ring(s). */
    s->metas = (meta_entry_t *)&s->slots[n_rings * FSS_SHM_RING_SIZE];

    if (is_creator) {
        /* Initialise the header (magic published LAST, below) and create the
         * sems BEFORE publishing magic, so any attacher that observes magic is
         * guaranteed the sems already exist. */
        memset(s->hdr, 0, sizeof(*s->hdr));
        s->hdr->version   = FSS_SHM_VERSION;
        s->hdr->ring_size = FSS_SHM_RING_SIZE;
        /* head/tail/reply_head/reply_tail already zeroed */

        s->sem_empty = sem_open(s->sem_empty_name, O_CREAT | O_EXCL, 0600, FSS_SHM_RING_SIZE);
        s->sem_full  = sem_open(s->sem_full_name,  O_CREAT | O_EXCL, 0600, 0);
        if (round_trip) {
            s->sem_reply_empty = sem_open(s->sem_reply_empty_name, O_CREAT | O_EXCL, 0600, FSS_SHM_RING_SIZE);
            s->sem_reply_full  = sem_open(s->sem_reply_full_name,  O_CREAT | O_EXCL, 0600, 0);
        }
        if (s->sem_empty != SEM_FAILED && s->sem_full != SEM_FAILED
            && (!round_trip || (s->sem_reply_empty != SEM_FAILED
                                && s->sem_reply_full != SEM_FAILED))) {
            /* Publish: release-store magic after sems + header are in place. */
            atomic_store_explicit((_Atomic uint32_t *)&s->hdr->magic,
                                  FSS_SHM_MAGIC, memory_order_release);
        }
    } else {
        /* Spin (briefly) until the creator has published magic; the segment is
         * full-size already (checked above), so this read is safe. */
        uint32_t magic = 0;
        for (int i = 0; i < 2000; i++) {
            magic = atomic_load_explicit((_Atomic uint32_t *)&s->hdr->magic,
                                         memory_order_acquire);
            if (magic == FSS_SHM_MAGIC) break;
            struct timespec ts = { 0, 1000000L };   /* 1 ms */
            nanosleep(&ts, NULL);
        }
        if (magic != FSS_SHM_MAGIC || s->hdr->version != FSS_SHM_VERSION) {
            fprintf(stderr, "fss_shm: attach: header not ready (magic=0x%x ver=%u)\n",
                    s->hdr->magic, s->hdr->version);
            munmap(s->map, s->map_size); s->map = NULL; return -1;
        }
        /* magic implies the sems exist (creator created them first). */
        s->sem_empty = sem_open(s->sem_empty_name, 0);
        s->sem_full  = sem_open(s->sem_full_name,  0);
        if (round_trip) {
            s->sem_reply_empty = sem_open(s->sem_reply_empty_name, 0);
            s->sem_reply_full  = sem_open(s->sem_reply_full_name,  0);
        }
    }
    if (s->sem_empty == SEM_FAILED || s->sem_full == SEM_FAILED
        || (round_trip && (s->sem_reply_empty == SEM_FAILED
                           || s->sem_reply_full == SEM_FAILED))) {
        perror("fss_shm: sem_open");
        if (s->sem_empty != SEM_FAILED) sem_close(s->sem_empty);
        if (s->sem_full  != SEM_FAILED) sem_close(s->sem_full);
        if (s->sem_reply_empty && s->sem_reply_empty != SEM_FAILED) sem_close(s->sem_reply_empty);
        if (s->sem_reply_full  && s->sem_reply_full  != SEM_FAILED) sem_close(s->sem_reply_full);
        s->sem_empty = s->sem_full = NULL;
        s->sem_reply_empty = s->sem_reply_full = NULL;
        munmap(s->map, s->map_size); s->map = NULL;
        if (is_creator) { shm_unlink(s->shm_name);
                          sem_unlink(s->sem_empty_name); sem_unlink(s->sem_full_name);
                          sem_unlink(s->sem_reply_empty_name); sem_unlink(s->sem_reply_full_name); }
        return -1;
    }

    /* CRASH-SAFE NAME RECLAMATION (unlink-after-open).  Both sides now hold open
     * sem/shm fds, so the kernel objects live via those fds until every ref is
     * closed (which process death does automatically) — the NAMES are no longer
     * needed.  The attacher unlinks them here: once it has opened by name, the
     * creator (which published `magic` only after creating all sems) is guaranteed
     * to hold its fds, so removing the names breaks nothing.  After this the names
     * are gone from the system namespace, so a later CRASH or SIGKILL of either
     * process leaks NOTHING.  Without it, killed processes (e.g. a ctest-timed-out
     * cell) strand their pid-named sems until reboot, marching toward the system
     * `kern.posix.sem.max` cap → eventual sem_open ENOSPC.  Channel is SPSC (one
     * attacher), so no later opener needs the names.  Creator-side destroy still
     * unlinks (now a harmless ENOENT) as the backstop for the never-attached case. */
    if (!is_creator) {
        sem_unlink(s->sem_empty_name);
        sem_unlink(s->sem_full_name);
        if (round_trip) {
            sem_unlink(s->sem_reply_empty_name);
            sem_unlink(s->sem_reply_full_name);
        }
        shm_unlink(s->shm_name);
    }

    /* The reader thread is NOT spawned here.  In v0.1 the channel is
     * one-directional SPSC: only the RECEIVE side (the one that registers a
     * sink via fss_shm_set_sink) consumes sem_full and delivers.  Spawning a
     * reader on the sender too would let it steal sem_full posts and silently
     * drop frames.  So the reader starts lazily when a sink is installed. */
    return 0;
}

/* ── sink install (shared by fss_shm_set_sink and open() auto-wire) ───────── */

/* Register the receive delivery target and, since registering a sink marks this
 * instance as the RECEIVE side, start the reader thread (exactly one per SPSC
 * channel — see shm_setup).  Idempotent: a second call won't spawn a second
 * reader. */
static void shm_install_sink(shm_state *s, fss_endpoint_t *sink)
{
    s->sink = sink;
    if (sink && s->map && !s->reader_started) {
        if (pthread_create(&s->reader, NULL, shm_reader, s) == 0)
            s->reader_started = 1;
        else
            perror("fss_shm: pthread_create");
    }
}

/* ── vtable ───────────────────────────────────────────────────────────────── */

/* open(name): the universal "instantiate + connect a node here" verb
 * (transport_abi.h).  Two forms:
 *   "<node>=<path>[@<ep>]" — dlopen the artefact, fss_create it as <node> in
 *                            THIS process, and (if @<ep> is given) wire that
 *                            inbound endpoint as the receive sink.  Returns the
 *                            real node handle (get_endpoint resolves its other
 *                            endpoints, e.g. a bridge's outbound socket).
 *   anything without '='   — legacy: register a local delivery target and
 *                            return a non-null sentinel; the host wires the
 *                            receive side itself via fss_shm_set_sink().
 * SHM still carries only atom BYTES across the boundary; the hosted artefact
 * runs locally and the ring delivers received carriers to its inbound endpoint. */
static fss_node_t *shm_open_vt(void *self, const char *name)
{
    shm_state *s = (shm_state *)self;

    const char *eq = name ? strchr(name, '=') : NULL;
    if (!eq) {
        s->open_sentinel = (fss_node_t *)&g_open_sentinel;
        return s->open_sentinel;
    }
    if (s->art_node) {
        fprintf(stderr, "fss_shm: open: an artefact is already hosted\n");
        return NULL;
    }

    /* Parse "<node>=<path>[@<inbound-endpoint>]". */
    char node_name[128], path[512], inbound[128];
    size_t nlen = (size_t)(eq - name);
    if (nlen == 0 || nlen >= sizeof(node_name)) {
        fprintf(stderr, "fss_shm: open: bad node name in '%s'\n", name);
        return NULL;
    }
    memcpy(node_name, name, nlen);
    node_name[nlen] = '\0';

    const char *rest = eq + 1;
    const char *at   = strchr(rest, '@');
    inbound[0] = '\0';
    if (at) {
        size_t plen = (size_t)(at - rest);
        if (plen >= sizeof(path)) return NULL;
        memcpy(path, rest, plen);
        path[plen] = '\0';
        snprintf(inbound, sizeof(inbound), "%s", at + 1);
    } else {
        snprintf(path, sizeof(path), "%s", rest);
    }

    void *dl = dlopen(path, RTLD_NOW | RTLD_LOCAL);
    if (!dl) {
        fprintf(stderr, "fss_shm: open: dlopen %s: %s\n", path, dlerror());
        return NULL;
    }
    fss_create_fn       create_fn  = (fss_create_fn)      dlsym(dl, "fss_create");
    fss_destroy_fn      destroy_fn = (fss_destroy_fn)     dlsym(dl, "fss_destroy");
    fss_get_endpoint_fn get_ep_fn  = (fss_get_endpoint_fn)dlsym(dl, "fss_get_endpoint");
    if (!create_fn || !destroy_fn || !get_ep_fn) {
        fprintf(stderr, "fss_shm: open: dlsym on %s: %s\n", path, dlerror());
        dlclose(dl);
        return NULL;
    }
    fss_node_t *node = create_fn(&s->transport, node_name);
    if (!node) {
        fprintf(stderr, "fss_shm: open: fss_create failed for '%s'\n", node_name);
        dlclose(dl);
        return NULL;
    }

    s->art_dl           = dl;
    s->art_destroy      = destroy_fn;
    s->art_get_endpoint = get_ep_fn;
    s->art_node         = node;

    /* "@<ep>" names the inbound endpoint to wire as the receive sink — the
     * "connect" half of the universal open().  Naming it starts the reader. */
    if (inbound[0]) {
        fss_endpoint_t *ep = get_ep_fn(node, inbound);
        if (!ep) {
            fprintf(stderr, "fss_shm: open: artefact '%s' has no endpoint '%s'\n",
                    node_name, inbound);
            destroy_fn(node);
            dlclose(dl);
            s->art_dl = NULL; s->art_destroy = NULL;
            s->art_get_endpoint = NULL; s->art_node = NULL;
            return NULL;
        }
        shm_install_sink(s, ep);
    }
    return node;
}

/* Stop + join the reader (idempotent): after this no reader thread can be
 * dispatching into a sink, so a node's endpoints may be freed safely.  Shared by
 * close (before it frees a hosted artefact) and destroy. */
static void shm_stop_reader(shm_state *s)
{
    if (!s->reader_started) return;
    atomic_store_explicit(&s->stop, 1, memory_order_release);
    if (s->sem_full) sem_post(s->sem_full);
    pthread_join(s->reader, NULL);
    s->reader_started = 0;
}

static void shm_close_vt(void *self, fss_node_t *node)
{
    shm_state *s = (shm_state *)self;
    if (s->art_node && node == s->art_node) {
        /* Quiesce our reader BEFORE freeing the artefact: its endpoints are this
         * transport's (and possibly other transports') receive sinks; a reader
         * mid-dispatch into a freed endpoint is a use-after-free.  (The caller is
         * responsible for tearing down OTHER transports that borrow this node's
         * endpoints as sinks before calling close — see the host.) */
        shm_stop_reader(s);
        if (s->art_destroy) s->art_destroy(node);
        if (s->art_dl)      dlclose(s->art_dl);
        s->art_node = NULL; s->art_dl = NULL;
        s->art_destroy = NULL; s->art_get_endpoint = NULL;
    }
    /* legacy sentinel: nothing to do */
}

static fss_endpoint_t *shm_get_endpoint_vt(void *self, fss_node_t *node,
                                           const char *endpoint_name)
{
    shm_state *s = (shm_state *)self;
    if (s->art_node && node == s->art_node && s->art_get_endpoint)
        return s->art_get_endpoint(node, endpoint_name);
    return NULL;   /* no hosted artefact; sink wired via fss_shm_set_sink */
}

/* bind(local, "<channel>/<endpoint>"): install the send fn.  Round-trip
 * channels get the synchronous request/reply fn (status + write-back); one-way
 * channels get the fire-and-forget slot writer.  The peer_locator names the
 * channel/endpoint; for v0.1 SPSC (one channel per instance) it is
 * validated/recorded but routing is point-to-point. */
static int shm_bind_vt(void *self, fss_endpoint_t *local, const char *peer_locator)
{
    shm_state *s = (shm_state *)self;
    if (!local) return FSS_SEND_UNBOUND;
    (void)peer_locator;   /* v0.1: single channel; locator is informational */
    if (!s->map) return FSS_SEND_UNBOUND;
    local->send     = s->round_trip ? shm_request_reply : shm_send_fn;
    local->send_ctx = s;
    return FSS_SEND_OK;
}

static int shm_send_to_vt(void *self, const char *peer_locator, fss_carrier_t *carrier)
{
    shm_state *s = (shm_state *)self;
    (void)peer_locator;
    if (!s->map) return FSS_SEND_UNBOUND;
    return s->round_trip ? shm_request_reply(s, carrier) : shm_write_slot(s, carrier);
}

/* set_sink(self, local): the vtable inbound-install verb (transport_abi.h).
 * Same effect as the fss_shm_set_sink symbol below, but reached through the
 * standard vtable so a host needs no per-transport symbol name. */
static void shm_set_sink_vt(void *self, fss_endpoint_t *local)
{
    shm_install_sink((shm_state *)self, local);
}

/* ── public extra symbol ──────────────────────────────────────────────────── */

FSS_EXPORT void fss_shm_set_sink(fss_transport_t *transport, fss_endpoint_t *sink)
{
    if (!transport) return;
    shm_install_sink((shm_state *)transport->self, sink);
}

/* ── factory ──────────────────────────────────────────────────────────────── */

/* config selects role and mode:
 *   "create:<channel>"    / "attach:<channel>"     — one-way (fire-and-forget)
 *   "create-rr:<channel>" / "attach-rr:<channel>"  — synchronous request/reply
 * The "-rr" variants add a reply ring so a bound send() returns the receiver's
 * status with the (possibly mutated) carrier bytes copied back — the cross-
 * process return-path contract (transport_abi.h). */
FSS_EXPORT const char *fss_transport_name(void) { return "shm"; }

FSS_EXPORT fss_transport_t *fss_transport_create(const char *config)
{
    if (!config) {
        fprintf(stderr, "fss_shm: config must be \"create[-rr]:<channel>\" or "
                        "\"attach[-rr]:<channel>\"\n");
        return NULL;
    }

    int is_creator, round_trip;
    const char *channel;
    if      (strncmp(config, "create-rr:", 10) == 0) { is_creator = 1; round_trip = 1; channel = config + 10; }
    else if (strncmp(config, "attach-rr:", 10) == 0) { is_creator = 0; round_trip = 1; channel = config + 10; }
    else if (strncmp(config, "create:",     7) == 0) { is_creator = 1; round_trip = 0; channel = config + 7;  }
    else if (strncmp(config, "attach:",     7) == 0) { is_creator = 0; round_trip = 0; channel = config + 7;  }
    else {
        fprintf(stderr, "fss_shm: bad config '%s' (need create[-rr]:/attach[-rr]:)\n", config);
        return NULL;
    }
    if (!*channel) {
        fprintf(stderr, "fss_shm: empty channel name\n");
        return NULL;
    }

    shm_state *s = (shm_state *)calloc(1, sizeof(shm_state));
    if (!s) return NULL;
    atomic_init(&s->stop, 0);

    s->transport.self         = s;
    s->transport.open         = shm_open_vt;
    s->transport.close        = shm_close_vt;
    s->transport.get_endpoint = shm_get_endpoint_vt;
    s->transport.bind         = shm_bind_vt;
    s->transport.set_sink     = shm_set_sink_vt;
    s->transport.send_to      = shm_send_to_vt;

    if (shm_setup(s, channel, is_creator, round_trip) != 0) {
        free(s);
        return NULL;
    }
    return &s->transport;
}

FSS_EXPORT void fss_transport_destroy(fss_transport_t *transport)
{
    if (!transport) return;
    shm_state *s = (shm_state *)transport->self;

    /* Stop the reader (idempotent: close may already have joined it). */
    shm_stop_reader(s);

    /* Tear down a hosted artefact (open("<node>=<path>[@<ep>]")).  The reader is
     * already stopped, so there is no in-flight receive into the artefact. */
    if (s->art_node) {
        if (s->art_destroy) s->art_destroy(s->art_node);
        if (s->art_dl)      dlclose(s->art_dl);
    }

    if (s->sem_empty) sem_close(s->sem_empty);
    if (s->sem_full)  sem_close(s->sem_full);
    if (s->sem_reply_empty) sem_close(s->sem_reply_empty);
    if (s->sem_reply_full)  sem_close(s->sem_reply_full);
    if (s->map)       munmap(s->map, s->map_size);

    /* Creator owns the names (design §5: two-process SPSC). */
    if (s->is_creator) {
        shm_unlink(s->shm_name);
        sem_unlink(s->sem_empty_name);
        sem_unlink(s->sem_full_name);
        sem_unlink(s->sem_reply_empty_name);
        sem_unlink(s->sem_reply_full_name);
    }
    free(s);
}
