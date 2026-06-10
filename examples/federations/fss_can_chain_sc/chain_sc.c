/*
 * chain_sc.c — the faithful CAN chain, all SystemC, over in-proc:
 *
 *     can_initiator ──(TLM TX-write, round-trip)──▶ can_controller ──(can::frame, one-way)──▶ can_target
 *
 * Proves the faithful model end-to-end: a SystemC initiator emits N TLM register
 * writes (a live tlm_generic_payload — FSS_TLM_ID), the SystemC controller takes
 * the zero-copy fast path (static_cast the live gp), DERIVES a can::frame, and
 * broadcasts it one-way to the SystemC CAN device.  Central-deploy wiring (the
 * shape platform_host will generalise): two transports — hop1 opens init+ctrl,
 * hop2 opens the device — and the controller's two endpoints are bound by
 * different transports (tx via hop1, can_tx via hop2).
 *
 *   argv[1] = fss_inproc module
 *   argv[2] = can_initiator artefact   argv[3] = can_controller artefact
 *   argv[4] = can_target (device) artefact
 *
 * Oracle: the device prints "SC CAN TARGET PASS: rx=16 last_id=0x100 last_b0=15"
 * on teardown (the ctest PASS_REGULAR_EXPRESSION).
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

    /* Two transports: hop1 (init↔ctrl), hop2 (ctrl↔device). */
    fss_transport_t *t1 = create(NULL);
    fss_transport_t *t2 = create(NULL);
    if (!t1 || !t2) { fprintf(stderr, "[FAIL] transport create\n"); return 1; }

    char oi[600], oc[600], od[600];
    snprintf(oi, sizeof(oi), "init=%s", argv[2]);
    snprintf(oc, sizeof(oc), "ctrl=%s", argv[3]);
    snprintf(od, sizeof(od), "dev=%s",  argv[4]);

    fss_node_t *init = t1->open(t1->self, oi);
    fss_node_t *ctrl = t1->open(t1->self, oc);
    fss_node_t *dev  = t2->open(t2->self, od);
    if (!init || !ctrl || !dev) { fprintf(stderr, "[FAIL] open nodes\n"); return 1; }

    /* hop2: controller.can_tx -> device.can_rx (binds the SC device's bw stub in
     * the bind window).  The controller was opened by t1; its can_tx is bound by
     * t2 — two endpoints, two transports. */
    fss_endpoint_t *can_tx = t1->get_endpoint(t1->self, ctrl, "can_tx");
    if (!can_tx || t2->bind(t2->self, can_tx, "dev/can_rx") != FSS_SEND_OK) {
        fprintf(stderr, "[FAIL] bind ctrl/can_tx -> dev/can_rx\n"); return 1;
    }

    /* hop1: initiator.socket -> controller.tx (round-trip). */
    fss_endpoint_t *init_out = t1->get_endpoint(t1->self, init, "socket");
    if (!init_out || t1->bind(t1->self, init_out, "ctrl/tx") != FSS_SEND_OK) {
        fprintf(stderr, "[FAIL] bind init/socket -> ctrl/tx\n"); return 1;
    }

    /* Start downstream-first: device, controller, then initiator (which sends on
     * Started).  Every node is kernel-bearing now — the controller too — so each
     * needs a Started to run its kernel.  (A non-SC node ignores fss/sim it does
     * not provide; send_to to a missing port is a harmless no-op.) */
    send_sim(t2, "dev/fss/sim",  SIM_STARTED);
    send_sim(t1, "ctrl/fss/sim", SIM_STARTED);
    send_sim(t1, "init/fss/sim", SIM_STARTED);

    /* The initiator's SC_THREAD drives the frames on its kernel thread; give the
     * synchronous chain time to complete before teardown. */
    msleep(300);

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
