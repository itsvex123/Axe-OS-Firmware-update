#pragma once
#include <stdbool.h>
#include <stdint.h>
#include <math.h>
typedef struct { int64_t invalid_since_us; bool failed; } sensor_health;
static inline bool sensor_health_update(sensor_health *health, bool active, bool valid, int64_t now_us)
{
    if (!active || valid) { health->failed = false; health->invalid_since_us = 0; return false; }
    if (!health->failed) { health->failed = true; health->invalid_since_us = now_us; }
    return now_us - health->invalid_since_us >= INT64_C(2000000);
}
static inline bool sensor_temperature_valid(float value) { return isfinite(value) && value >= 0.0f && value <= 150.0f; }

// A read error, open diode or corrupt word cannot prove that cooling finished.
// Boards with ASIC diodes cannot measure junction temperature with ASIC power off.
static inline bool thermal_cooling_sample_valid(bool vr_required, float vr, bool chip_required, float chip)
{
    return (!vr_required || sensor_temperature_valid(vr)) &&
           (!chip_required || sensor_temperature_valid(chip));
}

static inline bool thermal_cooling_sample_safe(bool vr_required, float vr, bool chip_required, float chip,
                                               float vr_limit, float chip_limit)
{
    return thermal_cooling_sample_valid(vr_required, vr, chip_required, chip) &&
           (!vr_required || vr <= vr_limit) && (!chip_required || chip <= chip_limit);
}
