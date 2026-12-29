/* WN_SF64: a 64-bit load of two 32-bit halves just stored, from the variables (tools/par/sforward.py) */
#ifndef WN_RT_SF_H
#define WN_RT_SF_H
#include <stdint.h>
#ifdef WN_SF_CHECK
#include <stdio.h>
#include <string.h>
static inline uint64_t wn_sf_check(uint64_t a, uint64_t v, int line) {
    static __thread unsigned long n, bad;
    uint64_t m; memcpy(&m, (const void *)(uintptr_t)a, 8);
    if (m != v && bad++ < 20) fprintf(stderr, "[sf] line %d: %llx, in memory %llx\n", line, (unsigned long long)v, (unsigned long long)m);
    if (++n % 100000000 == 0) fprintf(stderr, "[sf] %lu loads compared, %lu differ\n", n, bad);
    return m;
}
#define WN_SF64(a, lo, hi) wn_sf_check(a, (uint64_t)(lo) | (uint64_t)(hi) << 32, __LINE__)
#else
#define WN_SF64(a, lo, hi) ((uint64_t)(lo) | (uint64_t)(hi) << 32)
#endif
#endif
