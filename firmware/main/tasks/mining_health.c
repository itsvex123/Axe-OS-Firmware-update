#include "mining_health.h"
#include <math.h>
#include <string.h>

mining_health_status mining_health_update(mining_health_state *s,
                                          const mining_health_sample *v,
                                          uint64_t now)
{
    if (!v->eligible || !isfinite(v->expected_ghs) || v->expected_ghs <= 0 ||
        !isfinite(v->total_ghs) || v->total_ghs < 0 ||
        (s->running && (now < s->active_since_us || (s->suspect_mask && now < s->suspect_since_us)))) {
        memset(s, 0, sizeof(*s));
        return HEALTH_WARMUP;
    }
    if (!s->running) {
        s->running = true;
        s->active_since_us = now;
    }
    if (now - s->active_since_us < 60000000ULL) return HEALTH_WARMUP;

    // A total from an old poll cannot corroborate domain health. Require all
    // fresh measurements and reject implausible totals (e.g. counter reset).
    if (!v->total_time_us || v->total_time_us > now ||
        now - v->total_time_us > 5000000ULL ||
        v->total_ghs > 1.5f * v->expected_ghs) {
        s->suspect_mask = s->silent_mask = 0;
        return HEALTH_STALE;
    }
    uint8_t silent = 0, weak = 0;
    float sum = 0;
    for (unsigned i = 0; i < 4; i++) {
        if (!v->domain_time_us[i] || v->domain_time_us[i] > now ||
            now - v->domain_time_us[i] > 5000000ULL ||
            !isfinite(v->domain_ghs[i]) || v->domain_ghs[i] < 0 ||
            v->domain_ghs[i] > 0.5f * v->expected_ghs) {
            s->suspect_mask = s->silent_mask = 0;
            return HEALTH_STALE;
        }
        sum += v->domain_ghs[i];
        if (v->domain_ghs[i] == 0) silent |= (1u << i);
        // Less than half of the nominal quarter-chip rate; totals must
        // independently confirm a real deficit. Diagnostic only.
        if (v->domain_ghs[i] < 0.125f * v->expected_ghs) weak |= (1u << i);
    }
    if (fabsf(sum - v->total_ghs) > 0.15f * v->expected_ghs) {
        s->suspect_mask = s->silent_mask = 0;
        return HEALTH_STALE;
    }
    if (!weak || v->total_ghs >= 0.85f * v->expected_ghs) {
        s->suspect_mask = s->silent_mask = 0;
        return HEALTH_OK;
    }
    if (weak != s->suspect_mask || silent != s->silent_mask) {
        s->suspect_mask = weak;
        s->silent_mask = silent;
        s->suspect_since_us = now;
    }
    if (now - s->suspect_since_us < 60000000ULL) return HEALTH_OK;
    if (silent == 0x0f) return HEALTH_NO_HASHING;
    return silent ? HEALTH_SILENT_DOMAIN : HEALTH_WEAK_DOMAIN;
}
