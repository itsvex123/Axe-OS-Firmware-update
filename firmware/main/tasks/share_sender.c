#include "share_sender.h"
#include "global_state.h"
#include "stratum_api.h"
#include "stratum_format.h"
#include "stratum_v2_task.h"
#include "work_queue.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "esp_heap_caps.h"
#include "esp_psram.h"
#include "freertos/queue.h"
#include "utils.h"
#include "fresh_work.h"
#include <stdatomic.h>
#include <string.h>
#include <inttypes.h>
#include <limits.h>
#include <stdlib.h>
#define SHARE_QUEUE_LENGTH 16
#define CANDIDATE_QUEUE_LENGTH 4
#define CANDIDATE_ADMISSION_WAIT_MS 100
static const char *TAG = "share_sender";
typedef struct {
    uint8_t kind, en2_len;
    uint32_t generation, job_id, nonce, ntime, version;
    uint64_t timestamp_us;
    union {
        struct {
            char job_id[1024], extranonce[65];
            uint32_t job_version;
        } v1;
        uint8_t en2[32];
    } payload;
} pending_share;
static QueueHandle_t queue;
static StaticQueue_t queue_control;
static QueueHandle_t candidate_queue;
static StaticQueue_t candidate_queue_control;
typedef struct { uint32_t session; int id; bool version; } v1_control;
static StaticQueue_t control_meta;
static uint8_t control_storage[4 * sizeof(v1_control)];
static QueueHandle_t control_queue;
static _Atomic uint32_t classifying;
static TaskHandle_t sender_handle;
static pending_share *held_ordinary; // one extra PSRAM slot, owned only by sender
static _Atomic uint32_t candidate_in_flight;
static char v1_line[1024]; // reused only by sender, outside the ASIC task

bool share_sender_candidate_busy(void)
{
    return candidate_queue &&
           (uxQueueMessagesWaiting(candidate_queue) != 0 ||
            atomic_load_explicit(&candidate_in_flight, memory_order_acquire) != 0);
}

// One result collector. It announces classification under the existing slot
// mutex and clears it after admission, before logging/scoreboard work.
void share_sender_classifying(bool active)
{
    atomic_store_explicit(&classifying, active, memory_order_release);
}
bool share_sender_try_handoff(GlobalState *state, bool current_is_v2)
{
    pthread_mutex_lock(&state->valid_jobs_lock);
    bool ok = !atomic_load_explicit(&classifying, memory_order_acquire) && !share_sender_candidate_busy() &&
        stratum_v1_transport_guard_seal_idle(current_is_v2 ? &state->v2_transport_guard : &state->v1_transport_guard);
    pthread_mutex_unlock(&state->valid_jobs_lock);
    return ok;
}
bool share_sender_request_fresh_standard(GlobalState *state, uint32_t generation)
{
    pthread_mutex_lock(&state->valid_jobs_lock);
    bool ok = !atomic_load_explicit(&classifying, memory_order_acquire) &&
        !share_sender_candidate_busy() &&
        stratum_v1_transport_guard_interrupt_idle_work(&state->v2_transport_guard, generation);
    pthread_mutex_unlock(&state->valid_jobs_lock);
    return ok;
}
bool share_sender_enqueue_control(uint32_t session, int id, bool version)
{
    v1_control c = {.session = session, .id = id, .version = version};
    if (!control_queue || !sender_handle || !session || xQueueSend(control_queue, &c, 0) != pdTRUE) return false;
    xTaskNotifyGive(sender_handle);
    return true;
}
static int send_control(GlobalState *state, const v1_control *c)
{
    esp_transport_handle_t t = stratum_v1_transport_guard_acquire_session(&state->v1_transport_guard, c->session);
    if (!t) return STRATUM_WRITE_DISCARDED;
    int ret = STRATUM_V1_control_reply(t, c->id, c->version, share_sender_candidate_busy);
    if (ret == -1) stratum_v1_transport_guard_interrupt(&state->v1_transport_guard);
    stratum_v1_transport_guard_release(&state->v1_transport_guard);
    return ret;
}

typedef struct {
    stratum_v1_transport_guard_t *guard;
    const pending_share *share;
    int uid;
    bool candidate;
} v1_submit_t;

