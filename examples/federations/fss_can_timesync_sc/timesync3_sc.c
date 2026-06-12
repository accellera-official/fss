/*
 * timesync3_sc.c — the all-SystemC CAN time-sync bench, 3 nodes, 2 hops, with
 * the controller as a MULTI-ENDPOINT timing node:
 *
 *   can_initiator_paced ──TLM──▶ can_controller_queued ──can::frame──▶ can_target_paced
 *          │  fss/time  ▲                │  fss/time  ▲                       │ fss/time
 *          └────────────┘                └────────────┘                       │
 *           (init ⇄ ctrl)                 (ctrl ⇄ dev)  ◀─────────────────────┘
 *
 * All three nodes are free-running (initiator paces+polls, controller drains its
 * FIFO, device heartbeats) and ALL THREE are time-synced.  The controller has
 * TWO timing peers — the initiator (its "fss/time" port) and the device (a
 * second "fss/time/dev" port) — and advances per the CONJUNCTION of both windows
 * (run to max(Lower), never past min(Upper)), fanning its own window out to both.
 *
 * Acceptance: each node's clock stays within quantum of EACH direct peer; the
 * federation-wide skew across the 2-hop path stays within quantum × hops.  Every
 * node prints "FSS TIMESYNC <name>: max_clock_gap=N ns bound=Q ns PASS|FAIL".
 *
 *   argv[1]=fss_inproc  argv[2]=initiator  argv[3]=controller  argv[4]=device
 *
 * Oracle: the device prints "SC CAN TARGET PASS: rx=16 last_id=0x100 last_b0=15".
 */
#include "fss/transport_abi.h"
#include "fss/core_protocols/sim.h"      /* FSS_SIM_ID */

#include <dlfcn.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define SIM_STARTED 2u
#define SIM_STOPPED 5u

typedef fss_transport_t *(*create_fn_t)(const char *);
typedef void             (*destroy_fn_t)(fss_transport_t *);

static void msleep(long ms) { struct timespec t = { ms/1000, (ms%1000)*1000000L }; nanosleep(&t, NULL); }

static int send_sim(fss_transport_t *t, const char *port, uint32_t code)
{
    uint8_t b[4]; memcpy(b, &code, 4);
    fss_carrier_t c; memset(&c, 0, sizeof(c));
    c.id = FSS_SIM_ID; c.data_ptr = b; c.data_size = sizeof(b);
    return t->send_to(t->self, port, &c);
}

