#pragma once

#include <stdbool.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

typedef struct GlobalState GlobalState;

typedef struct {
    GlobalState *state;
    TaskHandle_t coordinator;
    bool use_fallback;
} stratum_probe_args_t;

// A standby keeps all socket, parser, and work state private until it has
// reported readiness and received 1=adopt or 0=discard from the coordinator.
void stratum_v1_probe_task(void *pvParameters);
