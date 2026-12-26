#include <sys/time.h>
#include <limits.h>
#include <inttypes.h>
#include "fresh_work.h"

#include "work_queue.h"
#include "global_state.h"
#include "esp_log.h"
#include "esp_system.h"
#include "mining.h"
#include "string.h"
#include "esp_timer.h"

#include "asic.h"
#include "system.h"
#include "esp_heap_caps.h"
#include "sv2_protocol.h"
#include "stratum_api.h"
#include "stratum_v2_task.h"
#include "stratum_v1_task.h"
#include "mining_target.h"
#include "utils.h"
#include "share_sender.h"

static const char *TAG = "create_jobs_task";

#define MAX_EXTRANONCE2_LEN 32
#define MAX_EXTRANONCE2_STR (MAX_EXTRANONCE2_LEN * 2 + 1)

static bool generate_work(GlobalState *GLOBAL_STATE, mining_notify *notification, uint64_t extranonce_2,
                          uint32_t connection_generation, const uint8_t pool_target[32]);
static bool generate_work_sv2(GlobalState *GLOBAL_STATE, sv2_job_t *job, double difficulty);
static bool generate_work_sv2_ext(GlobalState *GLOBAL_STATE, sv2_ext_job_t *job, double difficulty, uint64_t extranonce_2_counter);

// Self-test generates local jobs without a network connection.
static bool v1_work_matches(const GlobalState *state, uint32_t generation)
{
    return state->SELF_TEST_MODULE.is_active ||
           stratum_v1_transport_guard_job_matches(&state->v1_transport_guard, generation);
}

static bool work_matches(GlobalState *state, const work_item *item)
{
    if (item->kind == WORK_V1) return state->stratum_protocol == STRATUM_PROTOCOL_V1 &&
        v1_work_matches(state, ((mining_notify *)item->data)->connection_generation);
    const sv2_job_context_t *ctx = item->kind == WORK_V2_STANDARD
        ? &((sv2_job_t *)item->data)->context : &((sv2_ext_job_t *)item->data)->context;
    return state->stratum_protocol == STRATUM_PROTOCOL_V2 &&
           stratum_v1_transport_guard_job_matches(&state->v2_transport_guard, ctx->generation);
}
static uint32_t v1_current_work_mask(const GlobalState *state, const mining_notify *notify)
{
    if (state->SELF_TEST_MODULE.is_active) return notify->work_version_mask;
    return atomic_load_explicit(&state->v1_transport_guard.v1_version_mask, memory_order_acquire)
           & STRATUM_DEFAULT_VERSION_MASK;
}

