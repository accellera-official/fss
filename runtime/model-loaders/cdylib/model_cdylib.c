/*
 * This file is part of fss
 * Copyright (c) Qualcomm Innovation Center, Inc. All Rights Reserved.
 * Author: Mark Burton
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */

/*
 * model_cdylib.c — the model loader for a C / SystemC / Rust cdylib.
 *
 * The simplest possible loader: the model IS an artefact-ABI DLL, so the
 * in-proc construction transport already knows how to bring it to life
 * (dlopen + fss_create via open("<node>=<path>"), get_endpoint, close).  This
 * loader therefore delegates straight to the construction transport — no
 * language runtime to embed, no wrapper.  It is what makes the cdylib languages
 * fall out of the agent model for free (byte-identical to the pre-loader path).
 *
 * A Python or FMI loader will present the SAME three verbs while constructing
 * very differently (embed CPython + load a .py; dlopen a .fmu behind a per-role
 * wrapper) — that is the whole point of the model-loader seam.
 */
#include "fss/runtime/agent_core.h"

#include <stdio.h>

static fss_node_t *cdylib_construct(void *self, fss_transport_t *ctor,
                                    const char *node, const char *model_locator)
{
    (void)self;
    char open[600];
    snprintf(open, sizeof(open), "%s=%s", node, model_locator);
    return ctor->open(ctor->self, open);
}

static fss_endpoint_t *cdylib_get_endpoint(void *self, fss_transport_t *ctor,
                                           fss_node_t *node, const char *ep)
{
    (void)self;
    return ctor->get_endpoint(ctor->self, node, ep);
}

static void cdylib_destroy(void *self, fss_transport_t *ctor, fss_node_t *node)
{
    (void)self;
    ctor->close(ctor->self, node);
}

/* The exported cdylib loader.  An agent links this and hands &fss_model_cdylib
 * to fss_agent_run. */
const fss_model_loader_t fss_model_cdylib = {
    NULL, cdylib_construct, cdylib_get_endpoint, cdylib_destroy
};
