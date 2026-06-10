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
 * The loader is carrier-AGNOSTIC: it ferries opaque (id, data, meta) bytes; all
 * carrier layout lives in the Python model (an example), never here.
 *
 * The model module must expose:
 *   fss_create(name) -> object
 * and the object MAY expose:
 *   object.endpoints() -> [(name, "in"|"out"), ...]   # default [("can_rx","in")]
 *   object.receive(carrier_id:int, data:bytes)        # for each "in" endpoint
 *        -> int                                         #   terminal status (0=OK), OR
 *        -> (out_name:str, id:int, data:bytes, meta:bytes)  # forward on an "out" ep
 *   object.start() -> iterable[(out_name, id, data, meta)]  # fired on sim Started
 *   object.report()                                    # optional teardown summary
 *
 * Threading: Py_Initialize acquires the GIL on the init thread; we release it
 * (PyEval_SaveThread) so a transport's reader/handler thread can re-acquire via
 * PyGILState_Ensure for each call — a foreign C thread safely entering Python.
 * The interpreter is process-global (Py_IsInitialized guards init), so several
 * Python artefacts can coexist in one process (e.g. an all-Python in-proc chain).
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

#define MAX_EP        4
#define EP_NAME_CAP   32
#define SIM_STARTED   2u   /* sim::EventCode::Started (atoms/sim/EventCode) */

typedef struct py_node py_node;
typedef struct { py_node *node; int idx; } ep_ctx;

struct py_node {
    fss_endpoint_t eps[MAX_EP];
    ep_ctx         ctx[MAX_EP];
    char           names[MAX_EP][EP_NAME_CAP];
    int            is_out[MAX_EP];
    int            n_eps;
    fss_endpoint_t sim;        /* standard fss/sim control port */
    PyObject      *obj;        /* the python model instance      */
    int            has_start;
};

/* Find an outbound endpoint by name, or NULL. */
static fss_endpoint_t *find_out(py_node *n, const char *name)
{
    for (int i = 0; i < n->n_eps; ++i)
        if (n->is_out[i] && strcmp(n->names[i], name) == 0)
            return &n->eps[i];
    return NULL;
}

/* Send one (out_name, id, data, meta) spec on the named outbound endpoint.
 * Called with the GIL held; returns the transport status. */
static int send_spec(py_node *n, PyObject *spec)
{
    if (!PyTuple_Check(spec) || PyTuple_Size(spec) != 4) {
        PyErr_SetString(PyExc_TypeError, "send spec must be (out_name, id, data, meta)");
        return FSS_SEND_NO_RECEIVER;
    }
    const char *out_name = PyUnicode_AsUTF8(PyTuple_GetItem(spec, 0));
    unsigned long long cid = PyLong_AsUnsignedLongLong(PyTuple_GetItem(spec, 1));
    Py_buffer data, meta;
    if (!out_name ||
        PyObject_GetBuffer(PyTuple_GetItem(spec, 2), &data, PyBUF_SIMPLE) != 0)
        return FSS_SEND_NO_RECEIVER;
    int have_meta = (PyObject_GetBuffer(PyTuple_GetItem(spec, 3), &meta, PyBUF_SIMPLE) == 0);

    fss_endpoint_t *ep = find_out(n, out_name);
    int rc = FSS_SEND_NO_RECEIVER;
    if (ep && ep->send) {
        fss_carrier_t c;
        memset(&c, 0, sizeof(c));
        c.id        = (uint64_t)cid;
        c.data_ptr  = data.buf;
        c.data_size = (uint64_t)data.len;
        c.meta_ptr  = have_meta ? meta.buf : NULL;
        c.meta_size = have_meta ? (uint64_t)meta.len : 0;
        /* RELEASE the GIL across the outbound send: it is a foreign, possibly
         * blocking call that may RE-ENTER Python on another thread (e.g. a
         * downstream Python node reached through a kernel-bearing controller's
         * cross-thread dispatch).  Holding the GIL here would deadlock that node's
         * PyGILState_Ensure against ours.  The buffers stay pinned (we hold the
         * Py_buffer refs), so data_ptr/meta_ptr remain valid without the GIL. */
        Py_BEGIN_ALLOW_THREADS
        rc = ep->send(ep->send_ctx, &c);
        Py_END_ALLOW_THREADS
    }
    PyBuffer_Release(&data);
    if (have_meta) PyBuffer_Release(&meta);
    return rc;
}

/* Inbound: hand (carrier_id, flat data) to the python model's receive().  The
 * model returns either an int status (terminal device) or a send spec to
 * forward on an outbound endpoint (controller).  Runs on a possibly-foreign
 * transport thread — reacquire the GIL. */
static int py_receive(void *self, fss_carrier_t *c)
{
    ep_ctx  *e = (ep_ctx *)self;
    py_node *n = e->node;
    if (!n->obj || !c || !c->data_ptr) return FSS_SEND_NO_RECEIVER;

    PyGILState_STATE gil = PyGILState_Ensure();
    int rc = FSS_SEND_NO_RECEIVER;
    PyObject *res = PyObject_CallMethod(n->obj, "receive", "Ky#",
                                        (unsigned long long)c->id,
                                        (const char *)c->data_ptr,
                                        (Py_ssize_t)c->data_size);
    if (res) {
        if (PyLong_Check(res))      rc = (int)PyLong_AsLong(res);
        else if (res == Py_None)    rc = FSS_SEND_OK;
        else                        rc = send_spec(n, res);   /* forward */
        Py_DECREF(res);
    } else {
        PyErr_Print();
    }
    PyGILState_Release(gil);
    return rc;
}

/* fss/sim: on Started, fire the model's start() and send each spec it yields.
 * (Other lifecycle codes are accepted and ignored.) */
