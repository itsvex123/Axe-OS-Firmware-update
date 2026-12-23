#include "esp_log.h"
#include "esp_timer.h"
#include "esp_event.h"
#include "esp_netif.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"
#include "esp_heap_caps.h"

#include "global_state.h"
#include "protocol_coordinator.h"
#include "stratum_v1_task.h"
#include "stratum_v2_task.h"
#include "stratum_v2_probe.h"
#include "connect.h"
#include "system.h"
#include "share_sender.h"

#include <string.h>
#include <stdatomic.h>

// Internal coordinator states
typedef enum {
    COORD_STATE_IDLE = 0,
    COORD_STATE_RUNNING_PRIMARY,
    COORD_STATE_RUNNING_FALLBACK,
    // Entered when consecutive pool failures hit the configured threshold.
    // No protocol task is running; the coordinator probes pools periodically
    // and resumes mining as soon as one is reachable. While in this state,
    // pools_unavailable is true so power management cuts ASIC power.
    COORD_STATE_PAUSED,
} coordinator_state_t;

// Internal event types
typedef enum {
    COORD_EVENT_PROTOCOL_FAILED = 0,
    COORD_EVENT_PROTOCOL_SUCCESS,
    COORD_EVENT_V1_TASK_EXITED,
    COORD_EVENT_V2_TASK_EXITED,
    COORD_EVENT_IP_READY,
} coordinator_event_t;

#define HEARTBEAT_INTERVAL_MS 60000
#define INITIAL_HEARTBEAT_DELAY_MS 10000
// While paused (all pools unreachable), probe again on this cadence.
#define RECOVERY_PROBE_INTERVAL_MS 30000
#define INITIAL_RECOVERY_PROBE_MS 3000

static const char *TAG = "protocol_coordinator";

static GlobalState *s_global_state = NULL;
static coordinator_state_t s_state = COORD_STATE_IDLE;
static QueueHandle_t s_event_queue = NULL;
static _Atomic uint32_t s_v1_should_shutdown;
static _Atomic uint32_t s_v2_should_shutdown;
// Only a paused coordinator needs this edge; bursts of IP events cannot fill
// the queue ahead of protocol lifecycle events.
static _Atomic bool s_recovery_armed;

static void on_station_ip(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    (void)arg; (void)base;
    if (!atomic_load(&s_recovery_armed)) return;
    if (id == IP_EVENT_GOT_IP6) {
        const ip_event_got_ip6_t *ip = data;
        if (!ip || ip->esp_netif != esp_netif_get_handle_from_ifkey("WIFI_STA_DEF")) return;
        esp_ip6_addr_type_t type = esp_netif_ip6_get_addr_type(&ip->ip6_info.ip);
        if (type != ESP_IP6_ADDR_IS_GLOBAL && type != ESP_IP6_ADDR_IS_UNIQUE_LOCAL) return;
    } else if (id != IP_EVENT_STA_GOT_IP) return;
    if (!atomic_exchange(&s_recovery_armed, false)) return;
    coordinator_event_t event = COORD_EVENT_IP_READY;
    if (xQueueSend(s_event_queue, &event, 0) != pdTRUE) atomic_store(&s_recovery_armed, true);
}

// Protocol tracking
static stratum_protocol_t s_primary_protocol;
static stratum_protocol_t s_fallback_protocol;
static stratum_protocol_t s_running_protocol;
static bool s_heartbeat_enabled = false;

// Primary pool info (saved at startup for heartbeat probing)
static const char *s_primary_url = NULL;
static uint16_t s_primary_port = 0;

// Number of consecutive pools (primary and/or fallback) that have exhausted
// their retry budget without a successful setup. When this reaches
// pool_failure_threshold(), we enter COORD_STATE_PAUSED and set
// pools_unavailable so power management cuts ASIC power.
// Reset on COORD_EVENT_PROTOCOL_SUCCESS.
static int s_consecutive_pool_failures = 0;

