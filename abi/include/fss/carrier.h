/*
 * This file is part of fss
 * Copyright (c) Qualcomm Innovation Center, Inc. All Rights Reserved.
 * Author: Mark Burton
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */

/*
 * fss/carrier.h — the FSS carrier: data envelope passed between
 * endpoints (fss/endpoint.h) by a transport (fss/transport_abi.h).
 *
 * Strict ABI, header-only.  `data_ptr` and `meta_ptr` carry pointers
 * in-memory and offsets on the wire — same byte layout, two
 * interpretations.
 */
#ifndef FSS_CARRIER_H
#define FSS_CARRIER_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct fss_carrier {
    uint64_t  id;
    void     *data_ptr;
    uint64_t  data_size;
    void     *meta_ptr;
    uint64_t  meta_size;
} fss_carrier_t;

#ifdef __cplusplus
}
#endif
#endif
