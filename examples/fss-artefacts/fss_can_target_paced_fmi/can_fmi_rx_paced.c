/*
 * can_fmi_rx_paced.c — a TIME-SYNCED FMI CAN device (wraps the can_target FMU).
 *
 * The FMI counterpart of fss_can_target_paced_{systemc,rust,python}: the FMI CAN
 * receiver plus a windowed invented clock so it is a first-class federation
 * timing peer.  FMI's distinctive way of HONOURING the time::window is the FMU
 * STEP CLAMP: the clock thread advances the FMU with fss_fmi_advance(t, dt) where
 * dt is capped so t+dt never exceeds the granted Upper — the FMU genuinely never
 * steps past the window.  (The clock protocol itself is native C here, per the
 * all-native-per-language choice — the analogue of the SC sc_sync_window.)
 *
 * Threading: the CLOCK THREAD is the sole FMU driver.  can_rx_receive (a foreign
 * transport thread) only QUEUES the frame + counts — it never touches the FMU —
 * so no FMU lock is needed; the mutex guards only the clock state + the queue.
 * Each quantum the clock pops one queued frame (event-mode delivery) or idle-
 * steps, always by the capped dt.  Being the SINK it drives teardown: at the
 * expected frame count it stops, sending an open_window (detach) to its peer,
 * cascading the federation stop.
 *
 *   "can_rx"   inbound — can::frame (flat: id u32@0, dlc u16@6, data[0]@8).
 *   "fss/time" — the timing-peer port (the windowed clock).
 *   "fss/sim"  upward readiness wave; starts clock when gate opens (sink: on Bound)
 *
 * Prints "FMI CAN TARGET PASS: rx=16 last_id=0x100 last_b0=15" + the skew line.
 */
#include "fmi.h"
#include "fmi3LsBusUtil.h"
#include "fmi3LsBusUtilCan.h"

#include "fss/artefact_abi.h"
#include "fss/carrier.h"
#include "fss/endpoint.h"
#include "fss/transport_abi.h"
#include "fss/known_carriers/can_id.h"
#include "fss/core_protocols/config.h"   /* FSS_CONFIG_ID */
#include "fss/core_protocols/sim.h"      /* FSS_SIM_ID */
#include "fss/c/cfg_json.h"              /* fss_cfg_json_get_u64 */

#include <pthread.h>
#include <time.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifndef FSS_FMU_PATH
#  error "FSS_FMU_PATH must be set by CMake (target_compile_definitions)"
#endif

/* can_target FMU value references (modelDescription.xml). */
#define VR_RX_DATA   1u
#define VR_RX_CLOCK  2u

#define SIM_BOUND      0u  /* sim::EventCode::Bound      */
#define SIM_ELABORATED 1u  /* sim::EventCode::Elaborated */
#define SIM_STARTED    2u  /* sim::EventCode::Started    */
#define SIM_STOPPED    5u  /* sim::EventCode::Stopped    */
#define EXPECT_FRAMES 16
#define QUEUE_CAP     64
#define OP_BUF_SIZE   256

/* Time-sync (native C; mirrors the SC sc_sync_window / the Rust + Python ports).
 * time::window: int32 Unit@0, uint64 Lower@8, uint64 Upper@16 (24 B); ps ticks;
 * quantum 1 us matches the SC global quantum. */
#define TIME_QUANTUM_PS 1000000ULL
#define TIME_UNIT_PS    1
#define TIME_OPEN_UPPER 0xFFFFFFFFFFFFFFFFULL
#define TW_SIZE         24
/* time::window carrier id (window.jsonnet) — must match the generated
 * fss/core_protocols/time_sync.h FSS_TIME_ID (a mismatch makes a peer ignore our
 * windows → the bench fails loudly). */
#define FSS_TIME_ID     0xf13a7a68c87a6127ULL

typedef struct { uint8_t bytes[16]; } can_frame_t;

