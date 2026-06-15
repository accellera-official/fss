/*
 * can_fmi_ctrl_queued.c — TIME-SYNCED QUEUED FMI CAN controller (relay).
 *
 * Wraps the can_controller FMU.  Acts as a RELAY with TWO timing peers:
 *   peer 0 ("fss/time")     — upstream initiator
 *   peer 1 ("fss/time/dev") — downstream device
 *
 * N-PEER CLOCK: arrays of peer_last_from/peer_upper/peer_seen indexed by [idx].
 * recompute_granted = MIN over peers that have sent any window (open → MAX drops
 * out).  Each fss/time port has a per-peer context (time_peer_ctx) so time_receive
 * knows which peer sent the window.
 *
 * FIFO (CAP=4): tx_receive queues transmit requests (producer); clock thread drains
 * one per DRAIN_EVERY quanta (consumer).  The mutex guards both the queue and clock
 * state — tx_receive NEVER touches the FMU (clock thread is the sole FMU driver).
 *
 * tx_receive read-poll (Operation==0): the SC initiator READ-polls the FIFO free
 * space before writing; reply with u32 free in the data buffer, Status=Ok — no
 * enqueue, no FMU touch.  (The FMI paced initiator has no in-band poll; this path
 * exists for SC/Rust/Python initiators.)
 *
 * Clock thread (sole FMU driver): each quantum, advance now, skew; every
 * DRAIN_EVERY quanta pop one queued request, set Rx_Clock/Rx_Data, advance the
 * FMU by FMU_STEP_SIZE (the FMU is event-driven like the device; a small dt may
 * not fire Tx — use the full FMU_STEP_SIZE for the drain step), harvest Tx, emit
 * can::frame on "can_tx".  Send windows to BOTH peers each quantum.
 *
 * stop_on_detach: any peer open_window sets ts_stop → clock sends open_window to
 * both peers (cascades upstream + downstream) and reports skew.
 *
 *   "tx"            inbound TLM register-write (round-trip)
 *   "can_tx"        outbound can::frame
 *   "fss/time"      timing peer 0 (upstream initiator)
 *   "fss/time/dev"  timing peer 1 (downstream device)
 *   "fss/sim"       upward readiness wave; starts clock when gate opens
 */
#include "fmi.h"
#include "fmi3LsBusUtil.h"
#include "fmi3LsBusUtilCan.h"

#include "fss/artefact_abi.h"
#include "fss/carrier.h"
#include "fss/endpoint.h"
#include "fss/transport_abi.h"
#include "fss/known_carriers/tlm_id.h"   /* FSS_TLM_ID / FSS_TLM_META */
#include "fss/known_carriers/can_id.h"   /* FSS_CAN_ID / FSS_CAN_META */
#include "fss/c/meta.h"
#include "fss/core_protocols/sim.h"      /* FSS_SIM_ID */

#include <pthread.h>
#include <time.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifndef FSS_FMU_PATH
#  error "FSS_FMU_PATH must be set by CMake (target_compile_definitions)"
#endif

/* VR constants — can_controller FMU. */
#define VR_RX_DATA   1u
#define VR_RX_CLOCK  2u
#define VR_TX_DATA   3u
#define VR_TX_CLOCK  4u

/* Time-sync constants (identical to the device). */
#define MAX_TIME_PEERS  4
#define TIME_QUANTUM_PS 1000000ULL
#define TIME_UNIT_PS    1
#define TIME_OPEN_UPPER 0xFFFFFFFFFFFFFFFFULL
#define TW_SIZE         24
#define FSS_TIME_ID     0xf13a7a68c87a6127ULL

#define FMU_STEP_SIZE   0.001               /* FMU event-step (1 ms) */
#define CAP             4                   /* FIFO capacity          */
#define DRAIN_EVERY     10                  /* drain one frame per 10 quanta */
#define OP_BUF_SIZE     256
#define FLAT_META_CAP   2048
#define SIM_BOUND       0u  /* sim::EventCode::Bound      */
#define SIM_ELABORATED  1u  /* sim::EventCode::Elaborated */
#define SIM_STARTED     2u  /* sim::EventCode::Started    */
#define SIM_STOPPED     5u  /* sim::EventCode::Stopped    */