void protocol_coordinator_init(GlobalState *gs)
{
    s_global_state = gs;
    s_event_queue = xQueueCreate(8, sizeof(coordinator_event_t));
    if (s_event_queue &&
        esp_event_handler_register(IP_EVENT, ESP_EVENT_ANY_ID, on_station_ip, NULL) != ESP_OK)
        ESP_LOGW(TAG, "IP recovery notification unavailable; retaining timed pool recovery");
    s_v1_should_shutdown = false;
    s_v2_should_shutdown = false;
    s_heartbeat_enabled = false;
    s_consecutive_pool_failures = 0;
}

void protocol_coordinator_notify_failure(void)
{
    coordinator_event_t evt = COORD_EVENT_PROTOCOL_FAILED;
    if (s_event_queue) {
        xQueueSend(s_event_queue, &evt, 0);
    }
}

void protocol_coordinator_notify_success(void)
{
    coordinator_event_t evt = COORD_EVENT_PROTOCOL_SUCCESS;
    if (s_event_queue) {
        xQueueSend(s_event_queue, &evt, 0);
    }
}

bool protocol_coordinator_v1_should_shutdown(void)
{
    return s_v1_should_shutdown;
}

void protocol_coordinator_v1_exited(void)
{
    coordinator_event_t evt = COORD_EVENT_V1_TASK_EXITED;
    if (s_event_queue) {
        xQueueSend(s_event_queue, &evt, 0);
    }
}

bool protocol_coordinator_v2_should_shutdown(void)
{
    return s_v2_should_shutdown;
}

void protocol_coordinator_v2_exited(void)
{
    coordinator_event_t evt = COORD_EVENT_V2_TASK_EXITED;
    if (s_event_queue) {
        xQueueSend(s_event_queue, &evt, 0);
    }
}

static void reset_share_stats(GlobalState *gs)
{
    for (int i = 0; i < gs->SYSTEM_MODULE.rejected_reason_stats_count; i++) {
        gs->SYSTEM_MODULE.rejected_reason_stats[i].count = 0;
        gs->SYSTEM_MODULE.rejected_reason_stats[i].message[0] = '\0';
    }
    gs->SYSTEM_MODULE.rejected_reason_stats_count = 0;
    gs->SYSTEM_MODULE.shares_accepted = 0;
    gs->SYSTEM_MODULE.shares_rejected = 0;
    gs->SYSTEM_MODULE.shares_pending = 0;
    gs->SYSTEM_MODULE.response_time = 0;
    gs->SYSTEM_MODULE.response_share_batch = 0;
    gs->SYSTEM_MODULE.work_received = 0;
}

static bool has_fallback_pool(GlobalState *gs)
{
    uint16_t sec_idx = gs->SYSTEM_MODULE.secondary_pool_index;
    return (gs->SYSTEM_MODULE.pools[sec_idx].url != NULL &&
            gs->SYSTEM_MODULE.pools[sec_idx].url[0] != '\0');
}

// Start the V1 stratum task (for primary V1 or fallback)
static void start_v1_task(GlobalState *gs)
{
    s_v1_should_shutdown = false;
    if (xTaskCreateWithCaps(stratum_v1_task, "stratum v1", 8192, (void *)gs, 5, NULL, MALLOC_CAP_SPIRAM) != pdPASS) {
        ESP_LOGE(TAG, "Failed to create V1 stratum task");
        protocol_coordinator_notify_failure();
    }
}

// Start the V2 stratum task
static void start_v2_task(GlobalState *gs)
{
    s_v2_should_shutdown = false;
    if (xTaskCreateWithCaps(stratum_v2_task, "stratum v2", 12288, (void *)gs, 5, NULL, MALLOC_CAP_SPIRAM) != pdPASS) {
        ESP_LOGE(TAG, "Failed to create V2 stratum task");
        protocol_coordinator_notify_failure();
    }
}

// Start a task for the given protocol
static void start_protocol_task(GlobalState *gs, stratum_protocol_t protocol)
{
    if (protocol == STRATUM_PROTOCOL_V2) {
        start_v2_task(gs);
    } else {
        start_v1_task(gs);
    }
}

