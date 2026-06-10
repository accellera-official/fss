/*
 * platform_host.c — the CAN-bus platform principle (central deploy).
 *
 *     initiator ──(hop1: round-trip)──▶ CAN controller ──(hop2: one-way)──▶ CAN device
 *
 * One platform, a matrix of (hop1-transport, hop2-transport, device-language).
 * The three nodes are FAITHFUL hosted artefacts, not driven by this process:
 *   • initiator — a SystemC TLM initiator that, once Started, autonomously emits
 *     N TX register-WRITEs (a live tlm_generic_payload — FSS_TLM_ID) on "socket";
 *   • controller — DERIVES a can::frame from each round-trip TX write on "tx"
 *     (zero-copy fast path when the initiator is in-proc) and broadcasts it
 *     ONE-WAY on "can_tx";
 *   • device — receives the can::frame (FSS_CAN_ID, 16 inline bytes) on "can_rx".
 * Two carrier shapes meet at the controller: a TLM txn in (hop1), a can::frame
 * out (hop2).
 *
 * Central deploy (transport_abi.h universal open()): the principle ALWAYS hosts
 * the initiator itself; it co-hosts the controller when hop1 is inproc (creating
 * the hop2 transport too) and the device when hop2 is also inproc.  A
 * CROSS-PROCESS hop (shm/zenoh) splits the downstream node into a forked child
 * that creates its own server transport and hosts its artefact via open() — the
 * cross-process analogue of inproc's open().  A node's two endpoints may be bound
 * by DIFFERENT transports (the
 * controller is opened on hop1 but its can_tx is bound over hop2 — fine, bind()
 * only installs send/send_ctx).  Per (hop1-cross?, hop2-cross?):
 *     (-,-)  1 proc {I,C,D}        (-,X)  {I,C} | {D}
 *     (X,-)  {I} | {C,D}           (X,Y)  {I} | {C} | {D}
 *
 * Verification.  Delivery is counted AT THE DEVICE (rc == FSS_SEND_OK): when the
 * device is co-hosted with the principle (all-inproc) the principle interposes a
 * counting sink on ctrl/can_tx and waits for N; otherwise each forked child
 * counts its inbound frames and exits 0 once it has seen N.  The principle prints
 * "PLATFORM CAN PASS: acked=N/N" iff the device saw N (locally) AND every child
 * exited 0.  (The controller-child counts at "tx", whose receive returns the
 * downstream rc, so an inproc hop2 device is covered transitively; a cross hop2
 * device is covered by its own child.)
 *
 * CLI:
 *   --frames N              can::frames the initiator emits (default 16, baked)
 *   --hop1 <kind>:<plugin>  round-trip hop transport (kind ∈ inproc|shm|zenoh)
 *   --hop2 <kind>:<plugin>  one-way   hop transport
 *   --initiator <path>      initiator artefact (outbound endpoint "socket")
 *   --controller <path>     controller artefact (inbound "tx", outbound "can_tx")
 *   --device <path>         CAN device artefact (inbound endpoint "can_rx")
 */
#include "fss/transport_abi.h"
#include "fss/core_protocols/sim.h"      /* FSS_SIM_ID */

#include <dlfcn.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <sys/wait.h>

#define DEFAULT_FRAMES 16
#define SIM_STARTED    2u
#define SIM_STOPPED    5u

enum { K_INPROC, K_SHM, K_ZENOH };

typedef fss_transport_t *(*create_fn_t)(const char *);
typedef void             (*destroy_fn_t)(fss_transport_t *);
typedef void             (*set_sink_fn_t)(fss_transport_t *, fss_endpoint_t *);

typedef struct {
    void          *dl;
    create_fn_t    create;
    destroy_fn_t   destroy;
    set_sink_fn_t  set_sink;   /* shm/zenoh only (NULL for inproc) */
} transport_lib;

/* Cross-hop rendezvous names, computed in the parent (inherited across fork so
 * every process agrees), unique per host pid so concurrent ctest runs differ. */
typedef struct {
    char shm_h1[64], shm_h2[64];
    char zkey_h1[64], zkey_h2[64];
    char zep_h1[64],  zep_h2[64];
} names_t;

