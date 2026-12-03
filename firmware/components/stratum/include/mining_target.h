#pragma once
#include <stdbool.h>
#include <stdint.h>
bool mining_target_from_difficulty(double difficulty, uint8_t target[32]);
bool mining_target_from_compact(uint32_t compact, uint8_t target[32]);
bool mining_hash_meets_target(const uint8_t hash[32], const uint8_t target[32]);
bool mining_extranonce_advance(uint64_t *value, unsigned width);