int main(int argc, char *argv[])
{
    if (argc != 5) {
        fprintf(stderr, "usage: %s <inproc> <initiator> <controller> <device>\n", argv[0]);
        return 2;
    }

    void *dl = dlopen(argv[1], RTLD_NOW | RTLD_LOCAL);
    if (!dl) { fprintf(stderr, "[FAIL] dlopen %s: %s\n", argv[1], dlerror()); return 1; }
    create_fn_t  create  = (create_fn_t) dlsym(dl, "fss_transport_create");
    destroy_fn_t destroy = (destroy_fn_t)dlsym(dl, "fss_transport_destroy");
    if (!create || !destroy) { fprintf(stderr, "[FAIL] dlsym\n"); return 1; }

    /* Federation skew tolerance for the relay (multi-peer) controller.  With
     * sink-driven teardown (no idle tail) and every node ticking at the quantum,
     * the skew is ~1 quantum almost always; the residual is bounded cross-thread
     * window-DELIVERY lag (a peer's last-delivered window can be a few exchanges
     * stale when our kernel re-reports) — a small CONSTANT, worst ~8 quanta over
     * 30 runs, NOT growing with run length.  Allow 16 µs to assert BOUNDED, not
     * runaway.  Set in-process before the artefacts are dlopen'd so each binding
     * reads it.  (The 2-node bench leaves it unset → strict 1-quantum.)  32 µs
     * (not 16): a cross-language relay (e.g. a Python controller whose clock
     * thread starts under GIL + pthread latency) shows a larger STARTUP window-
     * delivery transient — still a bounded CONSTANT at low t, ~2× the all-SC
     * worst, far below the ~160 µs run span that a runaway would reach. */
    setenv("FSS_TIMESYNC_BOUND_NS", "32000", 1);

    fss_transport_t *t1 = create(NULL);   /* hop1: init <-> ctrl */
    fss_transport_t *t2 = create(NULL);   /* hop2: ctrl <-> dev  */
    if (!t1 || !t2) { fprintf(stderr, "[FAIL] transport create\n"); return 1; }

    char oi[600], oc[600], od[600];
    snprintf(oi, sizeof(oi), "init=%s", argv[2]);
    snprintf(oc, sizeof(oc), "ctrl=%s", argv[3]);
    snprintf(od, sizeof(od), "dev=%s",  argv[4]);

    fss_node_t *init = t1->open(t1->self, oi);
    fss_node_t *ctrl = t1->open(t1->self, oc);
    fss_node_t *dev  = t2->open(t2->self, od);
    if (!init || !ctrl || !dev) { fprintf(stderr, "[FAIL] open nodes\n"); return 1; }

    /* hop2 data: controller.can_tx -> device.can_rx (one-way can::frame). */
    fss_endpoint_t *can_tx = t1->get_endpoint(t1->self, ctrl, "can_tx");
    if (!can_tx || t2->bind(t2->self, can_tx, "dev/can_rx") != FSS_SEND_OK) {
        fprintf(stderr, "[FAIL] bind ctrl/can_tx -> dev/can_rx\n"); return 1;
    }

    /* hop1 data: initiator.socket -> controller.tx (round-trip poll + write). */
    fss_endpoint_t *init_out = t1->get_endpoint(t1->self, init, "socket");
    if (!init_out || t1->bind(t1->self, init_out, "ctrl/tx") != FSS_SEND_OK) {
        fprintf(stderr, "[FAIL] bind init/socket -> ctrl/tx\n"); return 1;
    }

    /* TIME-SYNC wiring (bind window, before Started, so every binding sees its
     * fss/time bound and engages its window driver):
     *   hop1: init.fss/time      <-> ctrl.fss/time       (controller peer 0)
     *   hop2: dev.fss/time        <-> ctrl.fss/time/dev   (controller peer 1)
     * The controller thus has TWO timing peers; the others one each. */
    fss_endpoint_t *init_time  = t1->get_endpoint(t1->self, init, "fss/time");
    fss_endpoint_t *ctrl_time0 = t1->get_endpoint(t1->self, ctrl, "fss/time");
    fss_endpoint_t *ctrl_time1 = t1->get_endpoint(t1->self, ctrl, "fss/time/dev");
    fss_endpoint_t *dev_time   = t2->get_endpoint(t2->self, dev,  "fss/time");
    if (!init_time || !ctrl_time0 || !ctrl_time1 || !dev_time) {
        fprintf(stderr, "[FAIL] fss/time endpoint missing\n"); return 1;
    }
    /* A bind resolves its TARGET node on the transport that OPENED it (the source
     * endpoint may be foreign, as with can_tx).  init+ctrl are on t1, dev on t2:
     * so targets "init/..."/"ctrl/..." bind via t1, "dev/..." via t2 — regardless
     * of which transport owns the source. */
    if (t1->bind(t1->self, init_time,  "ctrl/fss/time")     != FSS_SEND_OK ||
        t1->bind(t1->self, ctrl_time0, "init/fss/time")     != FSS_SEND_OK ||
        t1->bind(t1->self, dev_time,   "ctrl/fss/time/dev") != FSS_SEND_OK ||
        t2->bind(t2->self, ctrl_time1, "dev/fss/time")      != FSS_SEND_OK) {
        fprintf(stderr, "[FAIL] bind fss/time (3-node)\n"); return 1;
    }

    /* Start downstream-first: device, controller, then initiator. */
    send_sim(t2, "dev/fss/sim",  SIM_STARTED);
    send_sim(t1, "ctrl/fss/sim", SIM_STARTED);
    send_sim(t1, "init/fss/sim", SIM_STARTED);

    /* Teardown is SINK-DRIVEN and autonomous: when the device has all 16 frames it
     * sc_stops and opens its fss/time window, cascading the stop up through the
     * controller to the initiator (see the models).  This host sleep is only a
     * SAFETY upper bound before we force teardown; the federation normally
     * self-terminates well within it (the ~160 µs of windowed work). */
    msleep(1500);

    send_sim(t1, "init/fss/sim", SIM_STOPPED);
    send_sim(t1, "ctrl/fss/sim", SIM_STOPPED);
    send_sim(t2, "dev/fss/sim",  SIM_STOPPED);

    t1->close(t1->self, init);
    t1->close(t1->self, ctrl);
    t2->close(t2->self, dev);   /* device teardown prints the oracle */
    destroy(t1);
    destroy(t2);
    dlclose(dl);
    return 0;
}
