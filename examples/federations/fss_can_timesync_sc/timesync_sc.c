/*
 * timesync_sc.c — the all-SystemC CAN time-sync bench:
 *
 *   can_initiator_paced ──(TLM, round-trip: poll + write)──▶ can_controller_queued
 *                                                                   │
 *                                                       (can::frame, one-way)
 *                                                                   ▼
 *                                                            can_target
 *
 * Same data path as chain_sc.c, but with the FSS time-sync wiring: the initiator
 * and controller each bind their `fss/time` control port to the other, so the
 * binding engages an sc_sync_window on each and the two kernels exchange time
 * windows (core_protocols/time-sync) — keeping their clocks within quantum × hops.
 *
 * Both nodes are FREE-RUNNING (the initiator paces+polls on its own clock, the
 * controller drains its TX FIFO on its own clock), so each reaches its window
 * bound independently and can hand a window back to a suspended peer — the
 * symmetric-ticker regime the windowed sync needs (no causal master/slave stall).
 *
 * For this first wiring the DEVICE is not time-synced (the controller has a
 * single fss/time peer — the initiator — so no multi-endpoint aggregation is
 * needed yet); the device just receives frames and prints the oracle.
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

    fss_transport_t *t1 = create(NULL);   /* hop1: init <-> ctrl */
    fss_transport_t *t2 = create(NULL);   /* hop2: ctrl  -> dev  */
    if (!t1 || !t2) { fprintf(stderr, "[FAIL] transport create\n"); return 1; }

    char oi[600], oc[600], od[600];
    snprintf(oi, sizeof(oi), "init=%s", argv[2]);
    snprintf(oc, sizeof(oc), "ctrl=%s", argv[3]);
    snprintf(od, sizeof(od), "dev=%s",  argv[4]);

    fss_node_t *init = t1->open(t1->self, oi);
    fss_node_t *ctrl = t1->open(t1->self, oc);
    fss_node_t *dev  = t2->open(t2->self, od);
    if (!init || !ctrl || !dev) { fprintf(stderr, "[FAIL] open nodes\n"); return 1; }

    /* hop2: controller.can_tx -> device.can_rx (one-way can::frame). */
    fss_endpoint_t *can_tx = t1->get_endpoint(t1->self, ctrl, "can_tx");
    if (!can_tx || t2->bind(t2->self, can_tx, "dev/can_rx") != FSS_SEND_OK) {
        fprintf(stderr, "[FAIL] bind ctrl/can_tx -> dev/can_rx\n"); return 1;
    }

    /* hop1: initiator.socket -> controller.tx (round-trip poll + write). */
    fss_endpoint_t *init_out = t1->get_endpoint(t1->self, init, "socket");
    if (!init_out || t1->bind(t1->self, init_out, "ctrl/tx") != FSS_SEND_OK) {
        fprintf(stderr, "[FAIL] bind init/socket -> ctrl/tx\n"); return 1;
    }

    /* TIME-SYNC: bind fss/time both ways between initiator and controller, in the
     * bind window (before Started) so each binding sees fss/time bound and engages
     * its sc_sync_window.  The binding's fss/time port is bidirectional: it both
     * RECEIVES the peer's window (time_receive) and SENDS its own (the send is
     * installed here by bind). */
    fss_endpoint_t *init_time = t1->get_endpoint(t1->self, init, "fss/time");
    fss_endpoint_t *ctrl_time = t1->get_endpoint(t1->self, ctrl, "fss/time");
    if (!init_time || !ctrl_time) {
        fprintf(stderr, "[FAIL] fss/time endpoint missing\n"); return 1;
    }
    if (t1->bind(t1->self, init_time, "ctrl/fss/time") != FSS_SEND_OK ||
        t1->bind(t1->self, ctrl_time, "init/fss/time") != FSS_SEND_OK) {
        fprintf(stderr, "[FAIL] bind fss/time init<->ctrl\n"); return 1;
    }

    /* Start downstream-first: device, controller, then initiator. */
    send_sim(t2, "dev/fss/sim",  SIM_STARTED);
    send_sim(t1, "ctrl/fss/sim", SIM_STARTED);
    send_sim(t1, "init/fss/sim", SIM_STARTED);

    /* Under time-sync the two kernels ping-pong a window per quantum (1 µs) over
     * ~160 µs of sim time — ~160 cross-thread exchanges — so the wall time is
     * dominated by that handshake, not the trivial per-frame work.  Give it a
     * generous budget to drain all 16 frames (actual completion ~1.5 s). */
    msleep(2500);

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
