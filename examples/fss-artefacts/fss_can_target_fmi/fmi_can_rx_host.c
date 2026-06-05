/*
 * fmi_can_rx_host.c — pure-C FSS test host for the fss_can_target_fmi artefact.
 *
 * Mirrors examples/fss_inproc_multinode/multinode.c: dlopens the inproc
 * transport plugin, opens the fss_can_target_fmi MODULE, binds a local endpoint
 * to "fmican/can_rx", sends N can::frame carriers, and asserts every send
 * returns FSS_SEND_OK (the artefact self-verifies RxCount/LastId on each
 * delivery).
 *
 * argv[1] = inproc transport module path
 * argv[2] = fss_can_target_fmi artefact module path
 *
 * Each carrier is an inline 16-byte can::frame buffer (per frame.jsonnet):
 *   @0  u32  id=0x100
 *   @4  u8   ide=0 (Standard 11-bit)
 *   @5  u8   rtr=0 (data frame = Write = 0)
 *   @6  u16  dlc=1
 *   @8  [8]  data — data[0]=loop counter i, rest zero
 */

#include "fss/transport_abi.h"
#include "fss/known_carriers/can_id.h"

#include <dlfcn.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define N_FRAMES   8
#define CAN_ID     0x100u

int main(int argc, char *argv[])
{
    if (argc != 3) {
        fprintf(stderr, "usage: %s <transport-module> <fss_can_target_fmi-module>\n", argv[0]);
        return 2;
    }

    /* Load the inproc transport plugin. */
    void *transport_dl = dlopen(argv[1], RTLD_NOW | RTLD_LOCAL);
    if (!transport_dl) {
        fprintf(stderr, "[FAIL] dlopen transport %s: %s\n", argv[1], dlerror());
        return 1;
    }

    typedef fss_transport_t *(*create_fn_t)(const char *);
    typedef void             (*destroy_fn_t)(fss_transport_t *);

    create_fn_t  create_fn  = (create_fn_t) dlsym(transport_dl, "fss_transport_create");
    destroy_fn_t destroy_fn = (destroy_fn_t)dlsym(transport_dl, "fss_transport_destroy");
    if (!create_fn || !destroy_fn) {
        fprintf(stderr, "[FAIL] dlsym transport factory: %s\n", dlerror());
        dlclose(transport_dl);
        return 1;
    }

    fss_transport_t *t = create_fn(NULL);
    if (!t) {
        fprintf(stderr, "[FAIL] fss_transport_create returned NULL\n");
        dlclose(transport_dl);
        return 1;
    }

    /* Open the fss_can_target_fmi artefact node. */
    char open_str[512];
    snprintf(open_str, sizeof(open_str), "fmican=%s", argv[2]);
    fss_node_t *node = t->open(t->self, open_str);
    if (!node) {
        fprintf(stderr, "[FAIL] transport open(%s)\n", open_str);
        destroy_fn(t); dlclose(transport_dl);
        return 1;
    }

    /* Bind a local endpoint to "fmican/can_rx". */
    fss_endpoint_t ep;
    memset(&ep, 0, sizeof(ep));
    if (t->bind(t->self, &ep, "fmican/can_rx") != FSS_SEND_OK) {
        fprintf(stderr, "[FAIL] bind fmican/can_rx\n");
        t->close(t->self, node);
        destroy_fn(t); dlclose(transport_dl);
        return 1;
    }

    /* Send N can::frame carriers. */
    int fail = 0;
    for (int i = 0; i < N_FRAMES; ++i) {
        /* Build the inline 16-byte can::frame buffer. */
        uint8_t frame[16];
        memset(frame, 0, sizeof(frame));

        /* @0  u32  id = 0x100 (little-endian) */
        uint32_t id = CAN_ID;
        memcpy(frame + 0, &id, 4);
        /* @4  u8   ide = 0 (Standard) */
        frame[4] = 0;
        /* @5  u8   rtr = 0 (data frame) */
        frame[5] = 0;
        /* @6  u16  dlc = 1 */
        uint16_t dlc = 1;
        memcpy(frame + 6, &dlc, 2);
        /* @8  data[0] = loop counter */
        frame[8] = (uint8_t)i;

        fss_carrier_t carrier;
        memset(&carrier, 0, sizeof(carrier));
        carrier.id        = FSS_CAN_ID;
        carrier.data_ptr  = frame;
        carrier.data_size = 16;

        int rc = ep.send(ep.send_ctx, &carrier);
        if (rc != FSS_SEND_OK) {
            fprintf(stderr, "[FAIL] frame %d: send returned %d\n", i, rc);
            fail = 1;
        }
    }

    /* Teardown. */
    t->close(t->self, node);
    destroy_fn(t);
    dlclose(transport_dl);

    if (!fail) {
        printf("[OK] fmi-can-rx: %d frames received by the FMU\n", N_FRAMES);
        return 0;
    } else {
        printf("[FAIL] fmi-can-rx: one or more frames not received correctly\n");
        return 1;
    }
}