// Tell the V1 task to shut down and wait for it to exit.
// Only closes the transport socket to unblock V1's recv — does NOT destroy it.
// The V1 task handles its own full cleanup (destroy, queue clear) on exit.
static bool stop_v1_task(GlobalState *gs)
{
    s_v1_should_shutdown = true;

    // Close transport to unblock V1's blocked recv()
    stratum_v1_transport_guard_interrupt(&gs->v1_transport_guard);

    coordinator_event_t evt;
    for (int i = 0; i < 100; i++) {
        if (xQueueReceive(s_event_queue, &evt, pdMS_TO_TICKS(100)) == pdTRUE) {
            if (evt == COORD_EVENT_V1_TASK_EXITED || evt == COORD_EVENT_PROTOCOL_FAILED) {
                ESP_LOGI(TAG, "V1 task exited cleanly");
                return true;
            }
        }
    }
    ESP_LOGW(TAG, "V1 task did not exit within timeout");
    return false;
}

// Tell the V2 task to shut down and wait for it to exit.
// Only closes the transport socket to unblock V2's recv — does NOT destroy it.
// The V2 task handles its own full cleanup (destroy, noise ctx, queue clear) on exit.
static bool stop_v2_task(GlobalState *gs)
{
    s_v2_should_shutdown = true;

    // Close transport to unblock V2's blocked recv()
    stratum_v1_transport_guard_interrupt(&gs->v2_transport_guard);

    coordinator_event_t evt;
    for (int i = 0; i < 100; i++) {
        if (xQueueReceive(s_event_queue, &evt, pdMS_TO_TICKS(100)) == pdTRUE) {
            if (evt == COORD_EVENT_V2_TASK_EXITED || evt == COORD_EVENT_PROTOCOL_FAILED) {
                ESP_LOGI(TAG, "V2 task exited cleanly");
                return true;
            }
        }
    }
    ESP_LOGW(TAG, "V2 task did not exit within timeout");
    return false;
}

// Stop the currently running protocol task
static bool stop_running_task(GlobalState *gs)
{
    if (s_running_protocol == STRATUM_PROTOCOL_V2) {
        return stop_v2_task(gs);
    } else {
        return stop_v1_task(gs);
    }
}

// Prepare on the new receiver's stack while the fallback is still working.
// A successful receiver cannot claim the live guard until we activate it.
static bool qualify_pool(GlobalState *gs, bool use_fallback, TaskHandle_t *standby)
{
    *standby = NULL;
    uint16_t idx = use_fallback ? gs->SYSTEM_MODULE.secondary_pool_index : gs->SYSTEM_MODULE.primary_pool_index;
    const PoolConfig *pool = &gs->SYSTEM_MODULE.pools[idx];
    bool sv2 = pool->protocol == STRATUM_PROTOCOL_V2;
    stratum_v2_probe_args_t args = {.state = gs, .use_fallback = use_fallback,
                                   .coordinator = xTaskGetCurrentTaskHandle()};
    if (xTaskCreateWithCaps(sv2 ? stratum_v2_probe_task : stratum_v1_probe_task,
                            sv2 ? "stratum v2" : "stratum v1", sv2 ? 12288 : 8192,
                            &args, 5, standby, MALLOC_CAP_SPIRAM) != pdPASS) {
        ESP_LOGW(TAG, "Could not reserve the pool receiver; leaving the pool unchanged");
        return false;
    }
    uint32_t ready;
    if (xTaskNotifyWait(0, 0, &ready, portMAX_DELAY) == pdTRUE && ready) return true;
    *standby = NULL;
    return false;
}

static void start_qualified_pool(stratum_protocol_t protocol, TaskHandle_t standby)
{
    if (protocol == STRATUM_PROTOCOL_V2) s_v2_should_shutdown = false;
    else s_v1_should_shutdown = false;
    xTaskNotify(standby, 1, eSetValueWithOverwrite);
}

