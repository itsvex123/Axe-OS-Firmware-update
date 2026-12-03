#include "mining.h"

uint32_t increment_bitmask(const uint32_t value, const uint32_t mask)
{
    // Carry through gaps, wrap only masked bits, preserve every other bit.
    return (value & ~mask) | (((value | ~mask) + 1u) & mask);
}
