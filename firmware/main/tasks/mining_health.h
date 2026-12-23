#pragma once
#include <stdbool.h>
#include <stdint.h>

// Diagnostic-only: this module has no access to power, clocks, NVS or pools.
typedef enum { HEALTH_WARMUP, HEALTH_OK, HEALTH_STALE, HEALTH_SILENT_DOMAIN, HEALTH_NO_HASHING, HEALTH_WEAK_DOMAIN } mining_health_status;
typedef struct {
    bool running;
    uint64_t active_since_us;
    uint64_t suspect_since_us;
    uint8_t suspect_mask;
    uint8_t silent_mask;
} mining_health_state;
typedef struct {
    bool eligible; // one BM1370, mining normally, at requested frequency
    float expected_ghs;
    float total_ghs;
    uint64_t total_time_us;
    float domain_ghs[4];
    uint64_t domain_time_us[4];
} mining_health_sample;
mining_health_status mining_health_update(mining_health_state *state,
                                          const mining_health_sample *sample,
                                          uint64_t now_us);