void create_jobs_task(void *pvParameters)
{
    GlobalState *GLOBAL_STATE = pvParameters;
    work_item *current = NULL;
    uint64_t extranonce = 0;
    bool exhausted = false, diagnostic_pending = false, sent_standard = false;
    bool target_ready = false;
    uint8_t v1_target[32];
    double v2_diff = 0;
    uint32_t observed_generation = 0;
    bool have_generation = false;
    bool standard_reset_pending = false;
    bool have_mask = false; uint32_t applied_mask = 0;
    int timeout_ms = 0;
    fresh_work_stats timing = {0};

    while (1) {
        unsigned skipped = 0;
        work_item *incoming = queue_dequeue_newest_timeout(&GLOBAL_STATE->stratum_queue, timeout_ms, &skipped);
        timing.coalesced += skipped;
        if (incoming) {
            // CKpool uses an eight-byte extranonce2. Keeping its cursor across
            // notification reissues in the same live V1 session avoids handing
            // the ASIC the same extranonce2 again when a template is repeated.
            // Other widths retain the previous overflow/reset behavior.
            bool preserve_standard = false;
            if (current && current->kind == WORK_V2_STANDARD && incoming->kind == WORK_V2_STANDARD && sent_standard) {
                const sv2_job_t *a = current->data, *b = incoming->data;
                preserve_standard = a->context.generation == b->context.generation &&
                    a->version == b->version && a->ntime == b->ntime && a->nbits == b->nbits &&
                    memcmp(a->merkle_root, b->merkle_root, sizeof(a->merkle_root)) == 0 &&
                    memcmp(a->prev_hash, b->prev_hash, sizeof(a->prev_hash)) == 0;
            }
            if (!preserve_standard) standard_reset_pending = false;
            bool preserve_en2 = current && current->kind == WORK_V1 && incoming->kind == WORK_V1 &&
                ((mining_notify *)current->data)->extranonce_2_len > 0 &&
                ((mining_notify *)incoming->data)->extranonce_2_len == ((mining_notify *)current->data)->extranonce_2_len &&
                ((mining_notify *)current->data)->extranonce_snapshot &&
                ((mining_notify *)incoming->data)->extranonce_snapshot &&
                strcmp(((mining_notify *)current->data)->extranonce_snapshot,
                       ((mining_notify *)incoming->data)->extranonce_snapshot) == 0;
            if (current && current->kind == WORK_V2_EXTENDED && incoming->kind == WORK_V2_EXTENDED)
                preserve_en2 = sv2_extended_search_matches(current->data, incoming->data);
            work_item_free(current); current = incoming;
            if (!preserve_en2) { extranonce = 0; exhausted = false; }
            diagnostic_pending = true; sent_standard = preserve_standard;
            if (preserve_standard) exhausted = true;
            target_ready = false;
        }
        timeout_ms = ASIC_get_asic_job_frequency_ms(GLOBAL_STATE);
        if (!current) continue;
        if (!work_matches(GLOBAL_STATE, current)) { work_item_free(current); current = NULL; continue; }
        if (!GLOBAL_STATE->ASIC_initalized) { have_mask = false; continue; }
        uint32_t generation = atomic_load_explicit(&GLOBAL_STATE->asic_init_generation, memory_order_acquire);
        if (!have_generation || observed_generation != generation) {
            have_generation = true;
            observed_generation = generation;
            have_mask = false;
            // No known unused Standard-header search space remains after
            // reset. Reconnect only the exact idle epoch and wait for a fresh
            // channel job; never replay a successfully dispatched header.
            // V1/Extended retain the extranonce cursor and exhaustion state.
            if (current->kind == WORK_V2_STANDARD && sent_standard)
                standard_reset_pending = true;
        }
        if (standard_reset_pending) {
            const sv2_job_t *job = current->data;
            if (share_sender_request_fresh_standard(GLOBAL_STATE, job->context.generation)) {
                work_item_free(current); current = NULL;
                standard_reset_pending = false;
            }
            continue;
        }
        if (!target_ready) {
            if (current->kind == WORK_V1) {
                if (!mining_target_from_difficulty(((mining_notify *)current->data)->pool_difficulty, v1_target)) {
                    work_item_free(current); current = NULL;
                    continue;
                }
            } else {
                const sv2_job_context_t *ctx = current->kind == WORK_V2_STANDARD
                    ? &((sv2_job_t *)current->data)->context : &((sv2_ext_job_t *)current->data)->context;
                v2_diff = hash_to_pdiff(ctx->target);
            }
            target_ready = true;
        }
        uint32_t mask = current->kind == WORK_V1 ? v1_current_work_mask(GLOBAL_STATE, current->data) :
            current->kind == WORK_V2_STANDARD ? ((sv2_job_t *)current->data)->context.version_mask :
            ((sv2_ext_job_t *)current->data)->context.version_mask;
        if (!have_mask || mask != applied_mask || GLOBAL_STATE->new_stratum_version_rolling_msg) {
            if (!ASIC_set_version_mask(GLOBAL_STATE, mask)) { have_mask = false; continue; }
            applied_mask = mask; have_mask = true;
            GLOBAL_STATE->new_stratum_version_rolling_msg = false;
        }
        timeout_ms = ASIC_get_asic_job_frequency_for_mask_ms(GLOBAL_STATE, mask);
        if (exhausted) continue;
        unsigned width = 0; bool sent = false;
        if (current->kind == WORK_V1) {
            mining_notify *notify = current->data; width = notify->extranonce_2_len;
            notify->work_version_mask = mask;
            sent = generate_work(GLOBAL_STATE, notify, extranonce, notify->connection_generation, v1_target);
        } else if (current->kind == WORK_V2_EXTENDED) {
            sv2_ext_job_t *job = current->data; width = job->context.extranonce_size;
            sent = generate_work_sv2_ext(GLOBAL_STATE, job, v2_diff, extranonce);
        } else {
            if (!sent_standard) {
                sv2_job_t *job = current->data;
                sent_standard = generate_work_sv2(GLOBAL_STATE, job, v2_diff);
                sent = sent_standard;
            }
        }
        if (sent && diagnostic_pending) {
            int64_t now = esp_timer_get_time();
            fresh_work_record(&timing, current->received_us, now);
            if (timing.count >= 128) {
                ESP_LOGI(TAG, "Fresh work handoff: n=%" PRIu32 " p50<=%" PRIu64 "us p99<=%" PRIu64 "us max=%" PRIu64 "us coalesced=%" PRIu64,
                    timing.count, fresh_work_percentile_upper_us(&timing, 50),
                    fresh_work_percentile_upper_us(&timing, 99), timing.max_us, timing.coalesced);
                timing = (fresh_work_stats){0};
            }
            if (current->kind == WORK_V1) stratum_v1_decode_notification(GLOBAL_STATE, current->data);
            else if (current->kind == WORK_V2_EXTENDED) stratum_v2_decode_coinbase(GLOBAL_STATE, current->data);
        }
        if (sent) { diagnostic_pending = false; exhausted = current->kind == WORK_V2_STANDARD || !mining_extranonce_advance(&extranonce, width); }
    }
}

