/*
 * platform_host.c — the CAN-bus platform driver.
 *
 *     initiator ──(hop1: round-trip)──▶ CAN controller ──(hop2: one-way)──▶ CAN device
 *
 * One platform, two carrier-flow shapes, a matrix of (hop1-transport,
 * hop2-transport, device-language).  The initiator (this process) sends N
 * can::frames as ROUND-TRIPS to the controller's "tx"; the controller relays
 * each ONE-WAY out "can_tx" to the device's "can_rx".  All three nodes carry the
 * one carrier type — can::frame (FSS_CAN_ID + FSS_CAN_META, 16 inline bytes) —
 * so every hop and every device language speaks the same thing.
 *
 * Process model (transport_abi.h universal open()): nodes joined by an INPROC
 * hop share a process; a CROSS-PROCESS hop (shm/zenoh) splits them, and the
 * host forks one child per cross hop (Phase 3b).  THIS phase implements the
 * all-inproc topology (one process); cross hops are rejected with a clear
 * message so the matrix generator only emits inproc×inproc rows for now.
 *
 * CLI:
 *   --frames N            number of can::frames to drive (default 16)
 *   --hop1 <kind>:<plugin>  round-trip hop transport (kind ∈ inproc|shm|zenoh)
 *   --hop2 <kind>:<plugin>  one-way   hop transport
 *   --controller <path>   fss_can_controller artefact (.so/.dylib)
 *   --device <path>       CAN device artefact (.so/.dylib), inbound endpoint "can_rx"
 *
 * Oracle: prints "PLATFORM CAN PASS: acked=N/N" iff every round-trip returned
 * FSS_SEND_OK — for the synchronous all-inproc chain this is end-to-end (the
 * device's per-frame receive status propagates back through controller).
 */
#include "fss/transport_abi.h"
#include "fss/known_carriers/can_id.h"   /* FSS_CAN_ID, FSS_CAN_META */
#include "fss/core_protocols/sim.h"      /* FSS_SIM_ID */

#include <dlfcn.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define DEFAULT_FRAMES 16
#define CAN_ID         0x100u
#define SIM_STARTED    2u
#define SIM_STOPPED    5u

typedef fss_transport_t *(*create_fn_t)(const char *);
typedef void             (*destroy_fn_t)(fss_transport_t *);

/* One hop's transport selection: kind + plugin path. */
typedef struct {
    char kind[16];     /* "inproc" | "shm" | "zenoh" */
    char plugin[512];  /* transport module path      */
} hop_spec;

static const char *opt_value(int argc, char **argv, const char *key)
{
    for (int i = 1; i + 1 < argc; i++)
        if (strcmp(argv[i], key) == 0) return argv[i + 1];
    return NULL;
}

/* Parse "<kind>:<plugin>" into *h. */
static int parse_hop(const char *s, hop_spec *h)
{
    if (!s) return 0;
    const char *colon = strchr(s, ':');
    if (!colon) return 0;
    size_t klen = (size_t)(colon - s);
    if (klen == 0 || klen >= sizeof(h->kind)) return 0;
    memcpy(h->kind, s, klen);
    h->kind[klen] = '\0';
    snprintf(h->plugin, sizeof(h->plugin), "%s", colon + 1);
    return 1;
}

/* Build a can::frame at index i (id=0x100, dlc=1, data[0]=i) into buf[16]. */
static void make_frame(uint8_t buf[16], int i)
{
    memset(buf, 0, 16);
    uint32_t id  = CAN_ID;
    uint16_t dlc = 1;
    memcpy(buf + 0, &id, 4);    /* @0 u32 id (txn::Locator) */
    buf[4] = 0;                  /* @4 can::Ide=Standard     */
    buf[5] = 0;                  /* @5 txn::Operation=Write  */
    memcpy(buf + 6, &dlc, 2);   /* @6 u16 dlc (txn::Length) */
    buf[8] = (uint8_t)i;         /* @8 txn::Data[0]          */
}

static int send_sim(fss_transport_t *t, const char *port, uint32_t code)
{
    uint8_t buf[4];
    memcpy(buf, &code, sizeof(code));
    fss_carrier_t c;
    memset(&c, 0, sizeof(c));
    c.id = FSS_SIM_ID; c.data_ptr = buf; c.data_size = sizeof(buf);
    return t->send_to(t->self, port, &c);
}

/* All-inproc topology: one process, one inproc transport hosts controller +
 * device; the initiator binds locally and drives round-trips. */
