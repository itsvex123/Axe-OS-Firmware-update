#pragma once
#include <stdbool.h>
#include <stdint.h>
// SV2 validity bounds are inclusive. Zero means no independent time source yet.
static inline bool sv2_certificate_valid(uint16_t version, uint32_t from,
                                         uint32_t until, uint64_t now)
{
    return version == 0 && from <= until && now != 0 && now >= from && now <= until;
}
