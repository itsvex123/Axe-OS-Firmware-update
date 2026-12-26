#include <lwip/tcpip.h>

#include "system.h"
#include <string.h>
#include <stdlib.h>
#include "esp_log.h"
#include "utils.h"
#include "global_state.h"
#include "mining.h"
#include "stratum_api.h"
#include "stratum_v1_task.h"
#include "stratum_v2_task.h"
#include "sv2_protocol.h"
#include "hashrate_monitor_task.h"
#include "asic.h"
#include "freertos/task.h"
#include "scoreboard.h"
#include "self_test.h"
#include "share_sender.h"
#include "mining_target.h"

static const char *TAG = "asic_result";

void ASIC_result_task(void *pvParameters)
{
    GlobalState *GLOBAL_STATE = (GlobalState *)pvParameters;
    uint32_t cached_nbits = 0;
    uint8_t block_target[32];
    bool block_target_valid = false;

    while (1)
    {
        // Check if ASIC is initialized before trying to process work
        if (!GLOBAL_STATE->ASIC_initalized) {
            vTaskDelay(100 / portTICK_PERIOD_MS);
            continue;
        }

        task_result *asic_result = ASIC_process_work(GLOBAL_STATE);

        if (asic_result == NULL)
        {
            continue;
        }

        if (asic_result->register_type != REGISTER_INVALID) {
            hashrate_monitor_register_read(GLOBAL_STATE, asic_result->register_type, asic_result->asic_nr, asic_result->value, asic_result->timestamp_us);
            continue;
        }

        uint8_t job_id = asic_result->job_id;

        // Snapshot job metadata under the slot lock. A work handoff may free
        // these strings immediately after unlocking, so copy into bounded
        // task-local storage rather than allocating for every ASIC result.
        // A job ID too long for this buffer cannot fit the 1024-byte V1
        // submit payload either; reject it without touching the socket.
        char jobid_copy[1024], extranonce2_copy[65];
        pthread_mutex_lock(&GLOBAL_STATE->valid_jobs_lock);
        bool valid = (GLOBAL_STATE->valid_jobs[job_id] != 0) &&
                     (GLOBAL_STATE->ASIC_TASK_MODULE.active_jobs[job_id] != NULL) &&
                     (GLOBAL_STATE->ASIC_TASK_MODULE.active_jobs[job_id]->slot_sequence == asic_result->slot_sequence);
        if (!valid)
        {
            pthread_mutex_unlock(&GLOBAL_STATE->valid_jobs_lock);
            ESP_LOGW(TAG, "Invalid job nonce found, 0x%02X", job_id);
            continue;
        }
        bm_job active_job_snapshot = *GLOBAL_STATE->ASIC_TASK_MODULE.active_jobs[job_id];
        size_t id_len = active_job_snapshot.jobid ? strnlen(active_job_snapshot.jobid, sizeof jobid_copy) : sizeof jobid_copy;
        size_t en2_len = active_job_snapshot.extranonce2 ? strnlen(active_job_snapshot.extranonce2, sizeof extranonce2_copy) : sizeof extranonce2_copy;
        bool metadata_valid = id_len < sizeof jobid_copy && en2_len < sizeof extranonce2_copy;
        if (metadata_valid) {
            share_sender_classifying(true);
            memcpy(jobid_copy, active_job_snapshot.jobid, id_len + 1);
            memcpy(extranonce2_copy, active_job_snapshot.extranonce2, en2_len + 1);
            active_job_snapshot.jobid = jobid_copy;
            active_job_snapshot.extranonce2 = extranonce2_copy;
        }
        pthread_mutex_unlock(&GLOBAL_STATE->valid_jobs_lock);
        if (!metadata_valid) {
            ESP_LOGE(TAG, "ASIC job metadata exceeds submit capacity; result cannot be sent");
            continue;
        }
        bm_job *active_job = &active_job_snapshot;
        bool current = true;
        if (!GLOBAL_STATE->SELF_TEST_MODULE.is_active) {
            current = active_job->work_kind == WORK_V1
                ? stratum_v1_transport_guard_job_matches(&GLOBAL_STATE->v1_transport_guard, active_job->v1_connection_generation)
                : stratum_v1_transport_guard_job_matches(&GLOBAL_STATE->v2_transport_guard, active_job->v2_connection_generation);
        }
        // Even after the original work epoch expires, classify a complete
        // snapshot once so a network-target result is never lost silently.
        // Never remap that result onto a newer job/channel.
        uint8_t hash[32];
        if (!test_nonce_hash(active_job, asic_result->nonce, asic_result->rolled_version, hash)) {
            share_sender_classifying(false);
            continue;
        }
        if (GLOBAL_STATE->SELF_TEST_MODULE.is_active) {
            share_sender_classifying(false);
            self_test_record_nonce(GLOBAL_STATE, hash_to_pdiff(hash));
            continue;
        }
        if (active_job->target != cached_nbits) {
            cached_nbits = active_job->target;
            block_target_valid = mining_target_from_compact(cached_nbits, block_target);
        }
        bool block_candidate = block_target_valid && mining_hash_meets_target(hash, block_target);
        if (!current) {
            if (block_candidate) share_sender_note_retired_candidate();
            share_sender_classifying(false);
            continue;
        }
        if (block_candidate || mining_hash_meets_target(hash, active_job->pool_target)) {
            if (!share_sender_enqueue(active_job, asic_result, block_candidate))
                ESP_LOGE(TAG, "Share queue full or serialization failed; share not submitted");
        }
        share_sender_classifying(false);
        double nonce_diff = hash_to_pdiff(hash);
        uint32_t version_bits = asic_result->rolled_version & active_job->version_mask;
        //log the ASIC response
        ESP_LOGD(TAG, "ID: %s, ASIC nr: %d, Core: %d/%d, ver: %08" PRIX32 " Nonce %08" PRIX32 " diff %.1f of %g.", active_job->jobid, asic_result->asic_nr, asic_result->core_id, asic_result->small_core_id, asic_result->rolled_version, asic_result->nonce, nonce_diff, active_job->pool_diff);

        SYSTEM_notify_found_nonce(GLOBAL_STATE, nonce_diff, block_candidate);

        scoreboard_add(&GLOBAL_STATE->SYSTEM_MODULE.scoreboard, nonce_diff, active_job->jobid, active_job->extranonce2, active_job->ntime, asic_result->nonce, version_bits);

    }
}
