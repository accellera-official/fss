/*
 * fmi_shell.c — FMI 3.0 FMU that wraps an FSS plugin.
 *
 * Exposes one Binary input variable (vr=0, FSS bag carrying TLM
 * requests) and one Binary output variable (vr=1, response bags).
 *
 * The plugin to wrap is selected via the resourcePath argument
 * passed to fmi3InstantiateCoSimulation; in this minimal sketch we
 * use an env var FSS_PLUGIN_PATH instead of decoding URI handling.
 */

#include <fmi3Functions.h>
#include "../in-proc-plugin/include/fss_plugin.h"

#include <fss/bag.h>
#include <fss/cbor.h>

#include <dlfcn.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ----------------------------------------------------------------------- */

#define VR_TLM_IN   0
#define VR_TLM_OUT  1

typedef struct fmi_inst {
    fmi3InstanceEnvironment env;
    fmi3LogMessageCallback  log;

    void                       *dl;
    fss_plugin_node_t          *plugin_node;
    fss_plugin_stream_handler_t plugin_handler;
    void (*plugin_destroy)(fss_plugin_node_t *);

    /* Last response bag, encoded as CBOR — held until fmi3GetBinary
     * reads it. */
    uint8_t *out_bytes;
    size_t   out_len;
} fmi_inst_t;

static void
log_msg(fmi_inst_t *i, fmi3Status s, const char *cat, const char *fmt, ...)
{
    if (!i->log) return;
    char buf[256];
    va_list ap; va_start(ap, fmt);
    vsnprintf(buf, sizeof buf, fmt, ap);
    va_end(ap);
    i->log(i->env, s, cat, buf);
}

/* ----------------------------------------------------------------------- */
/* Lifecycle                                                                */
/* ----------------------------------------------------------------------- */

fmi3Instance
fmi3InstantiateCoSimulation(fmi3String                   instanceName,
                            fmi3String                   instantiationToken,
                            fmi3String                   resourcePath,
                            fmi3Boolean                  visible,
                            fmi3Boolean                  loggingOn,
                            fmi3Boolean                  eventModeUsed,
                            fmi3Boolean                  earlyReturnAllowed,
                            const fmi3ValueReference     requiredIntermediateVariables[],
                            size_t                       nRequiredIntermediateVariables,
                            fmi3InstanceEnvironment      instanceEnvironment,
                            fmi3LogMessageCallback       logMessage,
                            fmi3IntermediateUpdateCallback intermediateUpdate)
{
    (void)instantiationToken; (void)resourcePath;
    (void)visible; (void)loggingOn; (void)eventModeUsed; (void)earlyReturnAllowed;
    (void)requiredIntermediateVariables; (void)nRequiredIntermediateVariables;
    (void)intermediateUpdate;

    fmi_inst_t *i = calloc(1, sizeof *i);
    if (!i) return NULL;
    i->env = instanceEnvironment;
    i->log = logMessage;

    const char *plugin_path = getenv("FSS_PLUGIN_PATH");
    if (!plugin_path) {
        log_msg(i, fmi3Error, "logFmi3Call",
            "FSS_PLUGIN_PATH env var not set; cannot load FSS plugin");
        free(i);
        return NULL;
    }

    i->dl = dlopen(plugin_path, RTLD_NOW | RTLD_LOCAL);
    if (!i->dl) {
        log_msg(i, fmi3Error, "logFmi3Call",
            "dlopen(%s) failed: %s", plugin_path, dlerror());
        free(i);
        return NULL;
    }

    fss_plugin_node_t *(*create)(const char *, const fss_bag_t *) =
        dlsym(i->dl, "fss_plugin_create");
    fss_plugin_stream_handler_t (*handler)(fss_plugin_node_t *) =
        dlsym(i->dl, "fss_plugin_handler");
    i->plugin_destroy = dlsym(i->dl, "fss_plugin_destroy");

    if (!create || !handler || !i->plugin_destroy) {
        log_msg(i, fmi3Error, "logFmi3Call",
            "plugin missing required entry points");
        dlclose(i->dl); free(i);
        return NULL;
    }

    fss_bag_t bootstrap = {0};
    i->plugin_node    = create(instanceName, &bootstrap);
    i->plugin_handler = handler(i->plugin_node);
    fss_bag_clear(&bootstrap);

    log_msg(i, fmi3OK, "logFmi3Call", "instantiated, plugin=%s", plugin_path);
    return i;
}

void
fmi3FreeInstance(fmi3Instance instance)
{
    fmi_inst_t *i = instance;
    if (!i) return;
    if (i->plugin_node && i->plugin_destroy) i->plugin_destroy(i->plugin_node);
    if (i->dl) dlclose(i->dl);
    free(i->out_bytes);
    free(i);
}

fmi3Status
fmi3EnterInitializationMode(fmi3Instance instance,
    fmi3Boolean toleranceDefined, fmi3Float64 tolerance,
    fmi3Float64 startTime,
    fmi3Boolean stopTimeDefined, fmi3Float64 stopTime)
{
    (void)toleranceDefined; (void)tolerance;
    (void)startTime; (void)stopTimeDefined; (void)stopTime;
    fmi_inst_t *i = instance;
    fss_bag_t cmd = {0}, ack = {0};
    fss_bag_add(&cmd, "fss-community:lifecycle/initialise", "0.1.0", "raw", NULL, 0);
    i->plugin_handler(i->plugin_node, "control", &cmd, &ack);
    fss_bag_clear(&cmd); fss_bag_clear(&ack);
    return fmi3OK;
}

