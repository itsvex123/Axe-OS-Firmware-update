#ifndef FRESH_WORK_H
#define FRESH_WORK_H
#include <stdint.h>
/* Owned by create_jobs_task only. Handoff timing, not confirmed ASIC receipt.
 * No allocation, locks, sorting, flash writes or new task. */
typedef struct {
    uint64_t total_us, max_us, coalesced;
    uint32_t count;
    uint32_t buckets[32];
} fresh_work_stats;
static inline void fresh_work_record(fresh_work_stats *s, int64_t received, int64_t now)
{
    if (received <= 0 || now < received || s->count == UINT32_MAX) return;
    uint64_t elapsed = (uint64_t)(now - received);
    if (UINT64_MAX - s->total_us < elapsed) return;
    s->total_us += elapsed;
    if (elapsed > s->max_us) s->max_us = elapsed;
    s->count++;
    // Power-of-two microsecond bins. Zero shares the <=1 us bin; overflow
    // is saturated into the last bin and reported with the observed maximum.
    unsigned bin = elapsed <= 1 ? 0 : elapsed > (UINT64_C(1) << 31)
        ? 31 : 32u - (unsigned)__builtin_clz((uint32_t)(elapsed - 1));
    s->buckets[bin]++;
}
static inline uint64_t fresh_work_percentile_upper_us(const fresh_work_stats *s, unsigned percent)
{
    if (!s->count || !percent || percent > 100) return 0;
    uint64_t rank = ((uint64_t)s->count * percent + 99) / 100;
    uint64_t seen = 0;
    for (unsigned i = 0; i < 32; i++) {
        seen += s->buckets[i];
        if (seen >= rank) {
            uint64_t hi = i == 31 ? s->max_us : UINT64_C(1) << i;
            return hi < s->max_us ? hi : s->max_us;
        }
    }
    return s->max_us;
}
#endif
