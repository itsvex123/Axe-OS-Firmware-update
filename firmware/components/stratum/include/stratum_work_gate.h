#ifndef STRATUM_WORK_GATE_H
#define STRATUM_WORK_GATE_H

#include <stdbool.h>
#include <stdint.h>

// Absolute deadline: control traffic alone must not keep a workless login alive.
#define STRATUM_FIRST_WORK_TIMEOUT_US INT64_C(30000000)

typedef struct {
    int64_t deadline_us;
    bool authorized;
    bool work_queued;
} stratum_work_gate_t;

static inline stratum_work_gate_t stratum_work_gate_start(int64_t now_us, bool authorized)
{
    return (stratum_work_gate_t){.deadline_us = now_us + STRATUM_FIRST_WORK_TIMEOUT_US,
                                .authorized = authorized};
}

static inline bool stratum_work_gate_qualify(stratum_work_gate_t *gate)
{
    if (!gate->deadline_us || !gate->authorized || !gate->work_queued) return false;
    gate->deadline_us = 0;
    return true; // Notify the coordinator only once per working session.
}

// A single immediate reconnect is allowed only after usable work, when
// Wi-Fi is still up. Short-lived flapping connections cannot skip backoff
// repeatedly. Keep the original retry budget and fresh connection generation.
static inline bool stratum_fast_retry(bool qualified, unsigned failures,
                                      bool connected, int64_t now_us,
                                      int64_t *next_fast_us)
{
    if (!qualified || failures != 1 || !connected || now_us < 0 ||
        now_us < *next_fast_us || now_us > INT64_MAX - INT64_C(60000000))
        return false;
    *next_fast_us = now_us + INT64_C(60000000);
    return true;
}

#endif