static int prepare_v1(void *arg, const char **line)
{
    const v1_submit_t *tx = arg;
    if (!tx->candidate && share_sender_candidate_busy()) return STRATUM_WRITE_DEFERRED;
    stratum_v1_transport_guard_t *guard = tx->guard;
    const pending_share *share = tx->share;
    for (unsigned try = 0; try < 2; ++try) {
        stratum_v1_transport_guard_lock(guard);
        bool valid = stratum_v1_transport_guard_matches_locked(guard, share->generation);
        const char *user = guard->v1_submit_user;
        bool rolling = guard->v1_version_rolling;
        uint32_t mask = atomic_load_explicit(&guard->v1_version_mask, memory_order_relaxed);
        stratum_v1_transport_guard_unlock(guard);
        uint32_t bits;
        if (!valid || !stratum_version_for_submit(share->payload.v1.job_version, share->version,
                                                   rolling ? mask : 0, &bits))
            return STRATUM_WRITE_DISCARDED;
        if (!stratum_format_submit(v1_line, sizeof(v1_line), tx->uid, user, share->payload.v1.job_id,
                                   share->payload.v1.extranonce, share->ntime, share->nonce, rolling, bits))
            return STRATUM_WRITE_DISCARDED;

        stratum_v1_transport_guard_lock(guard);
        valid = stratum_v1_transport_guard_matches_locked(guard, share->generation);
        bool same = rolling == guard->v1_version_rolling &&
                    mask == atomic_load_explicit(&guard->v1_version_mask, memory_order_relaxed);
        stratum_v1_transport_guard_unlock(guard);
        if (!valid) return STRATUM_WRITE_DISCARDED;
        if (!tx->candidate && share_sender_candidate_busy()) return STRATUM_WRITE_DEFERRED;
        if (same) {
            *line = v1_line;
            return 0;
        }
    }
    return STRATUM_WRITE_DEFERRED;
}

static stratum_v1_transport_guard_t *share_guard(GlobalState *state, const pending_share *share)
{
    return share->kind == WORK_V1 ? &state->v1_transport_guard : &state->v2_transport_guard;
}

// Only the sender mutates these totals. Count final outcomes, never retries.
static uint32_t discarded_total, failed_total, timeout_total;
static _Atomic uint32_t admission_failures, candidate_failures;
void share_sender_note_retired_candidate(void)
{
    atomic_fetch_add_explicit(&candidate_failures, 1, memory_order_relaxed);
    ESP_LOGE(TAG, "Block candidate not submitted: original work generation retired before admission");
}
static void note_result(int result)
{
    if (result == STRATUM_WRITE_DISCARDED) ++discarded_total;
    else if (result < 0 && result != STRATUM_WRITE_DEFERRED) ++failed_total;
}
static void share_latency_record(int64_t received, int64_t sent)
{
    static fresh_work_stats stats;

    fresh_work_record(&stats, received, sent);
    if (stats.count < 128) return;
    ESP_LOGI(TAG, "Nonce to socket: n=%" PRIu32 " p50<=%" PRIu64 "us p99<=%" PRIu64 "us max=%" PRIu64 "us lifetime_discard=%" PRIu32 " failed=%" PRIu32 " timeout=%" PRIu32 " admission_fail=%" PRIu32 " candidate_fail=%" PRIu32,
             stats.count, fresh_work_percentile_upper_us(&stats, 50),
             fresh_work_percentile_upper_us(&stats, 99), stats.max_us, discarded_total, failed_total, timeout_total,
             atomic_load_explicit(&admission_failures, memory_order_relaxed),
             atomic_load_explicit(&candidate_failures, memory_order_relaxed));
    stats = (fresh_work_stats){0};

}

