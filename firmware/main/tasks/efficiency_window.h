#pragma once
#include <stdbool.h>
#include <stdint.h>
#include <math.h>

// Pure diagnostic, no setting changes. Integrate only consecutive valid
// samples on the same PLL and requested voltage. Do not infer wall power.
typedef struct {
    uint64_t last_ms;
    uint64_t covered_ms;
    double valid_gigahashes;
    double board_joules;
    float pll_mhz;
    uint16_t requested_mv;
    bool has_previous;
} efficiency_window;

static inline void efficiency_sample(efficiency_window *w, uint64_t now_ms,
    bool usable, float ghs, float error_pct, float watts, float pll_mhz, uint16_t requested_mv)
{
    if (!usable || !isfinite(ghs) || ghs <= 0 ||
        !isfinite(error_pct) || error_pct < 0 || error_pct >= 100 ||
        !isfinite(watts) || watts <= 0 || !isfinite(pll_mhz) || pll_mhz <= 0 ||
        !requested_mv) {
        w->has_previous = false;
        return;
    }
    // Never combine profiles, clock reversals or samples spanning data gaps.
    if (w->pll_mhz != pll_mhz || w->requested_mv != requested_mv ||
        (w->has_previous && now_ms <= w->last_ms)) {
        *w = (efficiency_window){0};
    }
    w->pll_mhz = pll_mhz;
    w->requested_mv = requested_mv;
    if (w->has_previous && now_ms - w->last_ms <= 2500) {
        uint64_t ms = now_ms - w->last_ms;
        double seconds = (double)ms / 1000.0;
        w->valid_gigahashes += seconds * ghs * (1.0 - error_pct / 100.0);
        w->board_joules += seconds * watts;
        w->covered_ms += ms;
    }
    w->has_previous = true;
    w->last_ms = now_ms;
}

static inline bool efficiency_result(const efficiency_window *w,
    uint64_t elapsed_ms, double *valid_ghs, double *board_j_per_th)
{
    // Require at least 90% coverage of the reporting window. The ratio is
    // accumulated energy divided by estimated valid work, not a mean of ratios.
    if (!elapsed_ms || !w->covered_ms || w->covered_ms > elapsed_ms ||
        (double)w->covered_ms / elapsed_ms < .90 ||
        !isfinite(w->board_joules) || !(w->board_joules > 0) ||
        !isfinite(w->valid_gigahashes) || !(w->valid_gigahashes > 0)) return false;
    *valid_ghs = w->valid_gigahashes * 1000.0 / w->covered_ms;
    *board_j_per_th = w->board_joules * 1000.0 / w->valid_gigahashes;
    return true;
}
