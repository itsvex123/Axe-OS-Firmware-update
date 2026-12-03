#pragma once

#include "stratum_v2_task.h"
#include "stratum_probe.h"

typedef stratum_probe_args_t stratum_v2_probe_args_t;

// Report readiness by notification, then wait for 1=adopt, 0=discard.
// The caller keeps the arguments alive until the readiness notification.
void stratum_v2_probe_task(void *pvParameters);
