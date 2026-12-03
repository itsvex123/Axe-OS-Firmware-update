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

    uint8_t silent = 0;
    for (unsigned i = 0; i < 4; i++) {
        // Old/missing register values cannot establish a dead silicon domain.
        if (!v->domain_time_us[i] || v->domain_time_us[i] > now ||
            now - v->domain_time_us[i] > 5000000ULL ||
            !isfinite(v->domain_ghs[i]) || v->domain_ghs[i] < 0) {
            s->suspect_mask = 0;
            return HEALTH_STALE;
        }
        if (v->domain_ghs[i] == 0) silent |= (1u << i);
    }
    if (!silent || v->total_ghs >= 0.85f * v->expected_ghs) {
        s->suspect_mask = 0;
        return HEALTH_OK;
    }
    if (silent != s->suspect_mask) {
        s->suspect_mask = silent;
        s->suspect_since_us = now;
    }
    // Require the same domain(s) to be silent continuously for a full minute.
    if (now - s->suspect_since_us < 60000000ULL) return HEALTH_OK;
    return silent == 0x0f ? HEALTH_NO_HASHING : HEALTH_SILENT_DOMAIN;
}
