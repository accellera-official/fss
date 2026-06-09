/*
 * platform_host.c — the CAN-bus platform driver.
 *
 *     initiator ──(hop1: round-trip)──▶ CAN controller ──(hop2: one-way)──▶ CAN device
 *
 * One platform, two carrier-flow shapes, a matrix of (hop1-transport,
 * hop2-transport, device-language).  The initiator (this process) sends N
 * can::frames as ROUND-TRIPS to the controller's "tx"; the controller relays
 * each ONE-WAY out "can_tx" to the device's "can_rx".  All three nodes carry the
 * one carrier type — can::frame (FSS_CAN_ID + FSS_CAN_META, 16 inline bytes).
 *
 * Process model (transport_abi.h universal open()): nodes joined by an INPROC
 * hop share a process; a CROSS-PROCESS hop (shm/zenoh) splits them.  The host
 * forks one child per cross hop (0/1/2 children), and each child hosts its
 * artefact(s) via the transport's open() — the cross-process analogue of
 * inproc's open().  Per (hop1-cross?, hop2-cross?):
 *     (-,-)  1 proc {I,C,D}        (-,X)  {I,C} | {D}
 *     (X,-)  {I} | {C,D}           (X,Y)  {I} | {C} | {D}
 *
 * Verification.  The parent counts I→C round-trip acks; each child counts its
 * inbound frames (a counting sink wrapping the hosted artefact's inbound
 * endpoint) and exits 0 once it has seen N.  The parent prints
 * "PLATFORM CAN PASS: acked=N/N" iff every round-trip returned OK AND every
 * child exited 0 — so one-way C→D delivery is checked by the device child even
 * though the round-trip ack only covers I→C.
 *
 * CLI:
 *   --frames N              can::frames to drive (default 16)
 *   --hop1 <kind>:<plugin>  round-trip hop transport (kind ∈ inproc|shm|zenoh)
 *   --hop2 <kind>:<plugin>  one-way   hop transport
 *   --controller <path>     fss_can_controller artefact
 *   --device <path>         CAN device artefact (inbound endpoint "can_rx")
 */
#include "fss/transport_abi.h"
#include "fss/known_carriers/can_id.h"   /* FSS_CAN_ID, FSS_CAN_META */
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
#define CAN_ID         0x100u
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

/* Client-side create: shm attach races the creator, so retry; zenoh connects
 * and discovers asynchronously, so create once and let a settle delay cover it. */