static void msleep(long ms) { struct timespec ts = { ms/1000, (ms%1000)*1000000L }; nanosleep(&ts, NULL); }

static int kind_of(const char *k)
{
    if (!strcmp(k, "inproc")) return K_INPROC;
    if (!strcmp(k, "shm"))    return K_SHM;
    if (!strcmp(k, "zenoh"))  return K_ZENOH;
    return -1;
}

static const char *opt_value(int argc, char **argv, const char *key)
{
    for (int i = 1; i + 1 < argc; i++)
        if (strcmp(argv[i], key) == 0) return argv[i + 1];
    return NULL;
}

/* Parse "<kind>:<plugin>" → *kind (enum) and *plugin (path). */
static int parse_hop(const char *s, int *kind, const char **plugin)
{
    if (!s) return 0;
    const char *colon = strchr(s, ':');
    if (!colon) return 0;
    static char kbuf[16];
    size_t klen = (size_t)(colon - s);
    if (klen == 0 || klen >= sizeof(kbuf)) return 0;
    memcpy(kbuf, s, klen); kbuf[klen] = '\0';
    *kind = kind_of(kbuf);
    *plugin = colon + 1;
    return *kind >= 0;
}

static int load_transport(const char *plugin, transport_lib *lib)
{
    memset(lib, 0, sizeof(*lib));
    lib->dl = dlopen(plugin, RTLD_NOW | RTLD_LOCAL);
    if (!lib->dl) { fprintf(stderr, "[FAIL] dlopen %s: %s\n", plugin, dlerror()); return 1; }
    lib->create  = (create_fn_t) dlsym(lib->dl, "fss_transport_create");
    lib->destroy = (destroy_fn_t)dlsym(lib->dl, "fss_transport_destroy");
    if (!lib->create || !lib->destroy) { fprintf(stderr, "[FAIL] dlsym factory: %s\n", dlerror()); return 1; }
    void *s = dlsym(lib->dl, "fss_shm_set_sink");
    if (!s) s = dlsym(lib->dl, "fss_zenoh_set_sink");
    lib->set_sink = (set_sink_fn_t)s;   /* NULL for inproc */
    return 0;
}

/* Transport config strings.  roundtrip=1 → shm reply-ring / zenoh query-reply;
 * 0 → shm one-way / zenoh pub-sub.  The cross-hop server (downstream node's
 * host) creates/listens; the client (upstream node's host) attaches/connects. */
static void server_config(int kind, int roundtrip, const char *shm, const char *zkey,
                          const char *zep, char *out, size_t n)
{
    if (kind == K_SHM)
        snprintf(out, n, "%s:%s", roundtrip ? "create-rr" : "create", shm);
    else
        snprintf(out, n, "key=%s;%slisten=%s", zkey, roundtrip ? "" : "pubsub;", zep);
}
static void client_config(int kind, int roundtrip, const char *shm, const char *zkey,
                          const char *zep, char *out, size_t n)
{
    if (kind == K_SHM)
        snprintf(out, n, "%s:%s", roundtrip ? "attach-rr" : "attach", shm);
    else
        snprintf(out, n, "key=%s;%sconnect=%s", zkey, roundtrip ? "" : "pubsub;", zep);
}
/* The peer locator a client binds to: shm uses "<channel>/<endpoint>" (the
 * channel is point-to-point, endpoint informational); zenoh uses the peer key. */
static void bind_locator(int kind, const char *shm, const char *zkey, const char *ep,
                         char *out, size_t n)
{
    if (kind == K_SHM) snprintf(out, n, "%s/%s", shm, ep);
    else               snprintf(out, n, "%s", zkey);
}

/* Create a transport, retrying transient failures (NULL): shm attach races the
 * creator; a zenoh session can briefly fail to bind a just-freed port under heavy
 * parallel load.  inproc never fails, so it is created once. */