static bool generate_work(GlobalState *GLOBAL_STATE, mining_notify *notification, uint64_t extranonce_2,
                          uint32_t connection_generation, const uint8_t pool_target[32])
{
    if (notification->extranonce_2_len < 0 || notification->extranonce_2_len > MAX_EXTRANONCE2_LEN) {
        ESP_LOGE(TAG, "extranonce_2_len %d exceeds maximum %d, skipping job", notification->extranonce_2_len, MAX_EXTRANONCE2_LEN);
        return false;
    }
    if (!GLOBAL_STATE->ASIC_initalized) return false;
    char extranonce_2_str[MAX_EXTRANONCE2_STR];
    extranonce_2_generate(extranonce_2, notification->extranonce_2_len, extranonce_2_str);

    uint8_t coinbase_tx_hash[32];
    if (!calculate_coinbase_tx_hash(notification->coinbase_1, notification->coinbase_2, notification->extranonce_snapshot, extranonce_2_str, coinbase_tx_hash)) {
        ESP_LOGE(TAG, "Coinbase input or hashing failed, skipping job"); return false;
    }

    uint8_t merkle_root[32];
    if (!calculate_merkle_root_hash(coinbase_tx_hash, (uint8_t(*)[32])notification->merkle_branches,
                                    notification->n_merkle_branches, merkle_root)) return false;

    if (!v1_work_matches(GLOBAL_STATE, connection_generation)) return false;
    bm_job *next_job = malloc(sizeof(bm_job));

    if (next_job == NULL) {
        ESP_LOGE(TAG, "Failed to allocate memory for new job");
        return false;
    }

    construct_bm_job_header(notification, merkle_root, notification->work_version_mask,
                            notification->pool_difficulty, next_job);
    if (GLOBAL_STATE->DEVICE_CONFIG.family.asic.id != BM1370) calculate_job_midstates(next_job);

    next_job->extranonce2 = strdup(extranonce_2_str);
    next_job->jobid = strdup(notification->job_id);
    next_job->version_mask = notification->work_version_mask;
    next_job->v1_connection_generation = connection_generation;
    next_job->work_kind = WORK_V1; next_job->extranonce2_len = notification->extranonce_2_len;
    next_job->v1_version_rolling = notification->version_rolling;
    memcpy(next_job->pool_target, pool_target, sizeof(next_job->pool_target));

    if (next_job->jobid == NULL || next_job->extranonce2 == NULL) {
        ESP_LOGE(TAG, "Failed to allocate V1 job metadata");
        free(next_job->jobid);
        free(next_job->extranonce2);
        free(next_job);
        return false;
    }

    // Check if ASIC is initialized before trying to send work
    if (!GLOBAL_STATE->ASIC_initalized ||
        !v1_work_matches(GLOBAL_STATE, connection_generation)) {
        // Clean up the job since we're not sending it
        // Note: This job was never stored in active_jobs, so it's safe to free
        if (!GLOBAL_STATE->ASIC_initalized) ESP_LOGW(TAG, "ASIC unavailable during job handoff");
        else ESP_LOGD(TAG, "Superseded work dropped before UART");
        free(next_job->jobid);
        free(next_job->extranonce2);
        free(next_job);
        return false;
    }

    return ASIC_send_work(GLOBAL_STATE, next_job);
}

