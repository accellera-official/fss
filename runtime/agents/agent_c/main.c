/*
 * This file is part of fss
 * Copyright (c) Qualcomm Innovation Center, Inc. All Rights Reserved.
 * Author: Mark Burton
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */

/*
 * fss-agent-c — the agent for C / SystemC / Rust models.
 *
 * The agent is the LOADABLE UNIT, one per language.  This one is a binary that
 * loads a cdylib model (an artefact-ABI DLL) via the cdylib model loader; the
 * Python and FMI agents will differ ONLY in their loader (embed CPython / dlopen
 * a .fmu), sharing the same agent-core.  main() does nothing but parse the
 * born-with facts off argv (the private launcher<->agent contract) and hand them
 * to the generic fss_agent_run with the cdylib loader.  Which MODEL to construct
 * is NOT born-with: it arrives later over the control path (OP_CONSTRUCT).
 */
#include "fss/runtime/agent_core.h"
#include "fss/runtime/model_cdylib.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const char *opt(int argc, char **argv, const char *key)
{
    for (int i = 1; i + 1 < argc; i++)
        if (!strcmp(argv[i], key)) return argv[i + 1];
    return NULL;
}

int main(int argc, char **argv)
{
    const char *inproc = opt(argc, argv, "--inproc");
    const char *shm    = opt(argc, argv, "--shm");
    const char *zenoh  = opt(argc, argv, "--zenoh");     /* may be absent */
    const char *zrole  = opt(argc, argv, "--zrole");
    const char *zrv    = opt(argc, argv, "--zrv");
    const char *home   = opt(argc, argv, "--home");
    const char *frames = opt(argc, argv, "--frames");
    const char *period = opt(argc, argv, "--period-us");

    if (!inproc || !shm || !home) {
        fprintf(stderr, "fss-agent-c: need --inproc --shm --home "
                        "(and --zrole --zrv --frames --period-us)\n");
        return 2;
    }

    return fss_agent_run(&fss_model_cdylib, inproc, shm, zenoh,
                         zrole, zrv, home,
                         frames ? atoi(frames) : 0,
                         period ? atoi(period) : 0);
}