// Switch from primary to fallback pool.
// The failed task has already exited (it sent PROTOCOL_FAILED then deleted itself).
static void switch_to_fallback(GlobalState *gs)
{
    queue_clear(&gs->stratum_queue);
    reset_share_stats(gs);

    gs->SYSTEM_MODULE.is_using_fallback = true;
    gs->stratum_protocol = s_fallback_protocol;
    s_running_protocol = s_fallback_protocol;
    s_state = COORD_STATE_RUNNING_FALLBACK;

    ESP_LOGI(TAG, "Switching to fallback pool (%s)",
             s_fallback_protocol == STRATUM_PROTOCOL_V2 ? STRATUM_V2 : STRATUM_V1);

    start_protocol_task(gs, s_fallback_protocol);

    // Only enable heartbeat if this was an automatic failover (not user choice)
    s_heartbeat_enabled = !gs->SYSTEM_MODULE.use_fallback_stratum;
}

// Switch from fallback back to primary pool.
// Must stop the running fallback task first.
static void switch_to_primary(GlobalState *gs, TaskHandle_t standby)
{
    ESP_LOGI(TAG, "Primary pool delivered usable work; restoring it.");

    if (!stop_running_task(gs)) {
        if (standby) xTaskNotify(standby, 0, eSetValueWithOverwrite);
        gs->SYSTEM_MODULE.hardware_fault = true;
        snprintf(gs->SYSTEM_MODULE.hardware_fault_msg, sizeof(gs->SYSTEM_MODULE.hardware_fault_msg), "Pool task shutdown timed out; reboot required");
        s_heartbeat_enabled = false; return;
    }

    queue_clear(&gs->stratum_queue);
    reset_share_stats(gs);

    gs->SYSTEM_MODULE.is_using_fallback = false;
    gs->stratum_protocol = s_primary_protocol;
    s_running_protocol = s_primary_protocol;
    s_state = COORD_STATE_RUNNING_PRIMARY;

    start_qualified_pool(s_primary_protocol, standby);

    s_heartbeat_enabled = false;
}

// The coordinator waits for this probe. The current pool task keeps running.
static void do_heartbeat_probe(GlobalState *gs)
{
    // Never auto-switch back if user explicitly chose fallback
    if (gs->SYSTEM_MODULE.use_fallback_stratum) {
        s_heartbeat_enabled = false;
        return;
    }

    if (!wifi_is_connected()) {
        return;
    }

    ESP_LOGD(TAG, "Heartbeat: probing primary pool %s:%d", s_primary_url, s_primary_port);

    TaskHandle_t standby;
    if (!qualify_pool(gs, false, &standby)) {
        ESP_LOGD(TAG, "Primary pool has not qualified yet");
        return;
    }
    if (gs->SYSTEM_MODULE.use_fallback_stratum || !wifi_is_connected() ||
        !share_sender_try_handoff(gs, s_running_protocol == STRATUM_PROTOCOL_V2)) {
        if (standby) xTaskNotify(standby, 0, eSetValueWithOverwrite);
        return;
    }
    switch_to_primary(gs, standby);
}

// Number of consecutive pool failures that triggers entering the paused state.
// With both primary and fallback configured we tolerate one failure per pool;
// with only one pool configured we pause on its first exhaustion.
static int pool_failure_threshold(GlobalState *gs)
{
    return has_fallback_pool(gs) ? 2 : 1;
}

// All configured pools have exhausted retries. Set pools_unavailable so power
// management cuts ASIC power, and park the coordinator until a probe succeeds.
static void enter_paused_state(GlobalState *gs)
{
    s_state = COORD_STATE_PAUSED;
    atomic_store(&s_recovery_armed, true);
    gs->SYSTEM_MODULE.pools_unavailable = true;
    s_heartbeat_enabled = false;
    ESP_LOGW(TAG, "All configured pools unreachable, pausing mining to conserve power.");
}