/* Per-peer context so time_receive knows which peer sent the window. */
typedef struct { void *node; int idx; } time_peer_ctx;

/* One queued transmit request. */
typedef struct { uint32_t id; uint16_t dlc; uint8_t payload[8]; } queued_tx_t;

typedef struct {
    fss_fmi_t       *fmi;
    fss_endpoint_t   tx;           /* inbound TLM register-write (round-trip) */
    fss_endpoint_t   can_tx;       /* outbound can::frame                     */
    fss_endpoint_t   time_eps[MAX_TIME_PEERS];
    time_peer_ctx    time_ctx[MAX_TIME_PEERS];
    int              n_time;       /* 2 for this artefact                     */
    fss_endpoint_t   sim;
    char             name[32];

    /* flat TLM carrier — resolved once at create */
    uint8_t          flat_meta[FLAT_META_CAP];
    uint64_t         flat_meta_len, flat_id;
    uint32_t         off_locator, off_operation, off_length, off_data, off_status;
    int              have_status, ready;
    fss_meta_cache_t *cache;

    /* FIFO (producer: tx_receive; consumer: clock thread) */
    queued_tx_t      q[CAP];
    int              q_head, q_tail, q_len;

    /* windowed N-peer clock */
    uint64_t         now_ps, granted_upper_ps, max_skew_ps, bound_ps;
    uint64_t         peer_last_from[MAX_TIME_PEERS];
    uint64_t         peer_upper[MAX_TIME_PEERS];
    int              peer_seen[MAX_TIME_PEERS];
    double           sim_time;     /* FMU time accumulator */
    int              ts_stop, ts_running;
    /* upward readiness wave */
    int              wired, downstream_ready, n_downstream, upstream_idx;
    int              head, chain_classified;
    pthread_t        clock_thread;
    pthread_mutex_t  mu;
    pthread_cond_t   cv;
} node_t;

static void *clock_thread(void *arg);   /* forward — defined after helpers */

static uint64_t ts_to_ps(int32_t unit, uint64_t value)
{
    if (unit >= 1) {
        unsigned __int128 v = value;
        for (int i = 0; i < unit - 1; ++i) v *= 1000u;
        return (uint64_t)(v > (unsigned __int128)UINT64_MAX ? UINT64_MAX : v);
    }
    return value / 1000u;
}

/* granted = min over ALL configured peers (SC "anding": every peer must grant).
 * seen → its Upper; detached (Upper=MAX) → drops out; UNSEEN (not yet joined) →
 * the bootstrap ceiling (one quantum) so we emit our first window but never
 * advance past it until the peer joins — stops the federation lapping a late
 * wall-clock joiner (cross-process initiator post connect/settle).  Under mu. */
static void recompute_granted(node_t *n)
{
    if (n->n_time <= 0) { n->granted_upper_ps = n->now_ps + TIME_QUANTUM_PS; return; }
    uint64_t lo = UINT64_MAX;
    for (int i = 0; i < n->n_time; ++i) {
        uint64_t cap;
        if (n->peer_seen[i])                     cap = n->peer_upper[i];
        else if (n->peer_upper[i] == UINT64_MAX) cap = UINT64_MAX;
        else                                     cap = TIME_QUANTUM_PS;
        if (cap < lo) lo = cap;
    }
    n->granted_upper_ps = lo;
}

/* Inbound on fss/time[idx]: fold peer's window; any detach stops the relay. */
static int time_receive(void *self, fss_carrier_t *c)
{
    time_peer_ctx *ctx = (time_peer_ctx *)self;
    node_t *n = (node_t *)ctx->node;
    int idx   = ctx->idx;
    if (!c || c->id != FSS_TIME_ID || !c->data_ptr || c->data_size < TW_SIZE)
        return FSS_SEND_NO_RECEIVER;
    const uint8_t *d = (const uint8_t *)c->data_ptr;
    int32_t  unit;  memcpy(&unit,  d + 0,  4);
    uint64_t lower; memcpy(&lower, d + 8,  8);
    uint64_t upper; memcpy(&upper, d + 16, 8);
    pthread_mutex_lock(&n->mu);
    if (upper != TIME_OPEN_UPPER) {
        n->peer_seen[idx]      = 1;
        n->peer_last_from[idx] = ts_to_ps(unit, lower);
        n->peer_upper[idx]     = ts_to_ps(unit, upper);
    } else {
        n->peer_upper[idx] = UINT64_MAX;   /* detached */
        n->ts_stop         = 1;            /* any peer detach stops the relay */
    }
    recompute_granted(n);
    pthread_cond_broadcast(&n->cv);
    pthread_mutex_unlock(&n->mu);
    return FSS_SEND_OK;
}

