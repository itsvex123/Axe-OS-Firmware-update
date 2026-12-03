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
