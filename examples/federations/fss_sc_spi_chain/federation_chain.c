/*
 * federation_chain.c — 3-node SystemC federation over FSS in-proc:
 *
 *     initiator ──▶ controller (bridge) ──▶ memory
 *
 * Three independent SystemC artefacts, each its own dlopen'd kernel, wired into
 * a chain. The initiator writes 0xDEADBEEF and reads it back; the controller
 * decodes the address and FORWARDS the memory-region transaction to the
 * downstream memory; the response rides back up the chain. The initiator prints
 * "FEDERATION PASS" (the ctest oracle) only if the value round-trips — which it
 * can only do if all THREE hops work.
 *
 *   argv[1] = transport module       (fss_inproc)
 *   argv[2] = memory module          (fss_spi_memory_systemc)      — downstream target
 *   argv[3] = controller module      (fss_spi_controller_systemc)  — the bridge
 *   argv[4] = initiator module       (fss_initiator_systemc)       — the driver
 *
 * The controller maps its downstream memory at 0x1000 (addresses below that are
 * its own registers). So the initiator must target the memory region to reach
 * memory: we set FSS_TARGET_ADDR=0x1000 before opening it. (Targeting 0 would
 * hit the controller's registers and only exercise 2 of the 3 hops.)
 *
 * Start order is DOWNSTREAM-FIRST (mem, then ctrl, then ini): each node must be
 * elaborated and running before the node upstream of it drives a transaction in.
 */
#include "fss/transport_abi.h"
#include "fss/core_protocols/sim.h"   /* FSS_SIM_ID */

#include <dlfcn.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define SIM_EVENTCODE_STARTED 2u
#define SIM_EVENTCODE_STOPPED 5u

static int send_sim_event(fss_transport_t *t, const char *locator, uint32_t code)
{
    uint8_t buf[4] = { 0 };
    memcpy(buf, &code, sizeof(code));
    fss_carrier_t c;
    memset(&c, 0, sizeof(c));
    c.id        = FSS_SIM_ID;
    c.data_ptr  = buf;
    c.data_size = sizeof(buf);
    return t->send_to(t->self, locator, &c);
}

int main(int argc, char *argv[])
{
    void            *transport_dl = NULL;
    fss_transport_t *t            = NULL;
    fss_node_t      *mem          = NULL;
    fss_node_t      *ctrl         = NULL;
    fss_node_t      *ini          = NULL;
    fss_endpoint_t  *ctrl_out     = NULL;
    fss_endpoint_t  *ini_ep       = NULL;
    int              rc           = 1;

    typedef fss_transport_t *(*create_fn_t)(const char *);
    typedef void             (*destroy_fn_t)(fss_transport_t *);
    create_fn_t  create_fn  = NULL;
    destroy_fn_t destroy_fn = NULL;

    if (argc != 5) {
        fprintf(stderr, "usage: %s <transport> <memory> <controller> <initiator>\n", argv[0]);
        return 2;
    }

    /* The initiator must target the controller's memory region (0x1000) so the
     * transaction is forwarded to memory.  Set before opening it. */
    setenv("FSS_TARGET_ADDR", "0x1000", 1);

    transport_dl = dlopen(argv[1], RTLD_NOW | RTLD_LOCAL);
    if (!transport_dl) { fprintf(stderr, "[FAIL] dlopen transport: %s\n", dlerror()); return 1; }
    create_fn  = (create_fn_t) dlsym(transport_dl, "fss_transport_create");
    destroy_fn = (destroy_fn_t)dlsym(transport_dl, "fss_transport_destroy");
    if (!create_fn || !destroy_fn) {
        fprintf(stderr, "[FAIL] dlsym transport factory: %s\n", dlerror());
        dlclose(transport_dl); return 1;
    }
    t = create_fn(NULL);
    if (!t) { fprintf(stderr, "[FAIL] transport create\n"); dlclose(transport_dl); return 1; }

    {
        char om[1024], oc[1024], oi[1024];
        snprintf(om, sizeof(om), "mem=%s",  argv[2]);
        snprintf(oc, sizeof(oc), "ctrl=%s", argv[3]);
        snprintf(oi, sizeof(oi), "ini=%s",  argv[4]);
        mem  = t->open(t->self, om);
        if (!mem)  { fprintf(stderr, "[FAIL] open mem\n");  goto cleanup; }
        ctrl = t->open(t->self, oc);
        if (!ctrl) { fprintf(stderr, "[FAIL] open ctrl\n"); goto cleanup; }
        ini  = t->open(t->self, oi);
        if (!ini)  { fprintf(stderr, "[FAIL] open ini\n");  goto cleanup; }
    }

    /* Wire the chain: controller.initiator_socket -> memory;
     * initiator -> controller.target_socket. */
    ctrl_out = t->get_endpoint(t->self, ctrl, "initiator_socket");
    if (!ctrl_out) { fprintf(stderr, "[FAIL] get_endpoint(ctrl, initiator_socket)\n"); goto cleanup; }
    if (t->bind(t->self, ctrl_out, "mem/socket") != FSS_SEND_OK) {
        fprintf(stderr, "[FAIL] bind(ctrl/initiator_socket -> mem/socket)\n"); goto cleanup;
    }
    ini_ep = t->get_endpoint(t->self, ini, "socket");
    if (!ini_ep) { fprintf(stderr, "[FAIL] get_endpoint(ini, socket)\n"); goto cleanup; }
    if (t->bind(t->self, ini_ep, "ctrl/target_socket") != FSS_SEND_OK) {
        fprintf(stderr, "[FAIL] bind(ini/socket -> ctrl/target_socket)\n"); goto cleanup;
    }

    /* Downstream-first lifecycle: memory, then controller, then initiator. */
    if (send_sim_event(t, "mem/fss/sim",  SIM_EVENTCODE_STARTED) != FSS_SEND_OK) {
        fprintf(stderr, "[FAIL] start mem\n");  goto cleanup;
    }
    if (send_sim_event(t, "ctrl/fss/sim", SIM_EVENTCODE_STARTED) != FSS_SEND_OK) {
        fprintf(stderr, "[FAIL] start ctrl\n"); goto cleanup;
    }
    if (send_sim_event(t, "ini/fss/sim",  SIM_EVENTCODE_STARTED) != FSS_SEND_OK) {
        fprintf(stderr, "[FAIL] start ini\n");  goto cleanup;
    }

    usleep(300 * 1000);   /* let the initiator complete the round-trip + print */

    send_sim_event(t, "ini/fss/sim",  SIM_EVENTCODE_STOPPED);
    send_sim_event(t, "ctrl/fss/sim", SIM_EVENTCODE_STOPPED);
    send_sim_event(t, "mem/fss/sim",  SIM_EVENTCODE_STOPPED);

    printf("[OK] spi-chain: ini -> ctrl -> mem wired; lifecycles driven\n");
    rc = 0;

cleanup:
    if (ini)  t->close(t->self, ini);
    if (ctrl) t->close(t->self, ctrl);
    if (mem)  t->close(t->self, mem);
    if (t)    destroy_fn(t);
    if (transport_dl) dlclose(transport_dl);
    return rc;
}