static int send_pending(GlobalState *state, const pending_share *share, bool candidate)
{
    stratum_v1_transport_guard_t *guard = share_guard(state, share);
    esp_transport_handle_t transport = stratum_v1_transport_guard_acquire(guard, share->generation);
    if (!transport) {
        if (candidate) ESP_LOGE(TAG, "Block candidate not submitted: original work generation retired");
        return STRATUM_WRITE_DISCARDED;
    }
    if (!candidate) {
        // A backed-up socket cannot start an ordinary frame. Leave it parked
        // so a newly queued candidate can take the next send opportunity.
        int ready = share_sender_candidate_busy() ? 0 : esp_transport_poll_write(transport, 0);
        if (ready <= 0 || share_sender_candidate_busy()) {
            stratum_v1_transport_guard_release(guard);
            if (ready < 0) {
                stratum_v1_transport_guard_interrupt_work(guard, share->generation);
                return -1;
            }
            return STRATUM_WRITE_DEFERRED;
        }
    }
    uint64_t sent = 0;
    int ret;
    if (share->kind == WORK_V1) {
        taskENTER_CRITICAL(&state->stratum_mux);
        if (state->send_uid == INT_MAX) state->send_uid = 16;
        int uid = state->send_uid++;
        taskEXIT_CRITICAL(&state->stratum_mux);
        v1_submit_t tx = {.guard = guard, .share = share, .uid = uid, .candidate = candidate};
        ret = STRATUM_V1_submit_prepared(transport, uid, !candidate, prepare_v1, &tx, &sent);
        stratum_v1_transport_guard_release(guard);
    } else {
        if (!candidate && share_sender_candidate_busy()) {
            stratum_v1_transport_guard_release(guard);
            return STRATUM_WRITE_DEFERRED;
        }
        // The SV2 submitter consumes this lease and rechecks the generation.
        ret = stratum_v2_submit_leased(state, transport, share->generation, share->kind == WORK_V2_EXTENDED,
            share->job_id, share->nonce, share->ntime, share->version, share->payload.en2, share->en2_len, &sent);
    }
    if (sent && sent >= share->timestamp_us) {
        state->SYSTEM_MODULE.process_time = (sent - share->timestamp_us) / 1000.0f;
        share_latency_record(share->timestamp_us, sent);
    }
    if (candidate && ret < 0 && ret != STRATUM_WRITE_DEFERRED)
        ESP_LOGE(TAG, "Block candidate not submitted: expired, unrepresentable, or connection write failed");
    else if (ret == -1)
        ESP_LOGW(TAG, "Share connection write failed");
    return ret;
}