/* Send a time::window to peer idx. */
static int ts_send(node_t *n, int idx, uint64_t lower_ps, uint64_t upper)
{
    fss_endpoint_t *ep = &n->time_eps[idx];
    if (!ep->send) return FSS_SEND_OK;
    uint8_t buf[TW_SIZE];
    int32_t unit = TIME_UNIT_PS; uint32_t pad = 0;
    memcpy(buf + 0,  &unit,     4); memcpy(buf + 4,  &pad,      4);
    memcpy(buf + 8,  &lower_ps, 8); memcpy(buf + 16, &upper,    8);
    fss_carrier_t c; memset(&c, 0, sizeof(c));
    c.id = FSS_TIME_ID; c.data_ptr = buf; c.data_size = TW_SIZE;
    return ep->send(ep->send_ctx, &c);
}

/* Announce Elaborated UP to our upstream peer (peer 0, "fss/time").  Retry until
 * delivered (readiness handshake, NOT a data window). */
static void send_sim_up(node_t *n)
{
    fss_endpoint_t *up = (n->upstream_idx >= 0) ? &n->time_eps[n->upstream_idx] : &n->sim;
    if (!up || !up->send) return;
    uint32_t code = SIM_ELABORATED;
    uint8_t  buf[4]; memcpy(buf, &code, 4);
    fss_carrier_t c; memset(&c, 0, sizeof(c));
    c.id = FSS_SIM_ID; c.data_ptr = buf; c.data_size = 4;
    for (;;) {
        if (up->send(up->send_ctx, &c) == FSS_SEND_OK) return;
        pthread_mutex_lock(&n->mu);
        int stop = n->ts_stop;
        pthread_mutex_unlock(&n->mu);
        if (stop) return;
        struct timespec ts = { 0, 2 * 1000000L }; nanosleep(&ts, NULL);
    }
}

/* START BARRIER: spawn the clock once wired AND all downstream peers ready.
 * The relay (n_downstream==1, "fss/time/dev") waits for one Elaborated.
 * Called from sim_receive. */
static void try_start(node_t *n)
{
    if (!n->wired || n->downstream_ready < n->n_downstream) return;
    pthread_mutex_lock(&n->mu);
    int spawn = !n->ts_running && !n->ts_stop;
    if (spawn) n->ts_running = 1;
    pthread_mutex_unlock(&n->mu);
    if (spawn) pthread_create(&n->clock_thread, NULL, clock_thread, n);
}

/* Inbound on "tx": the round-trip TLM register-write from the initiator. */
static int tx_receive(void *self, fss_carrier_t *c)
{
    node_t *n = (node_t *)self;
    if (!n->ready || !c || !c->data_ptr) return FSS_SEND_NO_RECEIVER;
    if (c->id != FSS_TLM_ID && c->id != n->flat_id) return FSS_SEND_NO_RECEIVER;
    const uint8_t *region = (const uint8_t *)c->data_ptr;

    uint32_t op = 0;
    memcpy(&op, region + n->off_operation, sizeof(op));

    if (op == 0) {
        /* READ poll (SC initiator probing free space): report free slots. */
        pthread_mutex_lock(&n->mu);
        uint32_t free_slots = (uint32_t)(CAP - n->q_len);
        pthread_mutex_unlock(&n->mu);
        uint8_t *data_ptr = NULL;
        memcpy(&data_ptr, region + n->off_data, sizeof(data_ptr));
        if (data_ptr) memcpy(data_ptr, &free_slots, sizeof(free_slots));
        if (n->have_status) {
            int32_t ok = 1;
            memcpy((uint8_t *)c->data_ptr + n->off_status, &ok, sizeof(ok));
        }
        return FSS_SEND_OK;
    }

    /* WRITE: enqueue the request. */
    uint64_t locator = 0; uint32_t len = 0; uint8_t *payload = NULL;
    memcpy(&locator, region + n->off_locator, sizeof(locator));
    memcpy(&len,     region + n->off_length,  sizeof(len));
    memcpy(&payload, region + n->off_data,    sizeof(payload));
    uint16_t dlc = len <= 8 ? (uint16_t)len : 8;

    pthread_mutex_lock(&n->mu);
    if (n->q_len >= CAP) {
        /* Queue full: signal not-Ok so the producer backs off. */
        pthread_mutex_unlock(&n->mu);
        if (n->have_status) {
            int32_t notok = 0;
            memcpy((uint8_t *)c->data_ptr + n->off_status, &notok, sizeof(notok));
        }
        return FSS_SEND_OK;
    }
    queued_tx_t *slot = &n->q[n->q_tail];
    slot->id  = (uint32_t)locator;
    slot->dlc = dlc;
    memset(slot->payload, 0, 8);
    if (payload && dlc) memcpy(slot->payload, payload, dlc);
    n->q_tail = (n->q_tail + 1) % CAP;
    n->q_len++;
    pthread_mutex_unlock(&n->mu);

    if (n->have_status) {
        int32_t ok = 1;
        memcpy((uint8_t *)c->data_ptr + n->off_status, &ok, sizeof(ok));
    }
    return FSS_SEND_OK;
}

