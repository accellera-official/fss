/*
 * bench_common.h — shared timing + reporting helpers for FSS benchmarks.
 */

#ifndef FSS_BENCH_COMMON_H
#define FSS_BENCH_COMMON_H

#include <stdint.h>
#include <stdio.h>
#include <time.h>

static inline uint64_t
now_ns(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000000000ULL + (uint64_t)ts.tv_nsec;
}

static inline void
report(const char *label, uint64_t iterations, uint64_t elapsed_ns)
{
    double per_call_ns = (double)elapsed_ns / (double)iterations;
    double per_sec     = 1e9 / per_call_ns;
    printf("%-30s  %10llu iters  %12llu ns  %10.1f ns/call  %12.1f calls/s\n",
           label,
           (unsigned long long)iterations,
           (unsigned long long)elapsed_ns,
           per_call_ns,
           per_sec);
}

#endif