static fss_transport_t *create_client(transport_lib *lib, int kind, const char *cfg)
{
    if (kind != K_SHM) return lib->create(cfg);
    fss_transport_t *t = NULL;
    for (int i = 0; i < 400 && !t; i++) { t = lib->create(cfg); if (!t) msleep(5); }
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

static void make_frame(uint8_t buf[16], int i)
{
    memset(buf, 0, 16);
    uint32_t id = CAN_ID; uint16_t dlc = 1;
    memcpy(buf + 0, &id, 4);   /* txn::Locator (CAN id) */
    buf[4] = 0;                 /* can::Ide=Standard     */
    buf[5] = 0;                 /* txn::Operation=Write  */
    memcpy(buf + 6, &dlc, 2);  /* txn::Length (dlc)     */
    buf[8] = (uint8_t)i;        /* txn::Data[0]          */
}

static void fill_can_carrier(fss_carrier_t *c, uint8_t buf[16])
{
    memset(c, 0, sizeof(*c));
    c->id = FSS_CAN_ID; c->data_ptr = buf; c->data_size = 16;
    c->meta_ptr = (void *)FSS_CAN_META; c->meta_size = sizeof(FSS_CAN_META);
}

/* ── child: host the CAN device on its hop2 server, count N inbound frames ── */
static int run_device_child(int hop2_kind, const char *hop2_plugin, const char *device,
                            const names_t *nm, int frames)
{
    transport_lib lib;
    if (load_transport(hop2_plugin, &lib)) _exit(1);
    char cfg[256];
    server_config(hop2_kind, 0, nm->shm_h2, nm->zkey_h2, nm->zep_h2, cfg, sizeof(cfg));
    fss_transport_t *t = lib.create(cfg);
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
    fss_transport_t *t1 = l1.create(cfg1);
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
        t2 = create_client(&l2, hop2_kind, cfg2);
        if (!t2) { fprintf(stderr, "[FAIL] ctrl child: hop2 client create\n"); _exit(1); }
        char bl[128]; bind_locator(hop2_kind, nm->shm_h2, nm->zkey_h2, "can_rx", bl, sizeof(bl));
        if (hop2_kind == K_ZENOH) msleep(1000);  /* let the device subscriber match before any publish */
        if (t2->bind(t2->self, can_tx, bl) != FSS_SEND_OK) {
            fprintf(stderr, "[FAIL] ctrl child: bind can_tx -> %s\n", bl); _exit(1);
        }
    }

    volatile int count = 0;
    counting_ctx cs = { tx, &count };
    fss_endpoint_t sink; memset(&sink, 0, sizeof(sink));
    sink.self = &cs; sink.receive = counting_receive;
    if (!l1.set_sink) { fprintf(stderr, "[FAIL] ctrl child: no set_sink\n"); _exit(1); }
    l1.set_sink(t1, &sink);

    int ok = wait_for_count(&count, frames, 10000);
    t1->close(t1->self, ctrl);
    l1.destroy(t1);
    if (t2) l2.destroy(t2);
    if (!ok) fprintf(stderr, "[FAIL] ctrl child: forwarded=%d/%d\n", count, frames);
    _exit(ok ? 0 : 1);
}