/* Drain one queued request: feed FMU (enter_event + set Rx + advance by FMU_STEP),
 * harvest Tx, emit can::frame.  Called from the clock thread (sole FMU driver). */
static void fmu_drain_one(node_t *n, const queued_tx_t *req)
{
    uint8_t op_buf[OP_BUF_SIZE];
    fmi3LsBusUtilBufferInfo info;
    FMI3_LS_BUS_BUFFER_INFO_INIT(&info, op_buf, OP_BUF_SIZE);
    FMI3_LS_BUS_CAN_CREATE_OP_CAN_TRANSMIT(&info, req->id, /*ide=*/0, /*rtr=*/0,
                                            req->dlc, req->payload);
    if (!info.status) return;
    size_t op_len = (size_t)FMI3_LS_BUS_BUFFER_LENGTH(&info);

    /* Use FMU_STEP_SIZE for the drain step (like the plain controller) — the FMU
     * is event-driven on Rx, and a tiny capped dt may not fire Tx. */
    double t = n->sim_time;
    fss_fmi_enter_event(n->fmi);
    fss_fmi_set_clock(n->fmi, VR_RX_CLOCK);
    fss_fmi_set_binary(n->fmi, VR_RX_DATA, op_buf, op_len);
    fss_fmi_advance(n->fmi, t, FMU_STEP_SIZE);
    n->sim_time += FMU_STEP_SIZE;

    if (!fss_fmi_get_clock(n->fmi, VR_TX_CLOCK)) return;
    const void *txop = NULL; size_t txlen = 0;
    if (fss_fmi_get_binary(n->fmi, VR_TX_DATA, &txop, &txlen) != 0 || !txop ||
        txlen < sizeof(fmi3LsBusCanOperationCanTransmit))
        return;
    const fmi3LsBusCanOperationCanTransmit *tx = txop;
    uint8_t frame[16]; memset(frame, 0, sizeof(frame));
    uint32_t id = (uint32_t)tx->id;
    uint16_t fdlc = (uint16_t)tx->dataLength;
    uint16_t ncopy = fdlc <= 8 ? fdlc : 8;
    memcpy(frame + 0, &id,   4);
    memcpy(frame + 6, &fdlc, 2);
    if (ncopy) memcpy(frame + 8, tx->data, ncopy);

    fss_carrier_t out; memset(&out, 0, sizeof(out));
    out.id       = FSS_CAN_ID;
    out.data_ptr = frame; out.data_size = sizeof(frame);
    out.meta_ptr = (void *)FSS_CAN_META; out.meta_size = sizeof(FSS_CAN_META);
    if (n->can_tx.send) n->can_tx.send(n->can_tx.send_ctx, &out);
}

/* Clock thread: advance now per quantum, drain queue every DRAIN_EVERY quanta,
 * idle-step FMU otherwise; send windows to both peers each quantum. */
