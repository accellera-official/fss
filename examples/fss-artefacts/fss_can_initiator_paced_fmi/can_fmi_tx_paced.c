/*
 * can_fmi_tx_paced.c — TIME-SYNCED FMI CAN source (wraps the can_initiator FMU).
 *
 * FMI source-role flavour of the windowed clock: the clock thread PACES EMISSION
 * to the federation quantum rather than clamping the FMU step.  The can_initiator
 * FMU's Tx_Clock fires on its natural FMU_STEP_SIZE (1 ms); that period is far
 * longer than the 1 µs federation quantum, so the FMU is driven by a SEPARATE
 * `fmu_time` accumulator (advanced by FMU_STEP_SIZE, NOT now_ps).  The clock
 * thread is the sole FMU driver — every PRODUCE_EVERY quanta it does ONE FMU
 * event-step at fmu_time, harvests the CanTransmit op, and emits a flat-TLM WRITE
 * on "socket".  Production stops at 16 frames; after that the clock keeps ticking
 * as a live timing peer until the controller detaches (stop_on_detach = true for
 * a source/relay: the downstream detach cascades the teardown upstream).
 *
 * Contrast with the device (can_fmi_rx_paced.c) which CLAMPS the FMU step (the
 * sink-role flavour): both honour the time::window, but a sink's FMU must not
 * step past the window while a source's FMU is purely an internal generator.
 *
 *   "socket"   outbound — flat tlm::transaction TX-write
 *   "fss/time" timing peer (single, idx 0)
 *   "fss/sim"  upward readiness wave; starts clock when gate opens
 */
#include "fmi.h"
#include "fmi3LsBusUtil.h"
#include "fmi3LsBusUtilCan.h"

#include "fss/artefact_abi.h"
#include "fss/carrier.h"
#include "fss/endpoint.h"
#include "fss/transport_abi.h"
#include "fss/known_carriers/tlm_id.h"   /* FSS_TLM_ID / FSS_TLM_META */
#include "fss/core_protocols/config.h"   /* FSS_CONFIG_ID */
#include "fss/c/meta.h"                  /* fss_meta_flatten / fss_meta_resolve */
#include "fss/c/cfg_json.h"              /* fss_cfg_json_get_u64 */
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

/* VR constants — can_initiator FMU. */
#define VR_TX_DATA   1u
#define VR_TX_CLOCK  2u

/* Timing / pacing. */
#define TIME_QUANTUM_PS 1000000ULL          /* 1 µs in ps  */
#define TIME_UNIT_PS    1
#define TIME_OPEN_UPPER 0xFFFFFFFFFFFFFFFFULL
#define TW_SIZE         24
#define FSS_TIME_ID     0xf13a7a68c87a6127ULL

#define FMU_STEP_SIZE   0.001               /* FMU natural period (1 ms) */
#define PRODUCE_EVERY   12                  /* emit 1 frame per 12 quanta */
#define PRODUCE_MAX     16
#define SIM_BOUND       0u  /* sim::EventCode::Bound      */
#define SIM_ELABORATED  1u  /* sim::EventCode::Elaborated */
#define SIM_STARTED     2u  /* sim::EventCode::Started    */
#define SIM_STOPPED     5u  /* sim::EventCode::Stopped    */

#define FLAT_META_CAP   2048
#define GP_BYTES        72

