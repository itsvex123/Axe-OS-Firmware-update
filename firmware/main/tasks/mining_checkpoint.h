#pragma once
#include <stdbool.h>
#include <stdint.h>

typedef struct {
    uint64_t value;
    uint64_t complement;
} retained_best_t;

// Two redundant monotonic slots preserve the previous record if a warm
// reset interrupts the next 64-bit store on a 32-bit ESP32-S3.
static inline uint64_t mining_best_slot(const retained_best_t *slot)
{
    return slot->complement == ~slot->value ? slot->value : 0;
}

static inline uint64_t mining_best_read(const retained_best_t slots[2])
{
    uint64_t a = mining_best_slot(&slots[0]), b = mining_best_slot(&slots[1]);
    return a > b ? a : b;
}

static inline void mining_best_note(retained_best_t slots[2], uint64_t best)
{
    uint64_t a = mining_best_slot(&slots[0]), b = mining_best_slot(&slots[1]);
    if (best <= a || best <= b) return;
    volatile retained_best_t *slot = &slots[a <= b ? 0 : 1];
    slot->value = best;
    slot->complement = ~best;
}

typedef struct {
    uint64_t uptime, hashes_hi, hashes_lo, best;
} mining_checkpoint_t;

static inline bool mining_hashes_after(const mining_checkpoint_t *a, const mining_checkpoint_t *b)
{
    return a->hashes_hi > b->hashes_hi ||
           (a->hashes_hi == b->hashes_hi && a->hashes_lo > b->hashes_lo);
}