static int run_all_inproc(const hop_spec *hop1, const char *controller, const char *device,
                          int frames)
{
    void *dl = dlopen(hop1->plugin, RTLD_NOW | RTLD_LOCAL);
    if (!dl) { fprintf(stderr, "[FAIL] dlopen %s: %s\n", hop1->plugin, dlerror()); return 1; }
    create_fn_t  create  = (create_fn_t) dlsym(dl, "fss_transport_create");
    destroy_fn_t destroy = (destroy_fn_t)dlsym(dl, "fss_transport_destroy");
    if (!create || !destroy) { fprintf(stderr, "[FAIL] dlsym: %s\n", dlerror()); return 1; }

    fss_transport_t *t = create(NULL);
    if (!t) { fprintf(stderr, "[FAIL] inproc create\n"); dlclose(dl); return 1; }

    int rc = 1;
    fss_node_t *ctrl = NULL, *dev = NULL;
    char openc[600], opend[600];
    snprintf(openc, sizeof(openc), "ctrl=%s", controller);
    snprintf(opend, sizeof(opend), "dev=%s",  device);

    ctrl = t->open(t->self, openc);
    if (!ctrl) { fprintf(stderr, "[FAIL] open controller\n"); goto out; }
    dev = t->open(t->self, opend);
    if (!dev)  { fprintf(stderr, "[FAIL] open device\n"); goto out; }

    /* Wire hop2 (one-way): controller.can_tx -> device.can_rx.  Resolving
     * dev/can_rx here also binds an SC device's bw stub in the bind window
     * (before Started); harmless for plain-C devices. */
    fss_endpoint_t *ctrl_out = t->get_endpoint(t->self, ctrl, "can_tx");
    if (!ctrl_out) { fprintf(stderr, "[FAIL] get_endpoint(ctrl, can_tx)\n"); goto out; }
    if (t->bind(t->self, ctrl_out, "dev/can_rx") != FSS_SEND_OK) {
        fprintf(stderr, "[FAIL] bind ctrl/can_tx -> dev/can_rx\n"); goto out;
    }

    /* Start the device kernel if it has one (SC).  rust/fmi devices have no
     * fss/sim port → send_to returns UNBOUND, which is benign here. */
    send_sim(t, "dev/fss/sim", SIM_STARTED);

    /* hop1 (round-trip): bind the initiator to controller/tx and drive frames. */
    fss_endpoint_t ini;
    memset(&ini, 0, sizeof(ini));
    if (t->bind(t->self, &ini, "ctrl/tx") != FSS_SEND_OK || !ini.send) {
        fprintf(stderr, "[FAIL] bind ini -> ctrl/tx\n"); goto out;
    }

    int acked = 0;
    for (int i = 0; i < frames; i++) {
        uint8_t buf[16];
        make_frame(buf, i);
        fss_carrier_t c;
        memset(&c, 0, sizeof(c));
        c.id = FSS_CAN_ID; c.data_ptr = buf; c.data_size = sizeof(buf);
        c.meta_ptr = (void *)FSS_CAN_META; c.meta_size = sizeof(FSS_CAN_META);
        if (ini.send(ini.send_ctx, &c) == FSS_SEND_OK) acked++;
        else fprintf(stderr, "[WARN] frame %d not acked\n", i);
    }

    send_sim(t, "dev/fss/sim", SIM_STOPPED);

    if (acked == frames) {
        printf("PLATFORM CAN PASS: acked=%d/%d\n", acked, frames);
        rc = 0;
    } else {
        fprintf(stderr, "[FAIL] acked=%d/%d\n", acked, frames);
    }

out:
    if (dev)  t->close(t->self, dev);
    if (ctrl) t->close(t->self, ctrl);
    destroy(t);
    dlclose(dl);
    return rc;
}

int main(int argc, char *argv[])
{
    const char *controller = opt_value(argc, argv, "--controller");
    const char *device     = opt_value(argc, argv, "--device");
    const char *hop1s      = opt_value(argc, argv, "--hop1");
    const char *hop2s      = opt_value(argc, argv, "--hop2");
    const char *framess    = opt_value(argc, argv, "--frames");
    int frames = framess ? atoi(framess) : DEFAULT_FRAMES;

    hop_spec hop1, hop2;
    if (!controller || !device || !parse_hop(hop1s, &hop1) || !parse_hop(hop2s, &hop2)) {
        fprintf(stderr,
            "usage: %s --hop1 <kind>:<plugin> --hop2 <kind>:<plugin> "
            "--controller <path> --device <path> [--frames N]\n", argv[0]);
        return 2;
    }

    if (strcmp(hop1.kind, "inproc") == 0 && strcmp(hop2.kind, "inproc") == 0)
        return run_all_inproc(&hop1, controller, device, frames);

    fprintf(stderr,
        "[SKIP] cross-process hops (hop1=%s hop2=%s) not yet implemented "
        "(Phase 3b)\n", hop1.kind, hop2.kind);
    return 3;
}