static void sender_task(void *arg)
{
    GlobalState *state = arg;
    pending_share candidate;
    bool holding = false, holding_control = false;
    v1_control control;
    int64_t control_since = 0;
    int64_t held_since = 0;
    while (1) {
        // Set the flag before the dequeue so the coordinator cannot miss a
        // candidate during the gap between queue removal and its send.
        atomic_store_explicit(&candidate_in_flight, 1, memory_order_release);
        if (xQueueReceive(candidate_queue, &candidate, 0) == pdTRUE) {
            int ret;
            do {
                ret = send_pending(state, &candidate, true);
                if (ret == STRATUM_WRITE_DEFERRED) vTaskDelay(1);
            } while (ret == STRATUM_WRITE_DEFERRED);
            note_result(ret);
            if (ret < 0) atomic_fetch_add_explicit(&candidate_failures, 1, memory_order_relaxed);
            atomic_store_explicit(&candidate_in_flight, 0, memory_order_release);
            continue;
        }
        atomic_store_explicit(&candidate_in_flight, 0, memory_order_release);

        if (!holding_control && xQueueReceive(control_queue, &control, 0) == pdTRUE) {
            holding_control = true;
            control_since = esp_timer_get_time();
        }
        if (holding_control) {
            int ret = send_control(state, &control);
            if (ret != STRATUM_WRITE_DEFERRED) holding_control = false;
            else if (esp_timer_get_time() - control_since >= INT64_C(5000000)) {
                // Reconnect only this original session; never close its successor.
                esp_transport_handle_t t = stratum_v1_transport_guard_acquire_session(&state->v1_transport_guard, control.session);
                if (t) {
                    stratum_v1_transport_guard_interrupt(&state->v1_transport_guard);
                    stratum_v1_transport_guard_release(&state->v1_transport_guard);
                }
                holding_control = false;
            }
            if (share_sender_candidate_busy()) continue;
        }
        if (!holding && xQueueReceive(queue, held_ordinary, 0) == pdTRUE) {
            holding = true;
            held_since = esp_timer_get_time();
        }
        if (holding) {
            int ret = send_pending(state, held_ordinary, false);
            if (ret != STRATUM_WRITE_DEFERRED) {
                note_result(ret);
                holding = false;
                continue;
            }
            if (share_sender_candidate_busy()) continue;
            if (esp_timer_get_time() - held_since >= INT64_C(5000000)) {
                ++timeout_total;
                stratum_v1_transport_guard_interrupt_work(share_guard(state, held_ordinary), held_ordinary->generation);
                holding = false;
                continue;
            }
            ulTaskNotifyTake(pdTRUE, 1);
        } else if (holding_control) {
            ulTaskNotifyTake(pdTRUE, 1);
        } else if (!uxQueueMessagesWaiting(control_queue)) {
            ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
        }
    }
}
bool share_sender_start(GlobalState *state)
{
    if (queue) return true;
    if (!esp_psram_is_initialized()) return false;
    uint8_t *storage = heap_caps_malloc((SHARE_QUEUE_LENGTH + 1) * sizeof(pending_share), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!storage) return false;
    held_ordinary = (pending_share *)storage + SHARE_QUEUE_LENGTH;
    queue = xQueueCreateStatic(SHARE_QUEUE_LENGTH, sizeof(pending_share), storage, &queue_control);
    if (!queue) { free(storage); return false; }
    uint8_t *candidate_storage = heap_caps_malloc(CANDIDATE_QUEUE_LENGTH * sizeof(pending_share), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!candidate_storage) { vQueueDelete(queue); queue = NULL; free(storage); return false; }
    candidate_queue = xQueueCreateStatic(CANDIDATE_QUEUE_LENGTH, sizeof(pending_share), candidate_storage, &candidate_queue_control);
    if (!candidate_queue) { free(candidate_storage); vQueueDelete(queue); queue = NULL; free(storage); return false; }
    control_queue = xQueueCreateStatic(4, sizeof(v1_control), control_storage, &control_meta);
    if (!control_queue) {
        vQueueDelete(candidate_queue); candidate_queue = NULL; free(candidate_storage);
        vQueueDelete(queue); queue = NULL; free(storage); return false;
    }
    if (xTaskCreate(sender_task, "share sender", 6144, state, 16, &sender_handle) != pdPASS) {
        vQueueDelete(control_queue); control_queue = NULL;
        vQueueDelete(candidate_queue); candidate_queue = NULL; free(candidate_storage);
        vQueueDelete(queue); queue = NULL; free(storage); return false;
    }
    return true;
}
static bool admit_share(const bm_job *job, const task_result *result, bool block_candidate)
{
    if (!queue || !candidate_queue || !sender_handle || !job || !result || !job->jobid || !job->extranonce2) return false;
    pending_share share = {.kind = job->work_kind, .timestamp_us = result->timestamp_us,
                           .nonce = result->nonce, .ntime = job->ntime, .version = result->rolled_version};
    if (share.kind == WORK_V1) {
        share.generation = job->v1_connection_generation;
        size_t id_len = strnlen(job->jobid, sizeof(share.payload.v1.job_id));
        size_t en_len = strnlen(job->extranonce2, sizeof(share.payload.v1.extranonce));
        if (id_len >= sizeof(share.payload.v1.job_id) || en_len >= sizeof(share.payload.v1.extranonce)) return false;
        memcpy(share.payload.v1.job_id, job->jobid, id_len + 1);
        memcpy(share.payload.v1.extranonce, job->extranonce2, en_len + 1);
        share.payload.v1.job_version = job->version;
    } else {
        share.generation = job->v2_connection_generation; share.job_id = (uint32_t)strtoul(job->jobid, NULL, 10);
        share.en2_len = job->extranonce2_len;
        if (share.en2_len > sizeof(share.payload.en2)) return false;
        if (share.kind == WORK_V2_EXTENDED && hex2bin(job->extranonce2, share.payload.en2, share.en2_len) != share.en2_len) return false;
    }
    if (block_candidate) {
        // Only a confirmed network-target candidate may wait briefly for a
        // reserved slot. Ordinary admission is always nonblocking. The sender
        // owns the socket; no collector-side transmission can reorder frames.
        // The full queue has already notified the higher-priority sender.
        bool queued = xQueueSend(candidate_queue, &share, 0) == pdTRUE;
        if (!queued) {
            TickType_t wait = pdMS_TO_TICKS(CANDIDATE_ADMISSION_WAIT_MS);
            queued = xQueueSend(candidate_queue, &share, wait ? wait : 1) == pdTRUE;
        }
        if (queued) xTaskNotifyGive(sender_handle);
        return queued;
    }
    bool queued = xQueueSend(queue, &share, 0) == pdTRUE;
    if (queued) xTaskNotifyGive(sender_handle);
    return queued;
}

bool share_sender_enqueue(const bm_job *job, const task_result *result, bool block_candidate)
{
    if (admit_share(job, result, block_candidate)) return true;
    atomic_fetch_add_explicit(&admission_failures, 1, memory_order_relaxed);
    if (block_candidate) {
        atomic_fetch_add_explicit(&candidate_failures, 1, memory_order_relaxed);
        ESP_LOGE(TAG, "Block candidate admission failed: reserved queue unavailable after bounded wait, or invalid metadata");
    }
    return false;
}