typedef struct {
    fss_fmi_t      *fmi;
    fss_endpoint_t  can_rx;        /* inbound can::frame (queues, no FMU touch)   */
    fss_endpoint_t  time_ep;       /* fss/time peer port                          */
    fss_endpoint_t  sim;           /* fss/sim control port (spawns the clock)     */
    fss_endpoint_t  config_ep;     /* fss/config control port (expected count)    */
    char            name[32];

    /* counts / oracle (tracked directly from received frames) */
    uint32_t        rx, last_id;
    uint8_t         last_b0;
    uint64_t        expect_frames; /* frames to await before teardown (= "frames")*/

    /* received-frame queue (producer: can_rx_receive; consumer: clock thread) */
    can_frame_t     q[QUEUE_CAP];
    int             q_head, q_tail, q_len;

    /* windowed clock */
    uint64_t        now_ps, granted_upper_ps, max_skew_ps, bound_ps;
    uint64_t        peer_last_from, peer_upper;
    int             peer_seen;
    int             ts_stop, ts_running;
    /* upward readiness wave */
    int             wired, downstream_ready, n_downstream, upstream_idx;
    int             head, chain_classified;
    pthread_t       clock_thread;
    pthread_mutex_t mu;
    pthread_cond_t  cv;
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
 * but never advance past it until the peer joins — stops a sink lapping a peer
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

/* Inbound on fss/time: fold the peer's window in. */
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
        n->peer_upper = UINT64_MAX;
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
    memcpy(buf + 0, &unit, 4); memcpy(buf + 4, &pad, 4);
    memcpy(buf + 8, &lower_ps, 8); memcpy(buf + 16, &upper, 8);
    fss_carrier_t c; memset(&c, 0, sizeof(c));
    c.id = FSS_TIME_ID; c.data_ptr = buf; c.data_size = TW_SIZE;
    return n->time_ep.send(n->time_ep.send_ctx, &c);
}

/* Announce Elaborated UP to the upstream time-peer (non-head sink always uses
 * the fss/time endpoint as upstream).  Retry until delivered (readiness
 * handshake, NOT a data window). */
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

/* Deliver one queued can::frame to the FMU and step by dt (event mode). */
static void fmu_deliver_and_step(node_t *n, const can_frame_t *f, double t, double dt)
{
    uint32_t id;  memcpy(&id,  f->bytes + 0, 4);
    uint16_t dlc; memcpy(&dlc, f->bytes + 6, 2);
    if (dlc > 8) dlc = 8;
    uint8_t op_buf[OP_BUF_SIZE];
    fmi3LsBusUtilBufferInfo info;
    FMI3_LS_BUS_BUFFER_INFO_INIT(&info, op_buf, OP_BUF_SIZE);
    FMI3_LS_BUS_CAN_CREATE_OP_CAN_TRANSMIT(&info, id, /*ide=*/0, /*rtr=*/0, dlc, f->bytes + 8);
    if (!info.status) { fss_fmi_step(n->fmi, t, dt); return; }
    size_t op_len = (size_t)FMI3_LS_BUS_BUFFER_LENGTH(&info);
    fss_fmi_enter_event(n->fmi);
    fss_fmi_set_clock(n->fmi, VR_RX_CLOCK);
    fss_fmi_set_binary(n->fmi, VR_RX_DATA, op_buf, op_len);
    fss_fmi_advance(n->fmi, t, dt);   /* dt is the CAPPED step — the FMU step clamp */
}

/* The clock thread: advance now toward granted_upper in quantum steps, stepping
 * the FMU by the CAPPED dt each time (delivering a queued frame if any), send our
 * window, block at the bound; on stop send open_window + report. */
