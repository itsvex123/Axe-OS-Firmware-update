#include "mining_target.h"
#include <string.h>
#include <math.h>
#include <float.h>
_Static_assert(sizeof(double) == 8 && DBL_MANT_DIG == 53, "IEEE binary64 required");
bool mining_hash_meets_target(const uint8_t hash[32], const uint8_t target[32])
{
    for (int i = 31; i >= 0; --i) if (hash[i] != target[i]) return hash[i] < target[i];
    return true;
}
// Exact floor((65535 << 208) / binary64 difficulty). The long-division
// remainder fits 54 bits; no compiler-specific 128-bit arithmetic is needed.
bool mining_target_from_difficulty(double difficulty, uint8_t target[32])
{
    memset(target, 0, 32);
    if (!isfinite(difficulty) || difficulty <= 0) return false;
    uint64_t bits; memcpy(&bits, &difficulty, sizeof(bits));
    unsigned exponent = (unsigned)((bits >> 52) & 2047);
    uint64_t denominator = bits & ((UINT64_C(1) << 52) - 1);
    int shift = -1074;
    if (exponent) { denominator |= UINT64_C(1) << 52; shift = (int)exponent - 1075; }
    int left = shift < 0 ? -shift : 0, right = shift > 0 ? shift : 0;
    uint64_t remainder = 0; bool overflow = false;
    for (int i = 223 + left; i >= 0; --i) {
        remainder = (remainder << 1) | (i >= 208 + left && i <= 223 + left);
        if (remainder >= denominator) {
            remainder -= denominator; int dest = i - right;
            if (dest >= 256) overflow = true;
            else if (dest >= 0) target[dest / 8] |= (uint8_t)(1u << (dest % 8));
        }
    }
    if (overflow) memset(target, 255, 32);
    return true;
}
bool mining_target_from_compact(uint32_t compact, uint8_t target[32])
{
    memset(target, 0, 32);
    unsigned size = compact >> 24; uint32_t word = compact & 0x007fffff;
    if (size <= 3) word >>= 8 * (3 - size);
    bool overflow = word && (size > 34 || (word > 0xff && size > 33) || (word > 0xffff && size > 32));
    if ((word && (compact & 0x00800000)) || overflow || !word) return false;
    unsigned offset = size <= 3 ? 0 : size - 3;
    for (unsigned i = 0; i < 3 && offset + i < 32; ++i) target[offset+i] = (uint8_t)(word >> (8*i));
    return true;
}
bool mining_extranonce_advance(uint64_t *value, unsigned width)
{
    if (!value || width > 32) return false;
    uint64_t maximum = width >= 8 ? UINT64_MAX : ((UINT64_C(1) << (width * 8)) - 1);
    if (*value >= maximum) return false;
    ++*value; return true;
}
