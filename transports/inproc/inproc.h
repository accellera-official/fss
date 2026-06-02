/*
 * inproc.h — in-process FSS transport.
 *
 * One implementation of the informative fss_transport_t shape from
 * fss/transport_abi.h.  Loads an artefact via dlopen + dlsym, calls
 * its fss_create / fss_destroy / fss_get_endpoint entry points
 * (fss/artefact_abi.h), and dispatches send() by direct callback to
 * the bound peer's receive function.  Sibling slot for other
 * transports (zenoh, fmi-binary, ...).
 */
#ifndef FSS_INPROC_H
#define FSS_INPROC_H

#include "fss/transport_abi.h"

#ifdef __cplusplus
extern "C" {
#endif

fss_transport_t *fss_inproc_transport_create(const char *dll_path);
void              fss_inproc_transport_destroy(fss_transport_t *t);

#ifdef __cplusplus
}
#endif
#endif