static void *clock_thread(void *arg)
{
    node_t *n = (node_t *)arg;
    const uint64_t q = TIME_QUANTUM_PS;
    uint64_t quantum_count = 0;
    send_sim_up(n);   /* announce Elaborated UP before advancing time */
    for (;;) {
        uint64_t old_now, next; int have; queued_tx_t req;
        pthread_mutex_lock(&n->mu);
        /* Channels confirmed live: a plain wait suffices — a peer's window WILL
         * arrive and broadcast cv. */
        while (!n->ts_stop && n->granted_upper_ps <= n->now_ps)
            pthread_cond_wait(&n->cv, &n->mu);
        if (n->ts_stop) { pthread_mutex_unlock(&n->mu); break; }
        old_now = n->now_ps;
        next = old_now + q;
        if (next > n->granted_upper_ps) next = n->granted_upper_ps;
        n->now_ps = next;
        /* Compute skew over all active peers. */
        for (int i = 0; i < n->n_time; ++i) {
            if (n->peer_seen[i] && n->peer_upper[i] != UINT64_MAX) {
                uint64_t a = next, b = n->peer_last_from[i];
                uint64_t gap = a > b ? a - b : b - a;
                if (gap > n->max_skew_ps) n->max_skew_ps = gap;
            }
        }
        /* Pop one request if it's a drain quantum. */
        have = 0;
        quantum_count++;
        if (quantum_count % DRAIN_EVERY == 0 && n->q_len > 0) {
            req  = n->q[n->q_head];
            n->q_head = (n->q_head + 1) % CAP;
            n->q_len--;
            have = 1;
        }
        pthread_mutex_unlock(&n->mu);

        if (have) {
            fmu_drain_one(n, &req);
        } else {
            /* Idle step: keep FMU time in sync (capped dt like the device). */
            double dt = (double)(next - old_now) / 1e12;
            fss_fmi_step(n->fmi, n->sim_time, dt);
            n->sim_time += dt;
        }

        /* Send window to both peers each quantum. */
        for (int i = 0; i < n->n_time; ++i) ts_send(n, i, next, next + q);
    }
    uint64_t skew; int any = 0;
    pthread_mutex_lock(&n->mu);
    skew = n->max_skew_ps;
    for (int i = 0; i < n->n_time; ++i) if (n->peer_seen[i]) any = 1;
    pthread_mutex_unlock(&n->mu);
    /* Detach: send open_window to both peers (cascade upstream + downstream). */
    for (int i = 0; i < n->n_time; ++i) ts_send(n, i, n->now_ps, TIME_OPEN_UPPER);
    if (any) {
        printf("FSS TIMESYNC %s: max_clock_gap=%g ns bound=%g ns %s\n",
               n->name, (double)skew / 1000.0, (double)n->bound_ps / 1000.0,
               skew <= n->bound_ps ? "PASS" : "FAIL");
        fflush(stdout);
    }
    return NULL;
}

/* fss/sim: upward readiness wave dispatcher.
 *   Bound|Started → classify chain + mark wired + try_start;
 *   Elaborated    → count downstream peer ("fss/time/dev") + try_start;
 *   Stopped       → existing stop. */
static int sim_receive(void *self, fss_carrier_t *c)
{
    node_t *n = (node_t *)self;
    if (!c || !c->data_ptr || c->data_size < 4) return FSS_SEND_OK;
    uint32_t code; memcpy(&code, c->data_ptr, 4);
    if (code == SIM_BOUND || code == SIM_STARTED) {
        if (!n->chain_classified) {
            /* Controller is a relay: peer 0 ("fss/time") is upstream,
             * peer 1 ("fss/time/dev") is downstream (n_downstream=1). */
            n->head         = (n->sim.send != NULL);
            n->upstream_idx = n->head ? -1 : 0;   /* non-head: upstream = peer 0 */
            n->n_downstream = n->head ? n->n_time : (n->n_time > 1 ? n->n_time - 1 : 0);
            n->chain_classified = 1;
        }
        n->wired = 1;
        try_start(n);
    } else if (code == SIM_ELABORATED) {
        ++n->downstream_ready;
        try_start(n);
    } else if (code == SIM_STOPPED) {
        pthread_mutex_lock(&n->mu);
        n->ts_stop = 1;
        pthread_cond_broadcast(&n->cv);
        pthread_mutex_unlock(&n->mu);
    }
    return FSS_SEND_OK;
}