static void *clock_thread(void *arg)
{
    node_t *n = (node_t *)arg;
    const uint64_t q = TIME_QUANTUM_PS;
    send_sim_up(n);   /* announce Elaborated UP before advancing time */
    for (;;) {
        uint64_t old_now, next; int have; can_frame_t f;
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
        have = 0;
        if (n->q_len > 0) {
            f = n->q[n->q_head];
            n->q_head = (n->q_head + 1) % QUEUE_CAP;
            n->q_len--;
            have = 1;
        }
        if (n->peer_seen && n->peer_upper != UINT64_MAX) {
            uint64_t a = next, b = n->peer_last_from;
            uint64_t gap = a > b ? a - b : b - a;
            if (gap > n->max_skew_ps) n->max_skew_ps = gap;
        }
        pthread_mutex_unlock(&n->mu);

        double t  = (double)old_now / 1e12;
        double dt = (double)(next - old_now) / 1e12;
        if (have) fmu_deliver_and_step(n, &f, t, dt);
        else      fss_fmi_step(n->fmi, t, dt);   /* idle step, also CAPPED */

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
 * field stores are safe).  "frames" = how many frames to await before teardown
 * (mirrors the initiator's production count). */
static int config_receive(void *self, fss_carrier_t *c)
{
    node_t *n = (node_t *)self;
    if (!c || c->id != FSS_CONFIG_ID || !c->data_ptr) return FSS_SEND_NO_RECEIVER;
    const char *json = (const char *)c->data_ptr + 16;   /* ParamValue@16 */
    uint64_t v = 0;
    if (fss_cfg_json_get_u64(json, "frames", &v)) n->expect_frames = v;
    int32_t st = 0; memcpy((char *)c->data_ptr + 56, &st, 4);    /* Status = Ok */
    return FSS_SEND_OK;
}

/* fss/sim: upward readiness wave dispatcher.
 *   Bound|Started → classify chain + mark wired + try_start (sink starts immediately);
 *   Elaborated    → count downstream peer + try_start;
 *   Stopped       → existing stop. */
static int sim_receive(void *self, fss_carrier_t *c)
{
    node_t *n = (node_t *)self;
    if (!c || !c->data_ptr || c->data_size < 4) return FSS_SEND_OK;
    uint32_t code; memcpy(&code, c->data_ptr, 4);
    if (code == SIM_BOUND || code == SIM_STARTED) {
        if (!n->chain_classified) {
            /* Target is a SINK: single fss/time peer is upstream (idx=0),
             * no downstream — starts as soon as wired. */
            n->head         = (n->sim.send != NULL);
            n->upstream_idx = n->head ? -1 : 0;   /* non-head: upstream = peer 0 */
            n->n_downstream = 0;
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

/* Inbound can::frame: queue it + count (no FMU touch); stop the clock at EXPECT. */
static int can_rx_receive(void *self, fss_carrier_t *c)
{
    node_t *n = (node_t *)self;
    if (!c || c->id != FSS_CAN_ID || !c->data_ptr || c->data_size < 16)
        return FSS_SEND_NO_RECEIVER;
    const uint8_t *b = (const uint8_t *)c->data_ptr;
    int stop_now = 0;
    pthread_mutex_lock(&n->mu);
    memcpy(&n->last_id, b + 0, 4);
    n->last_b0 = b[8];
    n->rx++;
    if (n->q_len < QUEUE_CAP) {
        memcpy(n->q[n->q_tail].bytes, b, 16);
        n->q_tail = (n->q_tail + 1) % QUEUE_CAP;
        n->q_len++;
    }
    if (n->rx >= n->expect_frames) { n->ts_stop = 1; stop_now = 1; }
    pthread_cond_broadcast(&n->cv);
    pthread_mutex_unlock(&n->mu);
    (void)stop_now;
    return FSS_SEND_OK;
}

FSS_EXPORT fss_node_t *fss_create(fss_transport_t *transport, const char *name)
{
    (void)transport;
    node_t *n = (node_t *)calloc(1, sizeof(*n));
    if (!n) return NULL;
    strncpy(n->name, (name && *name) ? name : "fmi-dev", sizeof(n->name) - 1);
    n->fmi = fss_fmi_open(FSS_FMU_PATH);
    if (!n->fmi) { free(n); return NULL; }
    n->granted_upper_ps = TIME_QUANTUM_PS;
    n->bound_ps = TIME_QUANTUM_PS;
    n->expect_frames = EXPECT_FRAMES;
    {
        const char *be = getenv("FSS_TIMESYNC_BOUND_NS");
        if (be) { char *e; unsigned long long v = strtoull(be, &e, 10);
                  if (e != be) n->bound_ps = (uint64_t)v * 1000ull; }
    }
    pthread_mutex_init(&n->mu, NULL);
    pthread_cond_init(&n->cv, NULL);
    n->can_rx.self    = n; n->can_rx.receive  = can_rx_receive;
    n->time_ep.self   = n; n->time_ep.receive = time_receive;
    n->sim.self       = n; n->sim.receive     = sim_receive;
    n->config_ep.self = n; n->config_ep.receive = config_receive;
    return (fss_node_t *)n;
}

FSS_EXPORT fss_endpoint_t *fss_get_endpoint(fss_node_t *node, const char *endpoint_name)
{
    node_t *n = (node_t *)node;
    if (strcmp(endpoint_name, "can_rx") == 0)   return &n->can_rx;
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
    printf("FMI CAN TARGET PASS: rx=%u last_id=0x%X last_b0=%u\n",
           n->rx, n->last_id, n->last_b0);
    fflush(stdout);
    fss_fmi_close(n->fmi);
    free(n);
}