static int sim_receive(void *self, fss_carrier_t *c)
{
    py_node *n = (py_node *)self;
    if (!n->obj || !c || !c->data_ptr || c->data_size < 4) return FSS_SEND_OK;
    uint32_t code;
    memcpy(&code, c->data_ptr, 4);
    if (code != SIM_STARTED || !n->has_start) return FSS_SEND_OK;

    PyGILState_STATE gil = PyGILState_Ensure();
    PyObject *seq = PyObject_CallMethod(n->obj, "start", NULL);
    if (seq) {
        PyObject *it = PyObject_GetIter(seq);
        if (it) {
            PyObject *spec;
            while ((spec = PyIter_Next(it)) != NULL) {
                send_spec(n, spec);
                Py_DECREF(spec);
            }
            Py_DECREF(it);
        }
        Py_DECREF(seq);
    }
    if (PyErr_Occurred()) PyErr_Print();
    PyGILState_Release(gil);
    return FSS_SEND_OK;
}

/* Add the model's directory (and any generated-constants dir) to sys.path
 * (GIL held). */
static void add_sys_path(void)
{
    PyObject *sys  = PyImport_ImportModule("sys");
    PyObject *path = sys ? PyObject_GetAttrString(sys, "path") : NULL;
    if (path) {
        const char *dirs[] = {
            FSS_PY_DIR,
#ifdef FSS_PY_GEN_DIR
            FSS_PY_GEN_DIR,   /* generated flat-carrier constants (tlm_flat.py, …) */
#endif
        };
        for (size_t i = 0; i < sizeof(dirs) / sizeof(dirs[0]); ++i) {
            PyObject *d = PyUnicode_FromString(dirs[i]);
            PyList_Append(path, d);
            Py_DECREF(d);
        }
    }
    Py_XDECREF(path);
    Py_XDECREF(sys);
}

/* Read the model's endpoint declaration into the node (default can_rx/in). */
static void load_endpoints(py_node *n)
{
    n->n_eps = 0;
    PyObject *eps = PyObject_HasAttrString(n->obj, "endpoints")
                        ? PyObject_CallMethod(n->obj, "endpoints", NULL) : NULL;
    if (eps && PySequence_Check(eps)) {
        Py_ssize_t k = PySequence_Size(eps);
        for (Py_ssize_t i = 0; i < k && n->n_eps < MAX_EP; ++i) {
            PyObject *pair = PySequence_GetItem(eps, i);
            const char *nm = NULL, *dir = NULL;
            if (pair && PyTuple_Check(pair) && PyTuple_Size(pair) == 2) {
                nm  = PyUnicode_AsUTF8(PyTuple_GetItem(pair, 0));
                dir = PyUnicode_AsUTF8(PyTuple_GetItem(pair, 1));
            }
            if (nm && dir) {
                int idx = n->n_eps++;
                strncpy(n->names[idx], nm, EP_NAME_CAP - 1);
                n->is_out[idx] = (strcmp(dir, "out") == 0);
            }
            Py_XDECREF(pair);
        }
    } else {
        /* Default: a single inbound "can_rx" (the original device contract). */
        strncpy(n->names[0], "can_rx", EP_NAME_CAP - 1);
        n->is_out[0] = 0;
        n->n_eps = 1;
    }
    Py_XDECREF(eps);
    if (PyErr_Occurred()) PyErr_Clear();
}

FSS_EXPORT fss_node_t *fss_create(fss_transport_t *transport, const char *name)
{
    (void)transport;
    py_node *n = (py_node *)calloc(1, sizeof(py_node));
    if (!n) return NULL;

    /* The interpreter is process-global: the first loader initialises it and
     * releases the GIL; later loaders just add their module dir under the GIL. */
    if (!Py_IsInitialized()) {
        Py_Initialize();          /* acquires the GIL on this thread */
        add_sys_path();
        PyEval_SaveThread();      /* release the GIL for other threads */
    } else {
        PyGILState_STATE g = PyGILState_Ensure();
        add_sys_path();
        PyGILState_Release(g);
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
    n->obj       = obj;
    n->has_start = PyObject_HasAttrString(obj, "start");
    load_endpoints(n);
    PyGILState_Release(gil);

    /* Wire the C endpoints: inbound endpoints dispatch to py_receive; outbound
     * endpoints carry no receive (the transport installs send at bind). */
    for (int i = 0; i < n->n_eps; ++i) {
        n->ctx[i].node = n;
        n->ctx[i].idx  = i;
        n->eps[i].self    = &n->ctx[i];
        n->eps[i].receive = n->is_out[i] ? NULL : py_receive;
    }
    n->sim.self    = n;
    n->sim.receive = sim_receive;
    return (fss_node_t *)n;
}

FSS_EXPORT fss_endpoint_t *fss_get_endpoint(fss_node_t *node, const char *endpoint_name)
{
    py_node *n = (py_node *)node;
    if (strcmp(endpoint_name, "fss/sim") == 0) return &n->sim;
    for (int i = 0; i < n->n_eps; ++i)
        if (strcmp(n->names[i], endpoint_name) == 0) return &n->eps[i];
    return NULL;
}

FSS_EXPORT void fss_destroy(fss_node_t *node)
{
    py_node *n = (py_node *)node;
    if (n->obj) {
        PyGILState_STATE gil = PyGILState_Ensure();
        if (PyObject_HasAttrString(n->obj, "report")) {
            PyObject *res = PyObject_CallMethod(n->obj, "report", NULL);
            if (res) Py_DECREF(res); else PyErr_Clear();
        }
        Py_DECREF(n->obj);
        PyGILState_Release(gil);
    }
    free(n);
    /* Intentionally NOT Py_Finalize: other instances may share the interpreter,
     * and finalize/fork interplay is fragile.  Process exit reclaims it. */
}