// Construct bm_job directly from SV2 fields (no coinbase/merkle computation needed).
// Standard channels rely on version rolling for unique work — the ASIC rolls the
// version bits using version_mask, giving different midstates per nonce search space.
static bool generate_work_sv2(GlobalState *GLOBAL_STATE, sv2_job_t *sv2_job, double difficulty)
{
    if (!GLOBAL_STATE->ASIC_initalized) return false;
    bm_job *next_job = calloc(1, sizeof(bm_job));
    if (next_job == NULL) {
        ESP_LOGE(TAG, "Failed to allocate memory for new SV2 job");
        return false;
    }

    uint32_t version_mask = sv2_job->context.version_mask;

    next_job->version = sv2_job->version;
    next_job->target = sv2_job->nbits;
    next_job->ntime = sv2_job->ntime;
    next_job->starting_nonce = 0;
    next_job->pool_diff = difficulty;
    next_job->work_kind = WORK_V2_STANDARD; next_job->v2_connection_generation = sv2_job->context.generation;
    memcpy(next_job->pool_target, sv2_job->context.target, 32);

    // SV2 provides merkle_root and prev_hash in internal byte order (SHA-256 output order).
    // For bm_job storage: apply reverse_32bit_words (same as construct_bm_job does)
    reverse_32bit_words(sv2_job->merkle_root, next_job->merkle_root);
    reverse_32bit_words(sv2_job->prev_hash, next_job->prev_block_hash);

    next_job->version_mask = version_mask;
    if (GLOBAL_STATE->DEVICE_CONFIG.family.asic.id != BM1370) calculate_job_midstates(next_job);

    // SV2 job metadata
    char jobid_str[16];
    snprintf(jobid_str, sizeof(jobid_str), "%" PRIu32, sv2_job->job_id);
    next_job->jobid = strdup(jobid_str);
    next_job->extranonce2 = strdup(""); // unused in SV2 standard

    if (next_job->jobid == NULL || next_job->extranonce2 == NULL) {
        ESP_LOGE(TAG, "Failed to allocate SV2 job metadata");
        free(next_job->jobid);
        free(next_job->extranonce2);
        free(next_job);
        return false;
    }

    if (!GLOBAL_STATE->ASIC_initalized || !stratum_v1_transport_guard_job_matches(&GLOBAL_STATE->v2_transport_guard, next_job->v2_connection_generation)) {
        if (!GLOBAL_STATE->ASIC_initalized) ESP_LOGW(TAG, "ASIC unavailable during job handoff");
        else ESP_LOGD(TAG, "Superseded work dropped before UART");
        free(next_job->jobid);
        free(next_job->extranonce2);
        free(next_job);
        return false;
    }

    return ASIC_send_work(GLOBAL_STATE, next_job);
}

