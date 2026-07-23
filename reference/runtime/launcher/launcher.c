/*
 * This file is part of fss
 * Copyright (c) Qualcomm Innovation Center, Inc. All Rights Reserved.
 * Author: Mark Burton
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */

/*
 * launcher.c — reference local launcher (see launcher.h).  NON-NORMATIVE.
 *
 * fork + execv the agent binary, born-with marshalled onto argv with explicit
 * flags (order-independent, so the agent's parse is robust).  The flag names
 * here and the agent's parser are a PRIVATE contract between this launcher and
 * this agent, not an FSS ABI: a different launcher/agent pair may agree on env,
 * a control-fd handshake, or anything else.
 */
#include "fss/runtime/launcher.h"

#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>

pid_t fss_launch_agent(const char *agent_path, const fss_born_with *bw)
{
    char frames[16], period[16];
    snprintf(frames, sizeof(frames), "%d", bw->frames);
    snprintf(period, sizeof(period), "%d", bw->period_us);

    /* Fixed-slot argv; data-edge transports are resolved by name from the
     * transport dir, so no per-transport plugin path is passed (only the
     * construction plugin and the control breadcrumb).  NULL-terminated for execv. */
    const char *argv[24];
    int n = 0;
    argv[n++] = agent_path;
    argv[n++] = "--inproc";        argv[n++] = bw->inproc_plugin;
    argv[n++] = "--transport-dir"; argv[n++] = bw->transport_dir ? bw->transport_dir : "";
    argv[n++] = "--model-dir";     argv[n++] = bw->model_dir ? bw->model_dir : "";
    argv[n++] = "--zrole";         argv[n++] = bw->zrole ? bw->zrole : "connect";
    argv[n++] = "--zrv";           argv[n++] = bw->zrv ? bw->zrv : "";
    argv[n++] = "--fss-parent";    argv[n++] = bw->breadcrumb;
    argv[n++] = "--frames";        argv[n++] = frames;
    argv[n++] = "--period-us";     argv[n++] = period;
    argv[n]   = NULL;

    pid_t pid = fork();
    if (pid < 0) { perror("fss_launch_agent: fork"); return -1; }
    if (pid == 0) {
        execv(agent_path, (char *const *)argv);
        perror("fss_launch_agent: execv");   /* only reached on failure */
        _exit(127);
    }
    return pid;
}