typedef struct {
    fss_fmi_t       *fmi;
    fss_endpoint_t   socket;       /* outbound flat tlm::transaction TX-writes */
    fss_endpoint_t   time_ep;      /* fss/time peer port                       */
    fss_endpoint_t   sim;          /* fss/sim control port (spawns clock)      */
    fss_endpoint_t   config_ep;    /* fss/config control port (run length/rate)*/
    char             name[32];

    /* flat TLM carrier — resolved once at create */
    uint8_t          flat_meta[FLAT_META_CAP];
    uint64_t         flat_meta_len, flat_id;
    uint32_t         off_locator, off_operation, off_length, off_data, off_sw;
    int              offsets_ok;
    uint8_t          gp[GP_BYTES];
    uint8_t          payload[8];
    fss_meta_cache_t *cache;

    /* windowed clock */
    uint64_t         now_ps, granted_upper_ps, max_skew_ps, bound_ps;
    uint64_t         peer_last_from, peer_upper;
    int              peer_seen;
    double           fmu_time;     /* FMU's own time — advanced by FMU_STEP_SIZE */
    int              produced;
    uint64_t         produce_every; /* quanta between emissions (= period_us)    */
    uint64_t         produce_max;   /* total frames to emit (= "frames")         */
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

/* granted_upper = the peer's grant: seen → its Upper (open → MAX); UNSEEN (not
 * yet joined) → the bootstrap ceiling (one quantum) so we emit our first window
 * but never advance past it until the peer joins — stops a source lapping a peer
 * that joins late in wall-clock (cross-process connect/settle).  Call under mu. */
static void recompute_granted(node_t *n)
{
    if (n->peer_seen)
        n->granted_upper_ps = n->peer_upper;             /* real, or MAX once detached */
    else if (n->peer_upper == UINT64_MAX)
        n->granted_upper_ps = UINT64_MAX;                /* detached unseen → run free */
    else
        n->granted_upper_ps = TIME_QUANTUM_PS;           /* unseen & live → hold */
}

/* Inbound on fss/time: fold the peer's window.  Open window = detach → stop. */
static int time_receive(void *self, fss_carrier_t *c)
{
    node_t *n = (node_t *)self;
    if (!c || c->id != FSS_TIME_ID || !c->data_ptr || c->data_size < TW_SIZE)
        return FSS_SEND_NO_RECEIVER;
    const uint8_t *d = (const uint8_t *)c->data_ptr;
    int32_t  unit;  memcpy(&unit,  d + 0,  4);
    uint64_t lower; memcpy(&lower, d + 8,  8);
    uint64_t upper; memcpy(&upper, d + 16, 8);
    pthread_mutex_lock(&n->mu);
    if (upper != TIME_OPEN_UPPER) {
        n->peer_seen      = 1;
        n->peer_last_from = ts_to_ps(unit, lower);
        n->peer_upper     = ts_to_ps(unit, upper);
    } else {
        n->peer_upper = UINT64_MAX;   /* detached: source/relay stops */
        n->ts_stop    = 1;
    }
    recompute_granted(n);
    pthread_cond_broadcast(&n->cv);
    pthread_mutex_unlock(&n->mu);
    return FSS_SEND_OK;
}

static int ts_send(node_t *n, uint64_t lower_ps, uint64_t upper)
{
    if (!n->time_ep.send) return FSS_SEND_OK;
    uint8_t buf[TW_SIZE];
    int32_t unit = TIME_UNIT_PS; uint32_t pad = 0;
    memcpy(buf + 0,  &unit,     4); memcpy(buf + 4,  &pad,      4);
    memcpy(buf + 8,  &lower_ps, 8); memcpy(buf + 16, &upper,    8);
    fss_carrier_t c; memset(&c, 0, sizeof(c));
    c.id = FSS_TIME_ID; c.data_ptr = buf; c.data_size = TW_SIZE;
    return n->time_ep.send(n->time_ep.send_ctx, &c);
}

/* Announce Elaborated UP the chain.  Head (sim.send present) → sends on fss/sim;
 * non-head → sends on the upstream time-peer endpoint.  Retry until delivered
 * (readiness handshake, NOT a data window). */
static void send_sim_up(node_t *n)
{
    fss_endpoint_t *up = (n->upstream_idx >= 0) ? &n->time_ep : &n->sim;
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
 * The sink (n_downstream==0) fires as soon as wired.  Called from sim_receive. */
static void try_start(node_t *n)
{
    if (!n->wired || n->downstream_ready < n->n_downstream) return;
    pthread_mutex_lock(&n->mu);
    int spawn = !n->ts_running && !n->ts_stop;
    if (spawn) n->ts_running = 1;
    pthread_mutex_unlock(&n->mu);
    if (spawn) pthread_create(&n->clock_thread, NULL, clock_thread, n);
}

/* Build and emit one flat tlm::transaction WRITE on "socket". */
static void emit_tlm_write(node_t *n, uint32_t id, uint16_t dlc, const uint8_t *payload)
{
    uint16_t ncopy = dlc <= 8 ? dlc : 8;
    memset(n->gp, 0, GP_BYTES);
    memset(n->payload, 0, sizeof(n->payload));
    if (payload && ncopy) memcpy(n->payload, payload, ncopy);
    uint64_t locator = id;
    uint32_t op = 1, len = dlc;
    void    *pp = n->payload;
    memcpy(n->gp + n->off_locator,   &locator, sizeof(locator));
    memcpy(n->gp + n->off_operation, &op,      sizeof(op));
    memcpy(n->gp + n->off_length,    &len,     sizeof(len));
    memcpy(n->gp + n->off_data,      &pp,      sizeof(pp));
    memcpy(n->gp + n->off_sw,        &len,     sizeof(len));
    fss_carrier_t c; memset(&c, 0, sizeof(c));
    c.id        = n->flat_id;
    c.data_ptr  = n->gp;  c.data_size = GP_BYTES;
    c.meta_ptr  = n->flat_meta; c.meta_size = n->flat_meta_len;
    if (n->socket.send) n->socket.send(n->socket.send_ctx, &c);
}

/* Clock thread: advance now by quantum, every PRODUCE_EVERY quanta drive the FMU
 * once at fmu_time (NOT now_ps) to harvest the next CanTransmit op.  Emission is
 * paced to the federation clock; the FMU step is decoupled from now_ps. */
static void *clock_thread(void *arg)
{
    node_t *n = (node_t *)arg;
    const uint64_t q = TIME_QUANTUM_PS;
    uint64_t quantum_count = 0;
    send_sim_up(n);   /* announce Elaborated UP before advancing time */
    for (;;) {
        uint64_t old_now, next;
        pthread_mutex_lock(&n->mu);
        /* Channel confirmed live: a plain wait suffices — the peer's window WILL
         * arrive and broadcast cv. */
        while (!n->ts_stop && n->granted_upper_ps <= n->now_ps)
            pthread_cond_wait(&n->cv, &n->mu);
        if (n->ts_stop) { pthread_mutex_unlock(&n->mu); break; }
        old_now = n->now_ps;
        next = old_now + q;
        if (next > n->granted_upper_ps) next = n->granted_upper_ps;
        n->now_ps = next;
        if (n->peer_seen && n->peer_upper != UINT64_MAX) {
            uint64_t a = next, b = n->peer_last_from;
            uint64_t gap = a > b ? a - b : b - a;
            if (gap > n->max_skew_ps) n->max_skew_ps = gap;
        }
        int produced = n->produced;
        pthread_mutex_unlock(&n->mu);

        quantum_count++;

        /* Every produce_every quanta and still below cap: drive FMU once. */
        if (quantum_count % n->produce_every == 0 && (uint64_t)produced < n->produce_max) {
            double ft = n->fmu_time;
            fss_fmi_enter_event(n->fmi);
            fss_fmi_advance(n->fmi, ft, FMU_STEP_SIZE);
            n->fmu_time += FMU_STEP_SIZE;
            if (fss_fmi_get_clock(n->fmi, VR_TX_CLOCK)) {
                const void *op = NULL; size_t oplen = 0;
                if (fss_fmi_get_binary(n->fmi, VR_TX_DATA, &op, &oplen) == 0 && op &&
                    oplen >= sizeof(fmi3LsBusCanOperationCanTransmit)) {
                    const fmi3LsBusCanOperationCanTransmit *t = op;
                    emit_tlm_write(n, (uint32_t)t->id, (uint16_t)t->dataLength, t->data);
                }
            }
            pthread_mutex_lock(&n->mu);
            n->produced++;
            pthread_mutex_unlock(&n->mu);
        }
        /* After all frames sent, keep advancing as a live peer until detach. */

        ts_send(n, next, next + q);
    }
    uint64_t skew; int any;
    pthread_mutex_lock(&n->mu);
    skew = n->max_skew_ps; any = n->peer_seen;
    pthread_mutex_unlock(&n->mu);
    ts_send(n, n->now_ps, TIME_OPEN_UPPER);   /* detach → cascade */
    if (any) {
        printf("FSS TIMESYNC %s: max_clock_gap=%g ns bound=%g ns %s\n",
               n->name, (double)skew / 1000.0, (double)n->bound_ps / 1000.0,
               skew <= n->bound_ps ? "PASS" : "FAIL");
        fflush(stdout);
    }
    return NULL;
}

/* fss/config: JSON form pushed before SIM_STARTED (host thread, pre-clock — plain
 * field stores are safe).  "frames" = total frames to emit; "period_us" = the
 * production period in µs == quanta between emissions (the quantum is 1 µs). */
static int config_receive(void *self, fss_carrier_t *c)
{
    node_t *n = (node_t *)self;
    if (!c || c->id != FSS_CONFIG_ID || !c->data_ptr) return FSS_SEND_NO_RECEIVER;
    const char *json = (const char *)c->data_ptr + 16;   /* ParamValue@16 */
    uint64_t v = 0;
    if (fss_cfg_json_get_u64(json, "frames", &v))               n->produce_max   = v;
    if (fss_cfg_json_get_u64(json, "period_us", &v) && v > 0)    n->produce_every = v;
    int32_t st = 0; memcpy((char *)c->data_ptr + 56, &st, 4);    /* Status = Ok */
    return FSS_SEND_OK;
}

/* fss/sim: upward readiness wave dispatcher.
 *   Bound|Started → classify chain + mark wired + try_start;
 *   Elaborated    → count downstream peer + try_start;
 *   Stopped       → existing stop. */
static int sim_receive(void *self, fss_carrier_t *c)
{
    node_t *n = (node_t *)self;
    if (!c || !c->data_ptr || c->data_size < 4) return FSS_SEND_OK;
    uint32_t code; memcpy(&code, c->data_ptr, 4);
    if (code == SIM_BOUND || code == SIM_STARTED) {
        if (!n->chain_classified) {
            /* Initiator is the HEAD (sim.send present); its single fss/time
             * peer is downstream (n_downstream=1, upstream_idx=-1). */
            n->head         = (n->sim.send != NULL);
            n->upstream_idx = -1;   /* head: no upstream — report on fss/sim */
            n->n_downstream = 1;    /* single fss/time peer is downstream     */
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
    strncpy(n->name, (name && *name) ? name : "fmi-src", sizeof(n->name) - 1);
    n->fmi = fss_fmi_open(FSS_FMU_PATH);
    if (!n->fmi) { free(n); return NULL; }

    long ml = fss_meta_flatten(FSS_TLM_META, FSS_TLM_META_LEN,
                               n->flat_meta, FLAT_META_CAP, &n->flat_id);
    n->cache = fss_meta_cache_create();
    if (ml > 0 && n->cache) {
        n->flat_meta_len = (uint64_t)ml;
        uint32_t sz;
        const void *m = n->flat_meta; uint64_t mlen = n->flat_meta_len;
        n->offsets_ok =
            fss_meta_resolve(n->cache, n->flat_id, m, mlen, "txn::Locator",   &n->off_locator,   &sz) &&
            fss_meta_resolve(n->cache, n->flat_id, m, mlen, "txn::Operation", &n->off_operation, &sz) &&
            fss_meta_resolve(n->cache, n->flat_id, m, mlen, "txn::Length",    &n->off_length,    &sz) &&
            fss_meta_resolve(n->cache, n->flat_id, m, mlen, "txn::Data",      &n->off_data,      &sz) &&
            fss_meta_resolve(n->cache, n->flat_id, m, mlen, "txn::StreamingWidth", &n->off_sw,   &sz);
    }
    if (!n->offsets_ok) {
        fprintf(stderr, "can_fmi_tx_paced: failed to flatten/resolve TLM carrier\n");
        if (n->cache) fss_meta_cache_destroy(n->cache);
        fss_fmi_close(n->fmi); free(n); return NULL;
    }

    n->granted_upper_ps = TIME_QUANTUM_PS;
    n->bound_ps         = TIME_QUANTUM_PS;
    n->produce_every    = PRODUCE_EVERY;
    n->produce_max      = PRODUCE_MAX;
    {
        const char *be = getenv("FSS_TIMESYNC_BOUND_NS");
        if (be) { char *e; unsigned long long v = strtoull(be, &e, 10);
                  if (e != be) n->bound_ps = (uint64_t)v * 1000ull; }
    }
    pthread_mutex_init(&n->mu, NULL);
    pthread_cond_init(&n->cv, NULL);

    n->socket.self  = n;   /* outbound: send installed by host bind */
    n->time_ep.self = n; n->time_ep.receive = time_receive;
    n->sim.self     = n; n->sim.receive     = sim_receive;
    n->config_ep.self = n; n->config_ep.receive = config_receive;
    return (fss_node_t *)n;
}

FSS_EXPORT fss_endpoint_t *fss_get_endpoint(fss_node_t *node, const char *endpoint_name)
{
    node_t *n = (node_t *)node;
    if (strcmp(endpoint_name, "socket") == 0)   return &n->socket;
    if (strcmp(endpoint_name, "fss/time") == 0) return &n->time_ep;
    if (strcmp(endpoint_name, "fss/config") == 0) return &n->config_ep;
    if (strcmp(endpoint_name, "fss/sim") == 0)  return &n->sim;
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