// Resume mining on the given pool after a successful recovery probe.
// Used only from the paused state — caller must have already verified the
// pool is reachable.
static void resume_on_pool(GlobalState *gs, bool use_fallback, TaskHandle_t standby)
{
    atomic_store(&s_recovery_armed, false);
    s_consecutive_pool_failures = 0;
    gs->SYSTEM_MODULE.pools_unavailable = false;
    gs->SYSTEM_MODULE.is_using_fallback = use_fallback;

    stratum_protocol_t proto = use_fallback ? s_fallback_protocol : s_primary_protocol;
    gs->stratum_protocol = proto;
    s_running_protocol = proto;
    s_state = use_fallback ? COORD_STATE_RUNNING_FALLBACK : COORD_STATE_RUNNING_PRIMARY;

    queue_clear(&gs->stratum_queue);
    reset_share_stats(gs);

    ESP_LOGI(TAG, "Pool recovery: %s pool reachable, resuming mining (%s)",
             use_fallback ? "fallback" : "primary",
             proto == STRATUM_PROTOCOL_V2 ? STRATUM_V2 : STRATUM_V1);

    start_qualified_pool(proto, standby);

    // Only run the auto-switch-back heartbeat for *automatic* failovers
    // (user did not explicitly choose the fallback pool).
    s_heartbeat_enabled = use_fallback && !gs->SYSTEM_MODULE.use_fallback_stratum;
}

// Probe pools while paused. Tries the user-preferred pool first, then the other.
// Resumes mining as soon as one is reachable.
static void try_resume_from_paused(GlobalState *gs)
{
    if (!wifi_is_connected()) {
        return;
    }

    bool prefer_fallback = gs->SYSTEM_MODULE.use_fallback_stratum && has_fallback_pool(gs);

    TaskHandle_t standby;
    if (qualify_pool(gs, prefer_fallback, &standby)) {
        resume_on_pool(gs, prefer_fallback, standby);
        return;
    }
    if ((prefer_fallback || has_fallback_pool(gs)) && qualify_pool(gs, !prefer_fallback, &standby)) {
        resume_on_pool(gs, !prefer_fallback, standby);
        return;
    }
    ESP_LOGD(TAG, "Recovery probe: no pool delivered usable work, staying paused");
}

// Handle an event from the event queue
static void handle_event(GlobalState *gs, coordinator_event_t evt)
{
    switch (evt) {
        case COORD_EVENT_IP_READY:
            if (s_state == COORD_STATE_PAUSED) {
                try_resume_from_paused(gs);
                if (s_state == COORD_STATE_PAUSED) atomic_store(&s_recovery_armed, true);
            }
            break;
        case COORD_EVENT_PROTOCOL_FAILED: {
            if (s_state == COORD_STATE_PAUSED) {
                // Stray failure from a task that exited after we already paused — ignore.
                break;
            }
            s_consecutive_pool_failures++;
            int threshold = pool_failure_threshold(gs);
            ESP_LOGW(TAG, "Protocol failure reported (state=%d, failures=%d/%d)",
                     s_state, s_consecutive_pool_failures, threshold);

            if (s_consecutive_pool_failures >= threshold) {
                enter_paused_state(gs);
                break;
            }

            // Below threshold — try the other pool. This only fires when a
            // fallback exists (otherwise threshold=1 and we paused above).
            if (s_state == COORD_STATE_RUNNING_PRIMARY) {
                switch_to_fallback(gs);
            } else if (s_state == COORD_STATE_RUNNING_FALLBACK) {
                ESP_LOGI(TAG, "Fallback failed, trying primary");
                queue_clear(&gs->stratum_queue);
                reset_share_stats(gs);
                gs->SYSTEM_MODULE.is_using_fallback = false;
                gs->stratum_protocol = s_primary_protocol;
                s_running_protocol = s_primary_protocol;
                s_state = COORD_STATE_RUNNING_PRIMARY;
                start_protocol_task(gs, s_primary_protocol);
                s_heartbeat_enabled = false;
            }
            break;
        }

        case COORD_EVENT_PROTOCOL_SUCCESS:
            if (s_consecutive_pool_failures > 0 || gs->SYSTEM_MODULE.pools_unavailable) {
                ESP_LOGI(TAG, "Pool connection succeeded — clearing failure state");
            }
            s_consecutive_pool_failures = 0;
            gs->SYSTEM_MODULE.pools_unavailable = false;
            break;

        case COORD_EVENT_V1_TASK_EXITED:
        case COORD_EVENT_V2_TASK_EXITED:
            // These come from clean coordinator-requested shutdowns (via stop functions).
            // They're consumed by stop_v1_task/stop_v2_task during switch_to_primary.
            // If we receive one here unexpectedly, just log it.
            ESP_LOGI(TAG, "Task exited event received (evt=%d, state=%d)", evt, s_state);
            break;
    }
}