static fss_transport_t *create_retry(transport_lib *lib, int kind, const char *cfg)
{
    if (kind == K_INPROC) return lib->create(cfg);
    /* shm attach races the creator; a zenoh session may transiently fail to bind
     * a just-freed port (TIME_WAIT) under heavy parallel load — retry both. */
    int tries = (kind == K_SHM) ? 400 : 40;
    fss_transport_t *t = NULL;
    for (int i = 0; i < tries && !t; i++) { t = lib->create(cfg); if (!t) msleep(5); }
    return t;
}

/* ── counting sink: wraps an artefact's inbound endpoint so a host process can
 * observe SUCCESSFUL model deliveries (rc == FSS_SEND_OK), not mere arrivals —
 * a frame the model rejected (e.g. an SC device handed a meta-less carrier the
 * binding can't map) must NOT count, or the oracle would false-pass. ── */
typedef struct { fss_endpoint_t *inner; volatile int *count; } counting_ctx;
static int counting_receive(void *self, fss_carrier_t *c)
{
    counting_ctx *cs = (counting_ctx *)self;
    int rc = (cs->inner && cs->inner->receive)
                 ? cs->inner->receive(cs->inner->self, c) : FSS_SEND_NO_RECEIVER;
    if (rc == FSS_SEND_OK) (*cs->count)++;
    return rc;
}

static int wait_for_count(volatile int *count, int target, int timeout_ms)
{
    for (int waited = 0; waited < timeout_ms; waited += 5) {
        if (*count >= target) return 1;
        msleep(5);
    }
    return *count >= target;
}

/* Deliver a sim::event{code} directly to a local fss/sim endpoint (used to spin
 * a kernel-bearing device, e.g. SystemC, up/down inside its host process). */
static void local_sim(fss_endpoint_t *sim, uint32_t code)
{
    if (!sim || !sim->receive) return;
    uint8_t b[4]; memcpy(b, &code, 4);
    fss_carrier_t c; memset(&c, 0, sizeof(c));
    c.id = FSS_SIM_ID; c.data_ptr = b; c.data_size = sizeof(b);
    sim->receive(sim->self, &c);
}

/* ── child: host the CAN device on its hop2 server, count N inbound frames ── */
static int run_device_child(int hop2_kind, const char *hop2_plugin, const char *device,
                            const names_t *nm, int frames)
{
    transport_lib lib;
    if (load_transport(hop2_plugin, &lib)) _exit(1);
    char cfg[256];
    server_config(hop2_kind, 0, nm->shm_h2, nm->zkey_h2, nm->zep_h2, cfg, sizeof(cfg));
    fss_transport_t *t = create_retry(&lib, hop2_kind, cfg);
    if (!t) { fprintf(stderr, "[FAIL] device child: create(%s)\n", cfg); _exit(1); }

    char opend[600]; snprintf(opend, sizeof(opend), "dev=%s", device);
    fss_node_t *dev = t->open(t->self, opend);
    if (!dev) { fprintf(stderr, "[FAIL] device child: open\n"); _exit(1); }
    fss_endpoint_t *can_rx = t->get_endpoint(t->self, dev, "can_rx");
    if (!can_rx) { fprintf(stderr, "[FAIL] device child: can_rx\n"); _exit(1); }

    /* A kernel-bearing device (SC) advertises fss/sim — start it (after the
     * get_endpoint above bound its bw stub in the bind window). */
    fss_endpoint_t *sim = t->get_endpoint(t->self, dev, "fss/sim");
    local_sim(sim, SIM_STARTED);

    volatile int count = 0;
    counting_ctx cs = { can_rx, &count };
    fss_endpoint_t sink; memset(&sink, 0, sizeof(sink));
    sink.self = &cs; sink.receive = counting_receive;
    if (!lib.set_sink) { fprintf(stderr, "[FAIL] device child: no set_sink\n"); _exit(1); }
    lib.set_sink(t, &sink);

    int ok = wait_for_count(&count, frames, 10000);
    local_sim(sim, SIM_STOPPED);
    t->close(t->self, dev);
    lib.destroy(t);
    if (!ok) fprintf(stderr, "[FAIL] device child: count=%d/%d\n", count, frames);
    _exit(ok ? 0 : 1);
}

/* ── child: host the controller on its hop1 server; forward downstream over
 * hop2 (cross via a client transport, or inproc to a co-hosted device). ── */