FSS_EXPORT fss_node_t *fss_create(fss_transport_t *transport, const char *name)
{
    (void)transport;
    node_t *n = (node_t *)calloc(1, sizeof(*n));
    if (!n) return NULL;
    strncpy(n->name, (name && *name) ? name : "fmi-ctrl", sizeof(n->name) - 1);
    n->fmi = fss_fmi_open(FSS_FMU_PATH);
    if (!n->fmi) { free(n); return NULL; }

    long ml = fss_meta_flatten(FSS_TLM_META, FSS_TLM_META_LEN,
                               n->flat_meta, FLAT_META_CAP, &n->flat_id);
    n->cache = fss_meta_cache_create();
    if (ml > 0 && n->cache) {
        n->flat_meta_len = (uint64_t)ml;
        uint32_t sz;
        const void *m = n->flat_meta; uint64_t mlen = n->flat_meta_len;
        n->ready =
            fss_meta_resolve(n->cache, n->flat_id, m, mlen, "txn::Locator",   &n->off_locator,   &sz) &&
            fss_meta_resolve(n->cache, n->flat_id, m, mlen, "txn::Operation", &n->off_operation, &sz) &&
            fss_meta_resolve(n->cache, n->flat_id, m, mlen, "txn::Length",    &n->off_length,    &sz) &&
            fss_meta_resolve(n->cache, n->flat_id, m, mlen, "txn::Data",      &n->off_data,      &sz);
        n->have_status =
            fss_meta_resolve(n->cache, n->flat_id, m, mlen, "txn::Status",    &n->off_status,    &sz);
    }
    if (!n->ready) {
        fprintf(stderr, "can_fmi_ctrl_queued: failed to flatten/resolve TLM carrier\n");
        if (n->cache) fss_meta_cache_destroy(n->cache);
        fss_fmi_close(n->fmi); free(n); return NULL;
    }

    n->granted_upper_ps = TIME_QUANTUM_PS;
    n->bound_ps         = TIME_QUANTUM_PS;
    {
        const char *be = getenv("FSS_TIMESYNC_BOUND_NS");
        if (be) { char *e; unsigned long long v = strtoull(be, &e, 10);
                  if (e != be) n->bound_ps = (uint64_t)v * 1000ull; }
    }
    pthread_mutex_init(&n->mu, NULL);
    pthread_cond_init(&n->cv, NULL);

    n->tx.self      = n; n->tx.receive     = tx_receive;
    /* can_tx: outbound, send installed at bind */
    n->sim.self     = n; n->sim.receive    = sim_receive;

    /* Wire the two timing-peer endpoints (peer 0 = upstream, peer 1 = downstream). */
    n->n_time = 2;
    for (int i = 0; i < n->n_time; ++i) {
        n->time_ctx[i].node = n;
        n->time_ctx[i].idx  = i;
        n->time_eps[i].self    = &n->time_ctx[i];
        n->time_eps[i].receive = time_receive;
    }
    return (fss_node_t *)n;
}

FSS_EXPORT fss_endpoint_t *fss_get_endpoint(fss_node_t *node, const char *endpoint_name)
{
    node_t *n = (node_t *)node;
    if (strcmp(endpoint_name, "tx") == 0)           return &n->tx;
    if (strcmp(endpoint_name, "can_tx") == 0)       return &n->can_tx;
    if (strcmp(endpoint_name, "fss/time") == 0)     return &n->time_eps[0];
    if (strcmp(endpoint_name, "fss/time/dev") == 0) return &n->time_eps[1];
    if (strcmp(endpoint_name, "fss/sim") == 0)      return &n->sim;
    return NULL;
}

FSS_EXPORT void fss_destroy(fss_node_t *node)
{
    node_t *n = (node_t *)node;
    if (!n) return;
    pthread_mutex_lock(&n->mu);
    n->ts_stop = 1; pthread_cond_broadcast(&n->cv);
    int running = n->ts_running;
    pthread_mutex_unlock(&n->mu);
    if (running) pthread_join(n->clock_thread, NULL);
    pthread_mutex_destroy(&n->mu);
    pthread_cond_destroy(&n->cv);
    if (n->cache) fss_meta_cache_destroy(n->cache);
    fss_fmi_close(n->fmi);
    free(n);
}
