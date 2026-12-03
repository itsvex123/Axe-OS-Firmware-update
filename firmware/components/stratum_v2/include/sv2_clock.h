#pragma once
#include <stdint.h>
#include "esp_err.h"
esp_err_t sv2_clock_start(void);
// Zero until SNTP synchronization; never derived from pool-supplied ntime.
uint64_t sv2_clock_now(void);