static int run_controller_child(int hop1_kind, const char *hop1_plugin,
                                 int hop2_kind, const char *hop2_plugin,
                                 const char *controller, const char *device,
                                 const names_t *nm, int frames)
{
    transport_lib l1;
    if (load_transport(hop1_plugin, &l1)) _exit(1);
    char cfg1[256];
    server_config(hop1_kind, 1, nm->shm_h1, nm->zkey_h1, nm->zep_h1, cfg1, sizeof(cfg1));
    fss_transport_t *t1 = create_retry(&l1, hop1_kind, cfg1);
    if (!t1) { fprintf(stderr, "[FAIL] ctrl child: create(%s)\n", cfg1); _exit(1); }

    char openc[600]; snprintf(openc, sizeof(openc), "ctrl=%s", controller);
    fss_node_t *ctrl = t1->open(t1->self, openc);
    if (!ctrl) { fprintf(stderr, "[FAIL] ctrl child: open ctrl\n"); _exit(1); }
    fss_endpoint_t *tx     = t1->get_endpoint(t1->self, ctrl, "tx");
    fss_endpoint_t *can_tx = t1->get_endpoint(t1->self, ctrl, "can_tx");
    if (!tx || !can_tx) { fprintf(stderr, "[FAIL] ctrl child: endpoints\n"); _exit(1); }

    transport_lib l2; fss_transport_t *t2 = NULL;   /* downstream (hop2) */
    if (hop2_kind == K_INPROC) {
        /* Co-host the device in this process over an inproc transport. */
        if (load_transport(hop2_plugin, &l2)) _exit(1);
        t2 = l2.create(NULL);
        if (!t2) { fprintf(stderr, "[FAIL] ctrl child: inproc create\n"); _exit(1); }
        char opend[600]; snprintf(opend, sizeof(opend), "dev=%s", device);
        fss_node_t *dev = t2->open(t2->self, opend);
        if (!dev) { fprintf(stderr, "[FAIL] ctrl child: open dev\n"); _exit(1); }
        if (!t2->get_endpoint(t2->self, dev, "can_rx")) { fprintf(stderr, "[FAIL] ctrl child: dev can_rx\n"); _exit(1); }
        local_sim(t2->get_endpoint(t2->self, dev, "fss/sim"), SIM_STARTED);
        if (t2->bind(t2->self, can_tx, "dev/can_rx") != FSS_SEND_OK) {
            fprintf(stderr, "[FAIL] ctrl child: bind can_tx -> dev/can_rx\n"); _exit(1);
        }
    } else {
        /* Cross-process downstream: attach/connect to the device's hop2 server. */
        if (load_transport(hop2_plugin, &l2)) _exit(1);
        char cfg2[256];
        client_config(hop2_kind, 0, nm->shm_h2, nm->zkey_h2, nm->zep_h2, cfg2, sizeof(cfg2));
        t2 = create_retry(&l2, hop2_kind, cfg2);
        if (!t2) { fprintf(stderr, "[FAIL] ctrl child: hop2 client create\n"); _exit(1); }
        char bl[128]; bind_locator(hop2_kind, nm->shm_h2, nm->zkey_h2, "can_rx", bl, sizeof(bl));
        if (hop2_kind == K_ZENOH) msleep(1000);  /* let the device subscriber match before any publish */
        if (t2->bind(t2->self, can_tx, bl) != FSS_SEND_OK) {
            fprintf(stderr, "[FAIL] ctrl child: bind can_tx -> %s\n", bl); _exit(1);
        }
    }

    /* The controller is kernel-bearing now — start it (the downstream device was
     * started above / by its own child) so its kernel processes the round-trip. */
    fss_endpoint_t *ctrl_sim = t1->get_endpoint(t1->self, ctrl, "fss/sim");
    local_sim(ctrl_sim, SIM_STARTED);

    volatile int count = 0;
    counting_ctx cs = { tx, &count };
    fss_endpoint_t sink; memset(&sink, 0, sizeof(sink));
    sink.self = &cs; sink.receive = counting_receive;
    if (!l1.set_sink) { fprintf(stderr, "[FAIL] ctrl child: no set_sink\n"); _exit(1); }
    l1.set_sink(t1, &sink);

    int ok = wait_for_count(&count, frames, 10000);
    local_sim(ctrl_sim, SIM_STOPPED);
    t1->close(t1->self, ctrl);
    l1.destroy(t1);
    if (t2) l2.destroy(t2);
    if (!ok) fprintf(stderr, "[FAIL] ctrl child: forwarded=%d/%d\n", count, frames);
    _exit(ok ? 0 : 1);
}