/* ── parent: drive N round-trip frames over hop1 to the controller ── */
/* `send_ep` is the bound initiator endpoint; returns acked count. */
static int drive_frames(fss_endpoint_t *send_ep, int frames)
{
    int acked = 0;
    for (int i = 0; i < frames; i++) {
        uint8_t buf[16]; make_frame(buf, i);
        fss_carrier_t c; fill_can_carrier(&c, buf);
        /* Retry an unacked round-trip a few times: on a freshly-connected zenoh
         * query-reply hop the queryable may not be matched for the very first
         * send.  Re-sending is safe — the device counts to >=N either way. */
        int ok = 0;
        for (int attempt = 0; attempt < 5 && !ok; attempt++) {
            fill_can_carrier(&c, buf);
            if (send_ep->send(send_ep->send_ctx, &c) == FSS_SEND_OK) ok = 1;
            else msleep(50);
        }
        if (ok) acked++;
        else fprintf(stderr, "[WARN] frame %d not acked after retries\n", i);
    }
    return acked;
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

/* All-inproc: one process, one inproc transport hosts controller + device. */
static int run_all_inproc(const char *plugin, const char *controller, const char *device, int frames)
{
    transport_lib lib;
    if (load_transport(plugin, &lib)) return 1;
    fss_transport_t *t = lib.create(NULL);
    if (!t) { fprintf(stderr, "[FAIL] inproc create\n"); return 1; }

    int rc = 1;
    char openc[600], opend[600];
    snprintf(openc, sizeof(openc), "ctrl=%s", controller);
    snprintf(opend, sizeof(opend), "dev=%s",  device);
    fss_node_t *ctrl = t->open(t->self, openc);
    fss_node_t *dev  = ctrl ? t->open(t->self, opend) : NULL;
    if (!ctrl || !dev) { fprintf(stderr, "[FAIL] open ctrl/dev\n"); goto out; }

    fss_endpoint_t *can_tx = t->get_endpoint(t->self, ctrl, "can_tx");
    if (!can_tx || t->bind(t->self, can_tx, "dev/can_rx") != FSS_SEND_OK) {
        fprintf(stderr, "[FAIL] bind ctrl/can_tx -> dev/can_rx\n"); goto out;
    }
    local_sim(t->get_endpoint(t->self, dev, "fss/sim"), SIM_STARTED);

    fss_endpoint_t ini; memset(&ini, 0, sizeof(ini));
    if (t->bind(t->self, &ini, "ctrl/tx") != FSS_SEND_OK || !ini.send) {
        fprintf(stderr, "[FAIL] bind ini -> ctrl/tx\n"); goto out;
    }
    int acked = drive_frames(&ini, frames);
    local_sim(t->get_endpoint(t->self, dev, "fss/sim"), SIM_STOPPED);
    if (acked == frames) { printf("PLATFORM CAN PASS: acked=%d/%d\n", acked, frames); rc = 0; }
    else fprintf(stderr, "[FAIL] acked=%d/%d\n", acked, frames);

out:
    if (dev)  t->close(t->self, dev);
    if (ctrl) t->close(t->self, ctrl);
    lib.destroy(t);
    return rc;
}

int main(int argc, char *argv[])
{
    const char *controller = opt_value(argc, argv, "--controller");
    const char *device     = opt_value(argc, argv, "--device");
    const char *framess    = opt_value(argc, argv, "--frames");
    int hop1_kind, hop2_kind;
    const char *hop1_plugin, *hop2_plugin;
    int frames = framess ? atoi(framess) : DEFAULT_FRAMES;

    if (!controller || !device ||
        !parse_hop(opt_value(argc, argv, "--hop1"), &hop1_kind, &hop1_plugin) ||
        !parse_hop(opt_value(argc, argv, "--hop2"), &hop2_kind, &hop2_plugin)) {
        fprintf(stderr, "usage: %s --hop1 <kind>:<plugin> --hop2 <kind>:<plugin> "
                        "--controller <path> --device <path> [--frames N]\n", argv[0]);
        return 2;
    }

    if (hop1_kind == K_INPROC && hop2_kind == K_INPROC)
        return run_all_inproc(hop1_plugin, controller, device, frames);

    /* Unique rendezvous names (inherited by forked children). */
    names_t nm;
    long pid = (long)getpid();
    snprintf(nm.shm_h1,  sizeof(nm.shm_h1),  "p%ld_h1", pid);
    snprintf(nm.shm_h2,  sizeof(nm.shm_h2),  "p%ld_h2", pid);
    snprintf(nm.zkey_h1, sizeof(nm.zkey_h1), "fss/p%ld/h1", pid);
    snprintf(nm.zkey_h2, sizeof(nm.zkey_h2), "fss/p%ld/h2", pid);
    int port = 17000 + (int)(pid % 800) * 2;
    snprintf(nm.zep_h1, sizeof(nm.zep_h1), "tcp/127.0.0.1:%d", port);
    snprintf(nm.zep_h2, sizeof(nm.zep_h2), "tcp/127.0.0.1:%d", port + 1);

    int cross1 = (hop1_kind != K_INPROC);
    int cross2 = (hop2_kind != K_INPROC);

    pid_t kids[2]; int nkids = 0;

    /* Fork downstream-first so servers exist before their clients attach:
     * device child (hop2 server) before controller child (its hop2 client). */
    pid_t dev_pid = -1;
    if (cross2) {
        dev_pid = fork();
        if (dev_pid < 0) { perror("fork dev"); return 1; }
        if (dev_pid == 0) run_device_child(hop2_kind, hop2_plugin, device, &nm, frames);
        kids[nkids++] = dev_pid;
    }

    if (cross1) {
        /* Controller runs in its own process; it co-hosts the device when hop2
         * is inproc (the {C,D} case). */
        pid_t ctrl_pid = fork();
        if (ctrl_pid < 0) { perror("fork ctrl"); return 1; }
        if (ctrl_pid == 0)
            run_controller_child(hop1_kind, hop1_plugin, hop2_kind, hop2_plugin,
                                 controller, device, &nm, frames);
        kids[nkids++] = ctrl_pid;
    }

    /* ── parent = initiator ── */
    int rc = 1;
    transport_lib up;      /* hop1 transport on the initiator side */
    fss_transport_t *tu = NULL;
    fss_node_t *ctrl_local = NULL;
    transport_lib down; int have_down = 0; fss_transport_t *td = NULL;
    fss_endpoint_t ini; memset(&ini, 0, sizeof(ini));

    if (!cross1) {
        /* hop1 inproc: parent hosts I + C in one inproc transport; hop2 is cross
         * (else run_all_inproc handled it), so bind C.can_tx over a hop2 client. */
        if (load_transport(hop1_plugin, &up)) goto pdone;
        tu = up.create(NULL);
        if (!tu) { fprintf(stderr, "[FAIL] parent inproc create\n"); goto pdone; }
        char openc[600]; snprintf(openc, sizeof(openc), "ctrl=%s", controller);
        ctrl_local = tu->open(tu->self, openc);
        if (!ctrl_local) { fprintf(stderr, "[FAIL] parent open ctrl\n"); goto pdone; }
        fss_endpoint_t *can_tx = tu->get_endpoint(tu->self, ctrl_local, "can_tx");

        if (load_transport(hop2_plugin, &down)) goto pdone;
        have_down = 1;
        char cfg2[256];
        client_config(hop2_kind, 0, nm.shm_h2, nm.zkey_h2, nm.zep_h2, cfg2, sizeof(cfg2));
        td = create_client(&down, hop2_kind, cfg2);
        if (!td) { fprintf(stderr, "[FAIL] parent hop2 client create\n"); goto pdone; }
        char bl[128]; bind_locator(hop2_kind, nm.shm_h2, nm.zkey_h2, "can_rx", bl, sizeof(bl));
        if (hop2_kind == K_ZENOH) msleep(500);
        if (td->bind(td->self, can_tx, bl) != FSS_SEND_OK) {
            fprintf(stderr, "[FAIL] parent bind can_tx -> %s\n", bl); goto pdone;
        }
        if (tu->bind(tu->self, &ini, "ctrl/tx") != FSS_SEND_OK || !ini.send) {
            fprintf(stderr, "[FAIL] parent bind ini -> ctrl/tx\n"); goto pdone;
        }
    } else {
        /* hop1 cross: parent is the initiator only; attach to the controller's
         * hop1 server. */
        if (load_transport(hop1_plugin, &up)) goto pdone;
        char cfg1[256];
        client_config(hop1_kind, 1, nm.shm_h1, nm.zkey_h1, nm.zep_h1, cfg1, sizeof(cfg1));
        tu = create_client(&up, hop1_kind, cfg1);
        if (!tu) { fprintf(stderr, "[FAIL] parent hop1 client create\n"); goto pdone; }
        char bl[128]; bind_locator(hop1_kind, nm.shm_h1, nm.zkey_h1, "tx", bl, sizeof(bl));
        if (hop1_kind == K_ZENOH) msleep(1000);
        if (tu->bind(tu->self, &ini, bl) != FSS_SEND_OK || !ini.send) {
            fprintf(stderr, "[FAIL] parent bind ini -> %s\n", bl); goto pdone;
        }
    }

    {
        /* Final settle so any zenoh pub/sub or queryable match completes before
         * the first frame (an unmatched publish is silently dropped).  The
         * two-zenoh-hop case sets up two sessions across three processes, so
         * give it more margin. */
        if (hop1_kind == K_ZENOH && hop2_kind == K_ZENOH)      msleep(900);
        else if (hop1_kind == K_ZENOH || hop2_kind == K_ZENOH) msleep(500);
        int acked = drive_frames(&ini, frames);
        int kids_ok = all_children_ok(kids, nkids);
        if (acked == frames && kids_ok) {
            printf("PLATFORM CAN PASS: acked=%d/%d\n", acked, frames);
            rc = 0;
        } else {
            fprintf(stderr, "[FAIL] acked=%d/%d children_ok=%d\n", acked, frames, kids_ok);
        }
    }

pdone:
    if (rc != 0) all_children_ok(kids, nkids);   /* reap on the failure path too */
    if (ctrl_local && tu) tu->close(tu->self, ctrl_local);
    if (tu) up.destroy(tu);
    if (have_down && td) down.destroy(td);
    return rc;
}
