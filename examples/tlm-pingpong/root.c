/*
 * root.c — orchestrator for tlm-pingpong over Zenoh.
 *
 * All orchestration commands use carrier wire form.
 */

#include "zenoh_helpers.h"
#include <fss/carrier.h>
#include <fss/layout.h>
#include <fss/orch_layouts.h>
#include <fss/orchestration.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

/* ---- helpers ----------------------------------------------------------- */

static pid_t
spawn_child(const char *binary, const char *node_name)
{
    pid_t p = fork();
    if (p != 0) return p;
    execl(binary, binary, node_name, NULL);
    perror("execl"); _exit(1);
}

static int
send_lifecycle(fss_pp_session_t *s, const char *target, const char *qname)
{
    const fss_layout_t *layout = fss_orch_layout_lifecycle(qname);

    fss_carrier_t req, resp;
    fss_carrier_alloc(&req,  layout);
    fss_carrier_alloc(&resp, layout);

    char key[128];
    snprintf(key, sizeof key, "fss/%s/control", target);
    int rc = fss_pp_query_carrier(s, key, &req, layout, &resp, 3000);

    fss_carrier_free(&req);
    fss_carrier_free(&resp);
    return rc;
}

static int
send_connect_port(fss_pp_session_t *s,
                  const char *initiator, const char *local_port,
                  const char *peer,      const char *peer_port)
{
    const fss_layout_t *layout = fss_orch_layout_connect_port();

    fss_carrier_t req, resp;
    fss_carrier_alloc(&req,  layout);
    fss_carrier_alloc(&resp, layout);

    fss_orch_connect_port_t *cp = (fss_orch_connect_port_t *)req.data_ptr;
    snprintf(cp->local_port,     sizeof cp->local_port,     "%s", local_port);
    snprintf(cp->peer.name,      sizeof cp->peer.name,      "%s", peer);
    snprintf(cp->peer.transport, sizeof cp->peer.transport, "zenoh");
    snprintf(cp->peer.endpoint,  sizeof cp->peer.endpoint,  "(by-name)");
    snprintf(cp->peer_port,      sizeof cp->peer_port,      "%s", peer_port);
    cp->bidirectional = false;

    char key[128];
    snprintf(key, sizeof key, "fss/%s/control", initiator);
    int rc = fss_pp_query_carrier(s, key, &req, layout, &resp, 3000);

    fss_carrier_free(&req);
    fss_carrier_free(&resp);
    return rc;
}

/* Poll the control queryable until it responds (node is up). */
static int
wait_for_node(fss_pp_session_t *s, const char *node_name,
              uint32_t total_timeout_ms)
{
    char key[128];
    snprintf(key, sizeof key, "fss/%s/control", node_name);
    uint32_t elapsed = 0;
    while (elapsed < total_timeout_ms) {
        /* Send an initialise carrier as a probe — it's idempotent. */
        const fss_layout_t *layout = fss_orch_layout_initialise();
        fss_carrier_t req, resp;
        fss_carrier_alloc(&req,  layout);
        fss_carrier_alloc(&resp, layout);
        int rc = fss_pp_query_carrier(s, key, &req, layout, &resp, 200);
        fss_carrier_free(&req);
        fss_carrier_free(&resp);
        if (rc == 0) return 0;
        usleep(100000);
        elapsed += 300;
    }
    return -1;
}

/* ---- main -------------------------------------------------------------- */

int
main(int argc, char **argv)
{
    if (argc != 3) {
        fprintf(stderr, "usage: %s <cpu0-bin> <mem0-bin>\n", argv[0]);
        return 2;
    }

    fss_pp_session_t *s = fss_pp_open("root", "listen", "tcp/127.0.0.1:17447");
    if (!s) { fprintf(stderr, "[root] zenoh open failed\n"); return 1; }
    printf("[root] session open\n");

    usleep(300000);

    pid_t cpu = spawn_child(argv[1], "cpu0");
    pid_t mem = spawn_child(argv[2], "mem0");
    if (cpu < 0 || mem < 0) { fprintf(stderr, "[root] spawn failed\n"); return 1; }
    printf("[root] spawned cpu0 (pid=%d), mem0 (pid=%d)\n", cpu, mem);

    if (wait_for_node(s, "cpu0", 5000) != 0) {
        fprintf(stderr, "[root] cpu0 not reachable\n");
        return 1;
    }
    if (wait_for_node(s, "mem0", 5000) != 0) {
        fprintf(stderr, "[root] mem0 not reachable\n");
        return 1;
    }
    printf("[root] both nodes reachable\n");

    if (send_connect_port(s, "cpu0", "tlm-out", "mem0", "tlm-in") != 0) {
        fprintf(stderr, "[root] connect-port to cpu0 failed\n");
        return 1;
    }
    printf("[root] connect-port sent\n");

    printf("[root] lifecycle: start\n");
    send_lifecycle(s, "mem0", FSS_LIFECYCLE_QNAME("start"));
    send_lifecycle(s, "cpu0", FSS_LIFECYCLE_QNAME("start"));

    sleep(2);

    printf("[root] lifecycle: stop\n");
    send_lifecycle(s, "cpu0", FSS_LIFECYCLE_QNAME("stop"));
    send_lifecycle(s, "mem0", FSS_LIFECYCLE_QNAME("stop"));

    printf("[root] lifecycle: finalise\n");
    send_lifecycle(s, "cpu0", FSS_LIFECYCLE_QNAME("finalise"));
    send_lifecycle(s, "mem0", FSS_LIFECYCLE_QNAME("finalise"));

    waitpid(cpu, NULL, 0);
    waitpid(mem, NULL, 0);

    fss_pp_close(s);
    printf("[root] done\n");
    return 0;
}