static int all_children_ok(pid_t *pids, int n)
{
    int ok = 1;
    for (int i = 0; i < n; i++) {
        int ws = 0;
        if (waitpid(pids[i], &ws, 0) < 0 || !WIFEXITED(ws) || WEXITSTATUS(ws) != 0) ok = 0;
    }
    return ok;
}

int main(int argc, char *argv[])
{
    const char *initiator  = opt_value(argc, argv, "--initiator");
    const char *controller = opt_value(argc, argv, "--controller");
    const char *device     = opt_value(argc, argv, "--device");
    const char *framess    = opt_value(argc, argv, "--frames");
    int hop1_kind, hop2_kind;
    const char *hop1_plugin, *hop2_plugin;
    int frames = framess ? atoi(framess) : DEFAULT_FRAMES;

    if (!initiator || !controller || !device ||
        !parse_hop(opt_value(argc, argv, "--hop1"), &hop1_kind, &hop1_plugin) ||
        !parse_hop(opt_value(argc, argv, "--hop2"), &hop2_kind, &hop2_plugin)) {
        fprintf(stderr, "usage: %s --hop1 <kind>:<plugin> --hop2 <kind>:<plugin> "
                        "--initiator <path> --controller <path> --device <path> "
                        "[--frames N]\n", argv[0]);
        return 2;
    }

    int cross1 = (hop1_kind != K_INPROC);
    int cross2 = (hop2_kind != K_INPROC);

    /* Unique rendezvous names (inherited by forked children; only cross hops
     * use them). */
    names_t nm;
    long pid = (long)getpid();
    snprintf(nm.shm_h1,  sizeof(nm.shm_h1),  "p%ld_h1", pid);
    snprintf(nm.shm_h2,  sizeof(nm.shm_h2),  "p%ld_h2", pid);
    snprintf(nm.zkey_h1, sizeof(nm.zkey_h1), "fss/p%ld/h1", pid);
    snprintf(nm.zkey_h2, sizeof(nm.zkey_h2), "fss/p%ld/h2", pid);
    /* Wide port window: the full matrix forks ~1k pids in a run, so a narrow
     * modulus can alias two tests onto one port (a listener still in TIME_WAIT
     * then fails).  %9000 spans 20000..38000, well past one run's pid range. */
    int port = 20000 + (int)(pid % 9000) * 2;
    snprintf(nm.zep_h1, sizeof(nm.zep_h1), "tcp/127.0.0.1:%d", port);
    snprintf(nm.zep_h2, sizeof(nm.zep_h2), "tcp/127.0.0.1:%d", port + 1);

    pid_t kids[2]; int nkids = 0;

    /* Fork the downstream nodes that sit across a cross hop, downstream-first so
     * servers exist before their clients attach: device child (hop2 server)
     * before controller child (its hop2 client).  Each child hosts + starts its
     * own artefact and counts inbound frames to N. */
    if (cross2) {
        pid_t dev_pid = fork();
        if (dev_pid < 0) { perror("fork dev"); return 1; }
        if (dev_pid == 0) run_device_child(hop2_kind, hop2_plugin, device, &nm, frames);
        kids[nkids++] = dev_pid;
    }
    if (cross1) {
        /* Controller in its own process; co-hosts the device when hop2 is inproc. */
        pid_t ctrl_pid = fork();
        if (ctrl_pid < 0) { perror("fork ctrl"); return 1; }
        if (ctrl_pid == 0)
            run_controller_child(hop1_kind, hop1_plugin, hop2_kind, hop2_plugin,
                                 controller, device, &nm, frames);
        kids[nkids++] = ctrl_pid;
    }

    /* ── principle: hosts the initiator (always); co-hosts the controller when
     * hop1 is inproc, and the device when hop2 is also inproc. ── */
    int rc = 1;
    transport_lib up;   fss_transport_t *tu = NULL;   /* hop1 (hosts initiator) */
    transport_lib down; fss_transport_t *td = NULL; int have_down = 0; /* hop2 */
    fss_node_t *init_node = NULL, *ctrl_node = NULL, *dev_node = NULL;
    fss_endpoint_t *init_sim = NULL, *ctrl_sim = NULL, *dev_sim = NULL;
    volatile int dev_count = 0;          /* set only when the device is co-hosted */
    counting_ctx dev_cs = { NULL, NULL };

    /* hop1 transport: inproc hosts I (+C); a cross hop attaches to C's hop1
     * server (round-trip = shm reply-ring / zenoh query-reply). */
    if (load_transport(hop1_plugin, &up)) goto pdone;
    if (!cross1) {
        tu = up.create(NULL);
    } else {
        char cfg1[256];
        client_config(hop1_kind, 1, nm.shm_h1, nm.zkey_h1, nm.zep_h1, cfg1, sizeof(cfg1));
        tu = create_retry(&up, hop1_kind, cfg1);
    }
    if (!tu) { fprintf(stderr, "[FAIL] principle: hop1 transport create\n"); goto pdone; }

    /* Open the initiator (local to this process whatever hop1 is). */
    {
        char openi[600]; snprintf(openi, sizeof(openi), "init=%s", initiator);
        init_node = tu->open(tu->self, openi);
    }
    if (!init_node) { fprintf(stderr, "[FAIL] principle: open initiator\n"); goto pdone; }
    {
        fss_endpoint_t *init_socket = tu->get_endpoint(tu->self, init_node, "socket");
        init_sim = tu->get_endpoint(tu->self, init_node, "fss/sim");
        if (!init_socket) { fprintf(stderr, "[FAIL] principle: initiator socket\n"); goto pdone; }

        if (!cross1) {
            /* hop1 inproc: the controller is co-hosted.  Open it, wire its
             * can_tx downstream over hop2, then bind init/socket -> ctrl/tx. */
            char openc[600]; snprintf(openc, sizeof(openc), "ctrl=%s", controller);
            ctrl_node = tu->open(tu->self, openc);
            if (!ctrl_node) { fprintf(stderr, "[FAIL] principle: open controller\n"); goto pdone; }
            fss_endpoint_t *can_tx = tu->get_endpoint(tu->self, ctrl_node, "can_tx");
            if (!can_tx) { fprintf(stderr, "[FAIL] principle: controller can_tx\n"); goto pdone; }
            /* The controller is kernel-bearing now — it needs a Started to run. */
            ctrl_sim = tu->get_endpoint(tu->self, ctrl_node, "fss/sim");

            if (!cross2) {
                /* device co-hosted on a second inproc transport; interpose a
                 * counting sink on can_tx so we observe device deliveries. */
                if (load_transport(hop2_plugin, &down)) goto pdone;
                have_down = 1;
                td = down.create(NULL);
                if (!td) { fprintf(stderr, "[FAIL] principle: hop2 inproc create\n"); goto pdone; }
                char opend[600]; snprintf(opend, sizeof(opend), "dev=%s", device);
                dev_node = td->open(td->self, opend);
                if (!dev_node) { fprintf(stderr, "[FAIL] principle: open device\n"); goto pdone; }
                fss_endpoint_t *dev_can_rx = td->get_endpoint(td->self, dev_node, "can_rx");
                if (!dev_can_rx) { fprintf(stderr, "[FAIL] principle: device can_rx\n"); goto pdone; }
                dev_sim = td->get_endpoint(td->self, dev_node, "fss/sim");
                dev_cs.inner = dev_can_rx; dev_cs.count = &dev_count;
                can_tx->send = counting_receive; can_tx->send_ctx = &dev_cs;
                local_sim(dev_sim, SIM_STARTED);
            } else {
                /* device across hop2 (dev-child): bind can_tx over a hop2 client. */
                if (load_transport(hop2_plugin, &down)) goto pdone;
                have_down = 1;
                char cfg2[256];
                client_config(hop2_kind, 0, nm.shm_h2, nm.zkey_h2, nm.zep_h2, cfg2, sizeof(cfg2));
                td = create_retry(&down, hop2_kind, cfg2);
                if (!td) { fprintf(stderr, "[FAIL] principle: hop2 client create\n"); goto pdone; }
                char bl[128]; bind_locator(hop2_kind, nm.shm_h2, nm.zkey_h2, "can_rx", bl, sizeof(bl));
                if (hop2_kind == K_ZENOH) msleep(1000);
                if (td->bind(td->self, can_tx, bl) != FSS_SEND_OK) {
                    fprintf(stderr, "[FAIL] principle: bind can_tx -> %s\n", bl); goto pdone;
                }
            }

            if (tu->bind(tu->self, init_socket, "ctrl/tx") != FSS_SEND_OK) {
                fprintf(stderr, "[FAIL] principle: bind init/socket -> ctrl/tx\n"); goto pdone;
            }
        } else {
            /* hop1 cross: the controller lives in the ctrl-child (the hop1
             * server).  Bind init/socket to the remote tx (round-trip). */
            char bl[128]; bind_locator(hop1_kind, nm.shm_h1, nm.zkey_h1, "tx", bl, sizeof(bl));
            if (hop1_kind == K_ZENOH) msleep(1000);
            if (tu->bind(tu->self, init_socket, bl) != FSS_SEND_OK) {
                fprintf(stderr, "[FAIL] principle: bind init/socket -> %s\n", bl); goto pdone;
            }
        }
    }

    /* Final settle so any zenoh pub/sub or queryable match completes before the
     * initiator starts (an unmatched publish is silently dropped).  The
     * two-zenoh-hop case sets up two sessions across three processes. */
    /* Margins sized for the FULL matrix at high -j: a one-way zenoh hop2 drops a
     * publish issued before the device's subscriber has matched, and the
     * autonomous initiator has no per-frame resend, so the subscriber must be
     * live before Started.  Under heavy mixed load discovery is slower. */
    if (hop1_kind == K_ZENOH && hop2_kind == K_ZENOH)      msleep(2000);
    else if (hop1_kind == K_ZENOH || hop2_kind == K_ZENOH) msleep(1100);

    /* Start downstream-first: the co-hosted controller (kernel-bearing now), then
     * the initiator — whose kernel thread then autonomously emits N TX writes.
     * (Other downstream nodes were started already: children start their own; a
     * co-hosted device above.  ctrl_sim is null unless we co-host the controller,
     * i.e. hop1 inproc.) */
    local_sim(ctrl_sim, SIM_STARTED);
    local_sim(init_sim, SIM_STARTED);

    {
        int delivered;
        if (!cross1 && !cross2) {
            /* principle hosts the device: count successful deliveries here. */
            wait_for_count(&dev_count, frames, 10000);
            delivered = dev_count;
        } else {
            /* cross hop(s): the forked children count + exit 0 on N. */
            delivered = all_children_ok(kids, nkids) ? frames : -1;
        }
        if (delivered >= frames) {
            printf("PLATFORM CAN PASS: acked=%d/%d\n", frames, frames);
            rc = 0;
        } else {
            fprintf(stderr, "[FAIL] delivered=%d/%d\n", delivered, frames);
        }
    }

    local_sim(init_sim, SIM_STOPPED);
    if (ctrl_sim) local_sim(ctrl_sim, SIM_STOPPED);
    if (dev_sim) local_sim(dev_sim, SIM_STOPPED);

pdone:
    if (rc != 0) all_children_ok(kids, nkids);   /* reap on the failure path too */
    if (init_node && tu) tu->close(tu->self, init_node);
    if (ctrl_node && tu) tu->close(tu->self, ctrl_node);
    if (dev_node  && td) td->close(td->self, dev_node);
    if (tu) up.destroy(tu);
    if (have_down && td) down.destroy(td);
    return rc;
}