fmi3Status
fmi3ExitInitializationMode(fmi3Instance instance)
{
    fmi_inst_t *i = instance;
    fss_bag_t cmd = {0}, ack = {0};
    fss_bag_add(&cmd, "fss-community:lifecycle/start", "0.1.0", "raw", NULL, 0);
    i->plugin_handler(i->plugin_node, "control", &cmd, &ack);
    fss_bag_clear(&cmd); fss_bag_clear(&ack);
    return fmi3OK;
}

fmi3Status
fmi3Terminate(fmi3Instance instance)
{
    fmi_inst_t *i = instance;
    fss_bag_t cmd = {0}, ack = {0};
    fss_bag_add(&cmd, "fss-community:lifecycle/stop", "0.1.0", "raw", NULL, 0);
    i->plugin_handler(i->plugin_node, "control", &cmd, &ack);
    fss_bag_clear(&cmd); fss_bag_clear(&ack);
    return fmi3OK;
}

fmi3Status
fmi3DoStep(fmi3Instance instance,
    fmi3Float64 currentCommunicationPoint,
    fmi3Float64 communicationStepSize,
    fmi3Boolean noSetFMUStatePriorToCurrentPoint,
    fmi3Boolean *eventHandlingNeeded,
    fmi3Boolean *terminateSimulation,
    fmi3Boolean *earlyReturn,
    fmi3Float64 *lastSuccessfulTime)
{
    (void)instance; (void)currentCommunicationPoint;
    (void)noSetFMUStatePriorToCurrentPoint;
    if (eventHandlingNeeded)   *eventHandlingNeeded = fmi3False;
    if (terminateSimulation)   *terminateSimulation = fmi3False;
    if (earlyReturn)           *earlyReturn = fmi3False;
    if (lastSuccessfulTime)    *lastSuccessfulTime = currentCommunicationPoint + communicationStepSize;
    return fmi3OK;
}

/* ----------------------------------------------------------------------- */
/* Binary IO                                                                */
/* ----------------------------------------------------------------------- */

fmi3Status
fmi3SetBinary(fmi3Instance instance,
              const fmi3ValueReference vr[], size_t nvr,
              const size_t   sizes[],
              const fmi3Binary values[],
              size_t           nValues)
{
    (void)nValues;
    fmi_inst_t *i = instance;
    for (size_t k = 0; k < nvr; k++) {
        if (vr[k] != VR_TLM_IN) continue;

        fss_bag_t req = {0}, resp = {0};
        if (fss_bag_decode_cbor(values[k], sizes[k], &req) != 0) {
            log_msg(i, fmi3Error, "logFmi3Call",
                "fmi3SetBinary: CBOR decode failed");
            return fmi3Error;
        }

        i->plugin_handler(i->plugin_node, "tlm-in", &req, &resp);

        /* Encode response and stash for the next fmi3GetBinary on
         * VR_TLM_OUT. */
        free(i->out_bytes);
        i->out_bytes = malloc(8192);
        if (!i->out_bytes) { fss_bag_clear(&req); fss_bag_clear(&resp); return fmi3Error; }
        if (fss_bag_encode_cbor(&resp, i->out_bytes, 8192, &i->out_len) != 0) {
            free(i->out_bytes); i->out_bytes = NULL; i->out_len = 0;
            fss_bag_clear(&req); fss_bag_clear(&resp);
            return fmi3Error;
        }

        fss_bag_clear(&req);
        fss_bag_clear(&resp);
    }
    return fmi3OK;
}

fmi3Status
fmi3GetBinary(fmi3Instance instance,
              const fmi3ValueReference vr[], size_t nvr,
              size_t       sizes[],
              fmi3Binary   values[],
              size_t       nValues)
{
    (void)nValues;
    fmi_inst_t *i = instance;
    for (size_t k = 0; k < nvr; k++) {
        if (vr[k] != VR_TLM_OUT) {
            sizes[k] = 0;
            values[k] = NULL;
            continue;
        }
        sizes[k]  = i->out_len;
        values[k] = i->out_bytes;
    }
    return fmi3OK;
}

/* ----------------------------------------------------------------------- */
/* Stub-out everything else FMI requires.  Real FMU would implement.       */
/* ----------------------------------------------------------------------- */

const char* fmi3GetVersion(void) { return "3.0"; }

fmi3Status fmi3SetDebugLogging(fmi3Instance i, fmi3Boolean l, size_t n, const fmi3String c[])
    { (void)i;(void)l;(void)n;(void)c; return fmi3OK; }

fmi3Status fmi3Reset(fmi3Instance i) { (void)i; return fmi3OK; }

fmi3Status fmi3EnterEventMode(fmi3Instance i) { (void)i; return fmi3OK; }
fmi3Status fmi3EnterStepMode(fmi3Instance i)  { (void)i; return fmi3OK; }

fmi3Status fmi3UpdateDiscreteStates(fmi3Instance i,
    fmi3Boolean *a, fmi3Boolean *b, fmi3Boolean *c, fmi3Boolean *d, fmi3Boolean *e, fmi3Float64 *f)
    { (void)i; if(a)*a=fmi3False; if(b)*b=fmi3False; if(c)*c=fmi3False;
              if(d)*d=fmi3False; if(e)*e=fmi3False; if(f)*f=0; return fmi3OK; }
