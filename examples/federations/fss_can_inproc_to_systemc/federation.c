/*
 * federation.c — C host: send 16 can::frames to the SystemC CAN target artefact
 * over the inproc transport.  The SystemC member of the CAN corpus, driven the
 * same way as fss_can_inproc_to_rust — but the SC artefact runs a kernel, so the
 * host opens it, sends sim::event{Started} to spin the kernel up, drives the
 * frames to "can_rx", then tears down (the model's dtor prints the oracle).
 *
 * Each can::frame is a 16-byte flat carrier (id u32@0, ide@4, op@5, dlc u16@6,
 * data@8) tagged with FSS_CAN_ID + FSS_CAN_META — the meta lets the systemc_tlm
 * binding resolve the txn:: fields (Locator/Operation/Length/Data) and map them
 * onto the model's b_transport (address=id, data_length=dlc, data=payload).
 * txn::Data is INLINE here (classic CAN ≤8 bytes), which the binding aliases in
 * place rather than dereferencing.
 *
 *   argv[1] = fss_inproc transport module
 *   argv[2] = fss_can_target_systemc artefact module
 *
 * Oracle: the artefact prints "SC CAN TARGET PASS: rx=16 last_id=0x100 last_b0=15"
 * on teardown (the ctest PASS_REGULAR_EXPRESSION).
 */
#include "fss/transport_abi.h"
#include "fss/known_carriers/can_id.h"   /* FSS_CAN_ID, FSS_CAN_META */
#include "fss/core_protocols/sim.h"      /* FSS_SIM_ID */

#include <dlfcn.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define N_FRAMES 16
#define CAN_ID   0x100u

/* sim::EventCode values (atoms/sim/EventCode.libsonnet; not emitted as C). */
#define SIM_STARTED 2u
#define SIM_STOPPED 5u

typedef fss_transport_t *(*create_fn_t)(const char *);
typedef void             (*destroy_fn_t)(fss_transport_t *);

static int send_sim(fss_transport_t *t, const char *port, uint32_t code)
{
    uint8_t buf[4];
    memcpy(buf, &code, sizeof(code));
    fss_carrier_t c;
    memset(&c, 0, sizeof(c));
    c.id        = FSS_SIM_ID;
    c.data_ptr  = buf;
    c.data_size = sizeof(buf);
    return t->send_to(t->self, port, &c);
}

int main(int argc, char *argv[])
{
    if (argc != 3) {
        fprintf(stderr, "usage: %s <inproc-module> <sc-can-artefact-module>\n", argv[0]);
        return 2;
    }

    void *dl = dlopen(argv[1], RTLD_NOW | RTLD_LOCAL);
    if (!dl) { fprintf(stderr, "[FAIL] dlopen %s: %s\n", argv[1], dlerror()); return 1; }
    create_fn_t  create  = (create_fn_t) dlsym(dl, "fss_transport_create");
    destroy_fn_t destroy = (destroy_fn_t)dlsym(dl, "fss_transport_destroy");
    if (!create || !destroy) { fprintf(stderr, "[FAIL] dlsym: %s\n", dlerror()); return 1; }

    fss_transport_t *t = create(NULL);
    if (!t) { fprintf(stderr, "[FAIL] transport create\n"); dlclose(dl); return 1; }

    char open_str[600];
    snprintf(open_str, sizeof(open_str), "scdev=%s", argv[2]);
    fss_node_t *node = t->open(t->self, open_str);
    if (!node) { fprintf(stderr, "[FAIL] open(%s)\n", open_str); destroy(t); dlclose(dl); return 1; }

    /* Bind in the bind window (before Started): resolving "scdev/can_rx" binds
     * the model target socket's bw stub, which elaboration then requires. */
    fss_endpoint_t ep;
    memset(&ep, 0, sizeof(ep));
    if (t->bind(t->self, &ep, "scdev/can_rx") != FSS_SEND_OK || !ep.send) {
        fprintf(stderr, "[FAIL] bind scdev/can_rx\n");
        t->close(t->self, node); destroy(t); dlclose(dl); return 1;
    }

    /* Spin the SystemC kernel up (elaborate + run); blocks until running. */
    if (send_sim(t, "scdev/fss/sim", SIM_STARTED) != FSS_SEND_OK) {
        fprintf(stderr, "[FAIL] send Started\n");
        t->close(t->self, node); destroy(t); dlclose(dl); return 1;
    }

    int fail = 0;
    for (int i = 0; i < N_FRAMES && !fail; i++) {
        uint8_t frame[16];
        memset(frame, 0, sizeof(frame));
        uint32_t id = CAN_ID;
        memcpy(frame + 0, &id, 4);     /* @0 u32 id           */
        frame[4] = 0;                   /* @4 ide=Standard     */
        frame[5] = 0;                   /* @5 op=Write         */
        uint16_t dlc = 1;
        memcpy(frame + 6, &dlc, 2);    /* @6 u16 dlc=1        */
        frame[8] = (uint8_t)i;          /* @8 data[0]          */

        fss_carrier_t c;
        memset(&c, 0, sizeof(c));
        c.id        = FSS_CAN_ID;
        c.data_ptr  = frame;
        c.data_size = sizeof(frame);
        c.meta_ptr  = (void *)FSS_CAN_META;   /* read-only on the receive path */
        c.meta_size = sizeof(FSS_CAN_META);

        int rc = ep.send(ep.send_ctx, &c);
        if (rc != FSS_SEND_OK) {
            fprintf(stderr, "[FAIL] frame %d: send rc=%d\n", i, rc);
            fail = 1;
        }
    }

    /* Stop + tear down: the artefact's model dtor prints the oracle. */
    send_sim(t, "scdev/fss/sim", SIM_STOPPED);
    t->close(t->self, node);
    destroy(t);
    dlclose(dl);

    return fail ? 1 : 0;
}
