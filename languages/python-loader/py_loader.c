/*
 * py_loader.c — the FSS Python-loader binding: a C cdylib that embeds CPython so
 * a Python model can be a dlopen'd FSS artefact, just like a C/Rust/SystemC one.
 *
 * This closes the one gap in the open() story: a Python interpreter is not a
 * cdylib, so a transport can't dlopen a .py directly.  Instead a transport
 * dlopens THIS loader (a real cdylib exporting fss_create / fss_get_endpoint /
 * fss_destroy); the loader embeds CPython, imports a model module, and bridges
 * its endpoints to Python.  The model module + its directory are baked in at
 * compile time (FSS_PY_MODULE / FSS_PY_DIR) — the same pattern the FMI artefact
 * uses for its FMU path — so the loader is opened with a plain "<node>=<path>"
 * locator and needs no new locator grammar.
 *
 * The model module must expose:
 *   fss_create(name) -> object        # construct the device
 *   object.receive(data: bytes) -> int   # handle one carrier's flat bytes; 0 = OK
 *   object.report()                   # optional: print a summary at teardown
 *
 * Threading: Py_Initialize acquires the GIL on the init thread; we release it
 * (PyEval_SaveThread) so a transport's reader/handler thread can re-acquire via
 * PyGILState_Ensure for each receive — a foreign C thread safely entering Python.
 */
#include "fss/artefact_abi.h"
#include "fss/endpoint.h"

#define PY_SSIZE_T_CLEAN
#include <Python.h>

#include <stdlib.h>
#include <string.h>

#ifndef FSS_PY_MODULE
#  error "FSS_PY_MODULE must be defined (the python model module name)"
#endif
#ifndef FSS_PY_DIR
#  error "FSS_PY_DIR must be defined (directory containing the module .py)"
#endif

typedef struct {
    fss_endpoint_t can_rx;   /* inbound endpoint bridged to the python device */
    PyObject      *obj;      /* the python device instance                    */
} py_node;

static int g_py_inited = 0;   /* process-wide: Py_Initialize once */

/* Inbound: hand the carrier's flat data region to the python device's
 * receive(bytes) and return its int status.  Runs on whatever (possibly
 * foreign) thread the transport delivers on — reacquire the GIL each time. */
static int py_receive(void *self, fss_carrier_t *c)
{
    py_node *n = (py_node *)self;
    if (!n->obj || !c || !c->data_ptr) return FSS_SEND_NO_RECEIVER;

    PyGILState_STATE gil = PyGILState_Ensure();
    int rc = FSS_SEND_NO_RECEIVER;
    PyObject *res = PyObject_CallMethod(n->obj, "receive", "y#",
                                        (const char *)c->data_ptr,
                                        (Py_ssize_t)c->data_size);
    if (res) {
        rc = PyLong_Check(res) ? (int)PyLong_AsLong(res) : FSS_SEND_OK;
        Py_DECREF(res);
    } else {
        PyErr_Print();
    }
    PyGILState_Release(gil);
    return rc;
}

FSS_EXPORT fss_node_t *fss_create(fss_transport_t *transport, const char *name)
{
    (void)transport;
    py_node *n = (py_node *)calloc(1, sizeof(py_node));
    if (!n) return NULL;

    if (!g_py_inited) {
        Py_Initialize();                       /* acquires the GIL on this thread */
        PyObject *sys  = PyImport_ImportModule("sys");
        PyObject *path  = sys ? PyObject_GetAttrString(sys, "path") : NULL;
        if (path) {
            PyObject *d = PyUnicode_FromString(FSS_PY_DIR);
            PyList_Append(path, d);
            Py_DECREF(d);
        }
        Py_XDECREF(path);
        Py_XDECREF(sys);
        PyEval_SaveThread();                   /* release the GIL for other threads */
        g_py_inited = 1;
    }

    PyGILState_STATE gil = PyGILState_Ensure();
    PyObject *mod = PyImport_ImportModule(FSS_PY_MODULE);
    PyObject *obj = mod ? PyObject_CallMethod(mod, "fss_create", "s", name ? name : "") : NULL;
    Py_XDECREF(mod);
    if (!obj) {
        PyErr_Print();
        PyGILState_Release(gil);
        free(n);
        return NULL;
    }
    n->obj = obj;
    PyGILState_Release(gil);

    n->can_rx.self    = n;
    n->can_rx.receive = py_receive;
    return (fss_node_t *)n;
}

FSS_EXPORT fss_endpoint_t *fss_get_endpoint(fss_node_t *node, const char *endpoint_name)
{
    py_node *n = (py_node *)node;
    if (strcmp(endpoint_name, "can_rx") == 0) return &n->can_rx;
    return NULL;
}

FSS_EXPORT void fss_destroy(fss_node_t *node)
{
    py_node *n = (py_node *)node;
    if (n->obj) {
        PyGILState_STATE gil = PyGILState_Ensure();
        PyObject *res = PyObject_CallMethod(n->obj, "report", NULL);  /* optional */
        if (res) Py_DECREF(res); else PyErr_Clear();
        Py_DECREF(n->obj);
        PyGILState_Release(gil);
    }
    free(n);
    /* Intentionally NOT Py_Finalize: other instances may share the interpreter,
     * and finalize/fork interplay is fragile.  Process exit reclaims it. */
}
