#ifndef FRESH_WORK_H
#define FRESH_WORK_H
#include <stdint.h>
/* One owner per window. Handoff timing, not confirmed ASIC receipt.
 * No allocation, locks, sorting, flash writes or new task. */
typedef struct {
    uint64_t total_us, max_us, coalesced;
    uint32_t count;
    uint32_t buckets[64];
} fresh_work_stats;
static inline void fresh_work_record(fresh_work_stats *s, int64_t received, int64_t now)
{
    if (received <= 0 || now < received || s->count == UINT32_MAX) return;
    uint64_t elapsed = (uint64_t)(now - received);
    if (UINT64_MAX - s->total_us < elapsed) return;
    s->total_us += elapsed;
    if (elapsed > s->max_us) s->max_us = elapsed;
    s->count++;
    // 125 us bins through 7.875 ms; overflow retains the true maximum.
    unsigned bin = elapsed > 7875 ? 63 : elapsed ? (unsigned)((elapsed - 1) / 125) : 0;
    s->buckets[bin]++;
}
static inline uint64_t fresh_work_percentile_upper_us(const fresh_work_stats *s, unsigned percent)
{
    if (!s->count || !percent || percent > 100) return 0;
    uint64_t rank = ((uint64_t)s->count * percent + 99) / 100;
    uint64_t seen = 0;
    for (unsigned i = 0; i < 64; i++) {
        seen += s->buckets[i];
        if (seen >= rank) {
            uint64_t hi = i == 63 ? s->max_us : (i + 1) * 125u;
            return hi < s->max_us ? hi : s->max_us;
        }
    }
    return s->max_us;
}
#endif