void protocol_coordinator_task(void *pvParameters)
{
    GlobalState *gs = (GlobalState *)pvParameters;
    if (!s_event_queue) {
        ESP_LOGE(TAG, "Pool coordinator event queue unavailable");
        vTaskDelete(NULL);
        return;
    }

    uint16_t prim_idx = gs->SYSTEM_MODULE.primary_pool_index;
    uint16_t sec_idx = gs->SYSTEM_MODULE.secondary_pool_index;

    s_primary_url = gs->SYSTEM_MODULE.pools[prim_idx].url;
    s_primary_port = gs->SYSTEM_MODULE.pools[prim_idx].port;
    s_primary_protocol = gs->SYSTEM_MODULE.pools[prim_idx].protocol;
    s_fallback_protocol = gs->SYSTEM_MODULE.pools[sec_idx].protocol;

    // Start initial protocol task
    if (gs->SYSTEM_MODULE.is_using_fallback) {
        // User explicitly selected fallback — use fallback protocol
        gs->stratum_protocol = s_fallback_protocol;
        s_running_protocol = s_fallback_protocol;
        s_state = COORD_STATE_RUNNING_FALLBACK;
        start_protocol_task(gs, s_fallback_protocol);
        // User chose fallback, no heartbeat
        s_heartbeat_enabled = false;
    } else {
        s_running_protocol = s_primary_protocol;
        s_state = COORD_STATE_RUNNING_PRIMARY;
        start_protocol_task(gs, s_primary_protocol);
    }

    ESP_LOGI(TAG, "Protocol coordinator started (primary: %s, fallback: %s, state: %d)",
             s_primary_protocol == STRATUM_PROTOCOL_V2 ? STRATUM_V2 : STRATUM_V1,
             s_fallback_protocol == STRATUM_PROTOCOL_V2 ? STRATUM_V2 : STRATUM_V1,
             s_state);

    // Heartbeat initial delay state — give fallback connection time to establish
    // before probing primary pool
    bool heartbeat_initial_delay = false;
    bool recovery_initial_delay = false;
    int64_t next_probe_us = 0;

    // Main non-blocking event loop
    while (1) {
        coordinator_event_t evt;
        bool paused = s_state == COORD_STATE_PAUSED;
        bool timed = paused || s_heartbeat_enabled;
        int64_t now = esp_timer_get_time();
        if (timed && !next_probe_us) {
            unsigned ms = paused ? (recovery_initial_delay ? INITIAL_RECOVERY_PROBE_MS : RECOVERY_PROBE_INTERVAL_MS) :
                (heartbeat_initial_delay ? INITIAL_HEARTBEAT_DELAY_MS : HEARTBEAT_INTERVAL_MS);
            next_probe_us = now + (int64_t)ms * 1000;
        }
        if (timed && now >= next_probe_us) {
            next_probe_us = 0;
            heartbeat_initial_delay = false;
            recovery_initial_delay = false;
            if (paused) try_resume_from_paused(gs);
            else do_heartbeat_probe(gs);
            continue;
        }
        TickType_t wait = portMAX_DELAY;
        if (timed) {
            wait = pdMS_TO_TICKS((next_probe_us - now + 999) / 1000);
            if (!wait) wait = 1;
        }
        bool was_heartbeat_enabled = s_heartbeat_enabled;
        if (xQueueReceive(s_event_queue, &evt, wait) != pdTRUE) continue;
        handle_event(gs, evt);
        if (paused != (s_state == COORD_STATE_PAUSED) || was_heartbeat_enabled != s_heartbeat_enabled ||
            (paused && evt == COORD_EVENT_IP_READY)) {
            next_probe_us = 0;
            heartbeat_initial_delay = s_heartbeat_enabled && !was_heartbeat_enabled;
            // Only the first paused retry is early. Continuous outages keep
            // the 30-second budget, including after opportunistic IP probes.
            recovery_initial_delay = !paused && s_state == COORD_STATE_PAUSED;
        }

    }

    vTaskDelete(NULL);
}
