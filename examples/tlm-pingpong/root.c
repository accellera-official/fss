/*
 * root.c — orchestrator for tlm-pingpong over Zenoh.
 *
 * Spawns cpu0 and mem0 as child processes, registers a bootstrap
 * queryable for each (carrying parent / config-source peer-refs),
 * waits for them to declare manifests, sends connect-port to cpu0
 * to wire its tlm-out to mem0's tlm-in, drives lifecycle.
 */

#include "zenoh_helpers.h"
#include <fss/bag.h>
#include <fss/basics.h>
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
    /* child */
    execl(binary, binary, node_name, NULL);
    perror("execl"); _exit(1);
}

static void
build_bootstrap_bag(fss_bag_t *bag, const char *child_name)
{
    (void)child_name;
    fss_orch_peer_ref_t parent = {0};
    snprintf(parent.name,      sizeof parent.name,      "root");
    snprintf(parent.transport, sizeof parent.transport, "zenoh");
    snprintf(parent.endpoint,  sizeof parent.endpoint,  "fss/root");
    fss_bag_set_orch_parent       (bag, &parent);
    fss_bag_set_orch_config_source(bag, &parent);
}

static int
send_lifecycle(fss_pp_session_t *s, const char *target, const char *qname)
{
    fss_bag_t req = {0}, resp = {0};
    fss_bag_add(&req, qname, "0.1.0", "raw", NULL, 0);
    char key[128];
    snprintf(key, sizeof key, "fss/%s/control", target);
    int rc = fss_pp_query(s, key, &req, &resp, /*ms=*/3000);
    fss_bag_clear(&req); fss_bag_clear(&resp);
    return rc;
}

static int
send_connect_port(fss_pp_session_t *s,
                  const char *initiator, const char *local_port,
                  const char *peer,      const char *peer_port)
{
    fss_bag_t req = {0}, resp = {0};
    fss_orch_peer_ref_t pr = {0};
    snprintf(pr.name,      sizeof pr.name,      "%s", peer);
    snprintf(pr.transport, sizeof pr.transport, "zenoh");
    snprintf(pr.endpoint,  sizeof pr.endpoint,  "(by-name)");

    fss_orch_connect_port_t cp = {0};
    snprintf(cp.local_port, sizeof cp.local_port, "%s", local_port);
    snprintf(cp.peer_port,  sizeof cp.peer_port,  "%s", peer_port);
    cp.peer = pr;
    fss_bag_set_orch_connect_port(&req, &cp);
    char key[128];
    snprintf(key, sizeof key, "fss/%s/control", initiator);
    int rc = fss_pp_query(s, key, &req, &resp, /*ms=*/3000);
    fss_bag_clear(&req); fss_bag_clear(&resp);
    return rc;
}

static int
wait_for_manifest(fss_pp_session_t *s, const char *node_name,
                  uint32_t total_timeout_ms)
{
    char key[128];
    snprintf(key, sizeof key, "fss/%s/manifest", node_name);
    uint32_t elapsed = 0;
    while (elapsed < total_timeout_ms) {
        fss_bag_t resp = {0};
        if (fss_pp_query(s, key, &(fss_bag_t){0}, &resp, 200) == 0
            && fss_bag_count(&resp) > 0) {
            fss_bag_clear(&resp);
            return 0;
        }
        fss_bag_clear(&resp);
        usleep(100000);    /* 100ms */
        elapsed += 300;    /* approximate */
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

    /* Listen on a fixed loopback port; children connect to us. */
    fss_pp_session_t *s = fss_pp_open("root", "listen", "tcp/127.0.0.1:17447");
    if (!s) { fprintf(stderr, "[root] zenoh open failed\n"); return 1; }
    printf("[root] session open\n");

    /* Stage 1: bootstrap bags for both children. */
    fss_bag_t boot_cpu0 = {0}, boot_mem0 = {0};
    build_bootstrap_bag(&boot_cpu0, "cpu0");
    build_bootstrap_bag(&boot_mem0, "mem0");
    fss_pp_serve_static(s, "fss/cpu0/bootstrap", &boot_cpu0);
    fss_pp_serve_static(s, "fss/mem0/bootstrap", &boot_mem0);
    printf("[root] bootstrap queryables registered\n");

    /* Give Zenoh a moment to gossip the queryable declarations. */
    usleep(300000);

    /* Stage 2: spawn children. */
    pid_t cpu = spawn_child(argv[1], "cpu0");
    pid_t mem = spawn_child(argv[2], "mem0");
    if (cpu < 0 || mem < 0) { fprintf(stderr, "[root] spawn failed\n"); return 1; }
    printf("[root] spawned cpu0 (pid=%d), mem0 (pid=%d)\n", cpu, mem);

    /* Stage 3: wait for both to advertise manifests. */
    if (wait_for_manifest(s, "cpu0", 5000) != 0) {
        fprintf(stderr, "[root] cpu0 manifest never appeared\n");
        return 1;
    }
    if (wait_for_manifest(s, "mem0", 5000) != 0) {
        fprintf(stderr, "[root] mem0 manifest never appeared\n");
        return 1;
    }
    printf("[root] both manifests visible\n");

    /* Stage 4: wire cpu0.tlm-out → mem0.tlm-in. */
    if (send_connect_port(s, "cpu0", "tlm-out", "mem0", "tlm-in") != 0) {
        fprintf(stderr, "[root] connect-port to cpu0 failed\n");
        return 1;
    }
    printf("[root] connect-port sent\n");

    /* Stage 5: drive lifecycle. */
    printf("[root] lifecycle: initialise\n");
    send_lifecycle(s, "mem0", "fss-community:lifecycle/initialise");
    send_lifecycle(s, "cpu0", "fss-community:lifecycle/initialise");

    printf("[root] lifecycle: start\n");
    send_lifecycle(s, "mem0", "fss-community:lifecycle/start");
    send_lifecycle(s, "cpu0", "fss-community:lifecycle/start");

    /* Give cpu0's worker time to do its TLM transactions.
     * Real systems would have explicit handshaking. */
    sleep(2);

    printf("[root] lifecycle: stop\n");
    send_lifecycle(s, "cpu0", "fss-community:lifecycle/stop");
    send_lifecycle(s, "mem0", "fss-community:lifecycle/stop");

    printf("[root] lifecycle: finalise\n");
    send_lifecycle(s, "cpu0", "fss-community:lifecycle/finalise");
    send_lifecycle(s, "mem0", "fss-community:lifecycle/finalise");

    /* Stage 6: wait for children to exit. */
    waitpid(cpu, NULL, 0);
    waitpid(mem, NULL, 0);

    fss_bag_clear(&boot_cpu0);
    fss_bag_clear(&boot_mem0);
    fss_pp_close(s);
    printf("[root] done\n");
    return 0;
}
