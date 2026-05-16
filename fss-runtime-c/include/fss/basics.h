/*
 * fss/basics.h — status codes and string helper for fss-community:basics.
 */

#ifndef FSS_BASICS_H
#define FSS_BASICS_H

#include <stdint.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

/* qname: "fss-community:basics/status" */
typedef enum fss_basics_status {
    FSS_BASICS_STATUS_OK            = 0,
    FSS_BASICS_STATUS_DECODE_ERROR  = 1,
    FSS_BASICS_STATUS_SLAVE_ERROR   = 2,
    FSS_BASICS_STATUS_TIMEOUT       = 3,
    FSS_BASICS_STATUS_CANCELLED     = 4,
    FSS_BASICS_STATUS_UNSUPPORTED   = 5,
    FSS_BASICS_STATUS_OTHER         = 6,
} fss_basics_status_t;

/* String form for human-readable output. */
static inline const char *
fss_basics_status_str(fss_basics_status_t v)
{
    switch (v) {
    case FSS_BASICS_STATUS_OK:           return "OK";
    case FSS_BASICS_STATUS_DECODE_ERROR: return "DECODE_ERROR";
    case FSS_BASICS_STATUS_SLAVE_ERROR:  return "SLAVE_ERROR";
    case FSS_BASICS_STATUS_TIMEOUT:      return "TIMEOUT";
    case FSS_BASICS_STATUS_CANCELLED:    return "CANCELLED";
    case FSS_BASICS_STATUS_UNSUPPORTED:  return "UNSUPPORTED";
    default:                             return "OTHER";
    }
}

#ifdef __cplusplus
}
#endif
#endif