// Extended channel work generation: compute coinbase hash from prefix+extranonce+suffix,
// then merkle root from merkle path, then midstates. extranonce_2 provides unique work.
static bool generate_work_sv2_ext(GlobalState *GLOBAL_STATE, sv2_ext_job_t *ext_job,
                                   double difficulty, uint64_t extranonce_2_counter)
{
    if (!GLOBAL_STATE->ASIC_initalized) return false;

    uint32_t version_mask = ext_job->context.version_mask;

    // Derive extranonce_2 from counter
    // SV2 spec: extranonce_size is the miner's rollable portion (not total)
    uint8_t extranonce_2_len = ext_job->context.extranonce_size;
    uint8_t extranonce_2[32];
    if (extranonce_2_len > sizeof(extranonce_2)) {
        ESP_LOGE(TAG, "SV2 extranonce exceeds buffer"); return false;
    }
    memset(extranonce_2, 0, sizeof(extranonce_2));
    // Encode counter as big-endian bytes
    for (int i = extranonce_2_len - 1; i >= 0 && extranonce_2_counter > 0; i--) {
        extranonce_2[i] = (uint8_t)(extranonce_2_counter & 0xFF);
        extranonce_2_counter >>= 8;
    }

    // Compute coinbase tx hash: prefix + extranonce_prefix + extranonce_2 + suffix
    uint8_t coinbase_tx_hash[32];
    if (!calculate_coinbase_tx_hash_bin(
        ext_job->coinbase_prefix, ext_job->coinbase_prefix_len,
        ext_job->context.extranonce_prefix, ext_job->context.extranonce_prefix_len,
        extranonce_2, extranonce_2_len,
        ext_job->coinbase_suffix, ext_job->coinbase_suffix_len,
        coinbase_tx_hash)) {
        ESP_LOGE(TAG, "SV2 coinbase hashing failed"); return false;
    }

    // Compute merkle root
    uint8_t merkle_root[32];
    if (!calculate_merkle_root_hash(coinbase_tx_hash,
                                    (const uint8_t (*)[32])ext_job->merkle_path,
                                    ext_job->merkle_path_count, merkle_root)) {
        return false;
    }

    if (!stratum_v1_transport_guard_job_matches(&GLOBAL_STATE->v2_transport_guard, ext_job->context.generation)) {
        return false;
    }
    bm_job *next_job = calloc(1, sizeof(bm_job));
    if (!next_job) {
        ESP_LOGE(TAG, "Failed to allocate memory for SV2 ext job");
        return false;
    }

    // Fill bm_job fields
    next_job->version = ext_job->version;
    next_job->target = ext_job->nbits;
    next_job->ntime = ext_job->ntime;  // no offset — extranonce provides uniqueness
    next_job->starting_nonce = 0;
    next_job->pool_diff = difficulty;
    next_job->work_kind = WORK_V2_EXTENDED; next_job->v2_connection_generation = ext_job->context.generation;
    next_job->extranonce2_len = extranonce_2_len; memcpy(next_job->pool_target, ext_job->context.target, 32);

    // Same byte-order handling as generate_work_sv2
    reverse_32bit_words(merkle_root, next_job->merkle_root);
    reverse_32bit_words(ext_job->prev_hash, next_job->prev_block_hash);

    next_job->version_mask = version_mask;
    if (GLOBAL_STATE->DEVICE_CONFIG.family.asic.id != BM1370) calculate_job_midstates(next_job);

    // Job metadata
    char jobid_str[16];
    snprintf(jobid_str, sizeof(jobid_str), "%" PRIu32, ext_job->job_id);
    next_job->jobid = strdup(jobid_str);

    // Store extranonce_2 as hex for share submission
    char en2_hex[65];
    bin2hex(extranonce_2, extranonce_2_len, en2_hex, sizeof(en2_hex));
    next_job->extranonce2 = strdup(en2_hex);

    if (next_job->jobid == NULL || next_job->extranonce2 == NULL) {
        ESP_LOGE(TAG, "Failed to allocate SV2 extended job metadata");
        free(next_job->jobid);
        free(next_job->extranonce2);
        free(next_job);
        return false;
    }

    if (!GLOBAL_STATE->ASIC_initalized || !stratum_v1_transport_guard_job_matches(&GLOBAL_STATE->v2_transport_guard, next_job->v2_connection_generation)) {
        if (!GLOBAL_STATE->ASIC_initalized) ESP_LOGW(TAG, "ASIC unavailable during job handoff");
        else ESP_LOGD(TAG, "Superseded work dropped before UART");
        free(next_job->jobid);
        free(next_job->extranonce2);
        free(next_job);
        return false;
    }

    return ASIC_send_work(GLOBAL_STATE, next_job);
}
