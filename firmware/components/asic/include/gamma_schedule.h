#pragma once
#include <stdint.h>
#include <math.h>

// Single-chip BM1370: 128 big cores, up to 16 small cores per big core.
// The earlier driver uses a 2*134 HCN overrun margin. Preserve this and
// calculate from actual PLL, not the requested setting. Upstream PR #2093
// and #2113 derive expiry from programmed HCN (80ns/unit).
static inline uint32_t gamma601_hcn(float actual_mhz)
{
    if (!isfinite(actual_mhz) || actual_mhz <= 0.0f) return 0;
    double hcn = 4294967296.0 / 128.0 * 12.5 / (double)actual_mhz - 268.0;
    return hcn >= 1.0 && hcn <= UINT32_MAX ? (uint32_t)hcn : 0;
}

static inline unsigned gamma601_job_timeout_ms(float actual_mhz, uint32_t mask, unsigned legacy_ms)
{
    const uint32_t hcn = gamma601_hcn(actual_mhz);
    if (!hcn || !legacy_ms) return legacy_ms;
    // 16 encoded hardware mask bits at version bits 13..28.
    unsigned bits = __builtin_popcount(mask & UINT32_C(0x1fffe000));
    unsigned versions = 1u << bits;
    double serial_versions = versions < 16u ? 1.0 : versions / 16.0;
    double interval = 0.95 * serial_versions * ((double)hcn / 12500.0);
    // Never lengthen an established cadence. A minimum millisecond prevents
    // a spin loop if the input is unusual.
    if (interval >= (double)legacy_ms) return legacy_ms;
    return interval < 1.0 ? 1u : (unsigned)interval;
}
