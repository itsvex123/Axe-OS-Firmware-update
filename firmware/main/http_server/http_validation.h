#pragma once
#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>
#include <string.h>
#include <math.h>
static inline int http_pool_index(const char *path, unsigned max) {
    const char *p = path ? strrchr(path,'/') : NULL;
    if (!p || !*++p || !max) return -1;
    unsigned value=0;
    for (; *p; ++p) {
        if (*p<'0' || *p>'9') return -1;
        unsigned digit=(unsigned)(*p-'0');
        if (digit>=max || value>(max-1-digit)/10) return -1;
        value=value*10+digit;
    }
    return (int)value;
}
static inline bool http_private_ipv4(uint32_t host) {
    return (host & UINT32_C(0xff000000)) == UINT32_C(0x0a000000) ||
           (host & UINT32_C(0xfff00000)) == UINT32_C(0xac100000) ||
           (host & UINT32_C(0xffff0000)) == UINT32_C(0xc0a80000);
}
// Align the REST boundary with the power supervisor's permitted envelope.
// The supervisor/regulator still enforces board-specific physical constraints.
static inline bool http_asic_frequency_valid(double mhz) {
    return isfinite(mhz) && mhz >= 50.0 && mhz <= 800.0;
}
static inline bool http_asic_voltage_valid(double mv) {
    return isfinite(mv) && mv >= 700.0 && mv <= 1600.0 && mv == (uint16_t)mv;
}
