#include "sv2_clock.h"
#include "fresh_work.h"
#include <inttypes.h>
#include "esp_log.h"
#include "esp_transport.h"
#include "esp_transport_tcp.h"
#include <lwip/sockets.h>
#include "esp_timer.h"
#include "system.h"
#include "global_state.h"
#include "stratum_v2_task.h"
#include "stratum_v2_probe.h"
#include "stratum_socket.h"
#include "stratum_work_gate.h"
#include "protocol_coordinator.h"
#include "connect.h"
#include "sv2_protocol.h"
#include "sv2_noise.h"
#include "mining.h"
#include "mining_target.h"
#include "stratum_api.h"
#include "work_queue.h"
#include "utils.h"
#include "libbase58.h"
#include "device_config.h"
#include "coinbase_decoder.h"
#include "esp_heap_caps.h"

#include <string.h>
#include <stdlib.h>

#define MAX_RETRY_ATTEMPTS 3
#define TRANSPORT_TIMEOUT_MS 5000
#define SV2_SETUP_REPLY_TIMEOUT_US INT64_C(10000000)
#define SV2_PROBE_WORK_TIMEOUT_US INT64_C(8000000)
#define SV2_CLOCK_WAIT_MS 10000
#define SV2_CLOCK_POLL_MS 100
#define SV2_MAX_FRAME_SIZE 8192

typedef struct {
    sv2_conn_t *conn;
    esp_transport_handle_t transport;
    sv2_noise_ctx_t *noise;
    uint8_t *buffer;
    work_item *work;
} stratum_v2_prepared_t;

static const char *TAG = "stratum_v2_task";

// Wait before opening a socket: a pending clock is a local prerequisite,
// not a pool connection failure. The caller handles cancellation/fallback.
static esp_err_t stratum_v2_wait_for_clock(void)
{
    if (sv2_clock_now()) return ESP_OK;
    esp_err_t err = sv2_clock_start();
    if (err != ESP_OK) return err;

    const int64_t deadline_us = esp_timer_get_time() + INT64_C(1000) * SV2_CLOCK_WAIT_MS;
    while (!protocol_coordinator_v2_should_shutdown() && wifi_is_connected()) {
        if (sv2_clock_now()) return ESP_OK;
        if (esp_timer_get_time() >= deadline_us) return ESP_ERR_TIMEOUT;
        vTaskDelay(pdMS_TO_TICKS(SV2_CLOCK_POLL_MS));
    }
    return ESP_ERR_INVALID_STATE;
}

// Only explicit, recognized configuration refusals skip identical retries.
// Transport/Noise failures and unknown pool codes retain the normal retry budget.
static const char *channel_refusal(bool opening, uint32_t requested, const uint8_t *buf, unsigned len,
                                   bool *config_error, char reason[96])
{
    uint32_t detail;
    char code[64];
    if (sv2_parse_connection_error(buf, len, &detail, code, sizeof(code)) < 0 ||
        (opening && detail != requested)) return "Malformed or unmatched channel rejection";
    *config_error = opening ? (!strcmp(code,"invalid-user-identity") || !strcmp(code,"unknown-user") ||
                               !strcmp(code,"invalid-user") || !strcmp(code,"max-target-out-of-range"))
                            : ((requested & detail) != 0 || !strcmp(code,"protocol-version-mismatch") ||
                               !strcmp(code,"unsupported-protocol"));
    snprintf(reason, 96, "%s: %s", opening ? "OpenMiningChannel" : "SetupConnection", code);
    return reason;
}

// Load authority pubkey from NVS (base58-encoded) into 32-byte buffer.
// SV2 format: base58check(0x0001_LE + 32_byte_xonly_pubkey)
// Decoded: 2-byte version + 32-byte pubkey + 4-byte checksum = 38 bytes
// Returns true if a valid base58 pubkey was decoded.
static bool stratum_v2_load_authority_pubkey(GlobalState *GLOBAL_STATE, uint8_t out[32], bool use_fallback)
{
    uint16_t pool_idx = use_fallback ? GLOBAL_STATE->SYSTEM_MODULE.secondary_pool_index
                                    : GLOBAL_STATE->SYSTEM_MODULE.primary_pool_index;
    const char *b58_key = GLOBAL_STATE->SYSTEM_MODULE.pools[pool_idx].sv2_authority_pubkey;
    if (!b58_key || strlen(b58_key) == 0) {
        return false;
    }

    uint8_t decoded[64];
    size_t decoded_len = sizeof(decoded);

    if (!b58tobin(decoded, &decoded_len, b58_key, 0)) {
        ESP_LOGE(TAG, "Failed to decode base58 authority pubkey");
        return false;
    }

    // base58check = 2-byte version + 32-byte pubkey + 4-byte checksum = 38 bytes
    if (decoded_len != 38) {
        ESP_LOGE(TAG, "Invalid decoded length: %zu (expected 38)", decoded_len);
        return false;
    }

    // b58tobin right-aligns data in the buffer
    uint8_t *data = decoded + (sizeof(decoded) - decoded_len);

    // Verify version (0x0001 in little-endian)
    if (data[0] != 0x01 || data[1] != 0x00) {
        ESP_LOGE(TAG, "Invalid key version: 0x%02x%02x (expected 0x0100)", data[1], data[0]);
        return false;
    }

    uint8_t checksum_hash[32];
    if (!double_sha256_bin_checked(data, decoded_len - 4, checksum_hash) ||
        memcmp(data + decoded_len - 4, checksum_hash, 4) != 0) {
        ESP_LOGE(TAG, "Invalid authority pubkey checksum");
        return false;
    }

    memcpy(out, data + 2, 32);

    ESP_LOGI(TAG, "Successfully decoded base58 authority pubkey");
    return true;
}

static sv2_channel_type_t sv2_select_channel_type(GlobalState *GLOBAL_STATE, bool use_fallback)
{
    uint16_t pool_idx = use_fallback ? GLOBAL_STATE->SYSTEM_MODULE.secondary_pool_index
                                    : GLOBAL_STATE->SYSTEM_MODULE.primary_pool_index;
    sv2_channel_type_t type = SV2_CHANNEL_EXTENDED;  // default, and forced for BM1397
    sv2_channel_type_t parsed = GLOBAL_STATE->SYSTEM_MODULE.pools[pool_idx].sv2_channel_type;
    if (parsed == SV2_CHANNEL_STANDARD) {
        if (GLOBAL_STATE->DEVICE_CONFIG.family.asic.id != BM1397) {
            type = SV2_CHANNEL_STANDARD;
        }
    } else if (parsed == SV2_CHANNEL_EXTENDED) {
        type = SV2_CHANNEL_EXTENDED;
    }
    return type;
}

static bool active_job_id_seen(const sv2_conn_t *conn, uint32_t job_id)
{
    for (int i = 0; i < conn->active_job_ids_count; i++) {
        if (conn->active_job_ids[i] == job_id) return true;
    }
    return false;
}

static void add_active_job_id(uint32_t *active_job_ids, int *count, uint32_t job_id)
{
    if (*count < SV2_MAX_ACTIVE_JOB_IDS) {
        active_job_ids[*count] = job_id;
        (*count)++;
    } else {
        for (int i = 1; i < SV2_MAX_ACTIVE_JOB_IDS; i++) {
            active_job_ids[i - 1] = active_job_ids[i];
        }
        active_job_ids[SV2_MAX_ACTIVE_JOB_IDS - 1] = job_id;
    }
}

static void clear_active_job_ids(uint32_t *active_job_ids, int *count)
{
    memset(active_job_ids, 0, sizeof(uint32_t) * SV2_MAX_ACTIVE_JOB_IDS);
    *count = 0;
}

static void stratum_v2_reset_connection(GlobalState *GLOBAL_STATE)
{
    // Retire first: an encrypted share may still be sending on a leased
    // transport. Retire shuts the socket down and waits for that lease before
    // the Noise keys and connection state can be released.
    stratum_v1_transport_guard_retire(&GLOBAL_STATE->v2_transport_guard);
    if (GLOBAL_STATE->sv2_noise_ctx) {
        sv2_noise_destroy(GLOBAL_STATE->sv2_noise_ctx); GLOBAL_STATE->sv2_noise_ctx = NULL;
    }
    if (GLOBAL_STATE->sv2_conn && GLOBAL_STATE->sv2_conn->credited_batches) {
        sv2_conn_t *conn = GLOBAL_STATE->sv2_conn;
        ESP_LOGI(TAG, "SV2 credited difficulty final channel=%" PRIu32 " batches=%" PRIu32 " sum=%" PRIu64 " saturated=%d",
                 conn->channel_id, conn->credited_batches, conn->credited_difficulty, conn->credited_overflow);
        conn->credited_batches = 0;
        conn->credited_difficulty = 0;
        conn->credited_overflow = false;
    }
    if (GLOBAL_STATE->sv2_conn) for (int i = 0; i < SV2_PENDING_JOBS_SIZE; i++) {
        sv2_ext_job_free(GLOBAL_STATE->sv2_conn->ext_pending_jobs[i]);
        GLOBAL_STATE->sv2_conn->ext_pending_jobs[i] = NULL;
    }
    SYSTEM_clean_jobs_queue(GLOBAL_STATE);
}

void stratum_v2_close_connection(GlobalState *GLOBAL_STATE)
{
    ESP_LOGE(TAG, "Shutting down SV2 connection and restarting...");
    stratum_v2_reset_connection(GLOBAL_STATE);
    vTaskDelay(1000 / portTICK_PERIOD_MS);
}

// Track per-share submit timestamps for response time measurement.
// SubmitShares.Success can batch-acknowledge multiple shares via its
// last_sequence_number field, so we key the submit time by sequence number
// (ring buffer) and measure against the specific share being acknowledged
// rather than just the most recent submit.
#define SV2_SUBMIT_TIMING_SLOTS 1024
static int64_t stratum_v2_submit_time_us[SV2_SUBMIT_TIMING_SLOTS] = {0};
static uint32_t stratum_v2_submit_ids[SV2_SUBMIT_TIMING_SLOTS];
// One writer with a transport lease. Zero means the ACK raced the write
// or this slot has no completion. Preserve the original dashboard timer.
static uint32_t tx_elapsed[SV2_SUBMIT_TIMING_SLOTS];
static bool stratum_v2_error_seen[SV2_SUBMIT_TIMING_SLOTS];

// Shares submitted but not yet resolved by the pool (rises while it batches acks).
static void stratum_v2_update_pending_shares(GlobalState *GLOBAL_STATE)
{
    sv2_conn_t *conn = GLOBAL_STATE->sv2_conn;
    if (!conn) {
        GLOBAL_STATE->SYSTEM_MODULE.shares_pending = 0;
        return;
    }
    uint32_t pending = (conn->sequence_number > conn->resolved_shares)
                           ? (conn->sequence_number - conn->resolved_shares)
                           : 0;
    GLOBAL_STATE->SYSTEM_MODULE.shares_pending = (uint16_t)(pending > UINT16_MAX ? UINT16_MAX : pending);
}

// Timestamp a submitted share (for response-time measurement) and refresh pending.
static void stratum_v2_track_submit(GlobalState *GLOBAL_STATE, uint32_t sequence_number)
{
    __atomic_store_n(&tx_elapsed[sequence_number % SV2_SUBMIT_TIMING_SLOTS], 0, __ATOMIC_RELAXED);
    stratum_v2_error_seen[sequence_number % SV2_SUBMIT_TIMING_SLOTS] = false;
    stratum_v2_submit_ids[sequence_number % SV2_SUBMIT_TIMING_SLOTS] = sequence_number;
    stratum_v2_submit_time_us[sequence_number % SV2_SUBMIT_TIMING_SLOTS] = esp_timer_get_time();
    stratum_v2_update_pending_shares(GLOBAL_STATE);
}

int stratum_v2_submit_leased(GlobalState *state, esp_transport_handle_t transport, uint32_t generation, bool extended,
                                uint32_t job_id, uint32_t nonce, uint32_t ntime, uint32_t version,
                                const uint8_t *extranonce, uint8_t extranonce_len, uint64_t *sent_us)
{
    if (sent_us) *sent_us = 0;
    // The lease pins the transport and Noise context until the send finishes.
    // In particular, never hold the connection mutex across a socket write:
    // the RX task needs it to account for pool replies and install new jobs.
    if (!transport) return -1;
    unsigned slot = 0;
    int64_t started = 0, write_start = 0;
    uint8_t buf[SV2_FRAME_HEADER_SIZE + 24 + 1 + 32];
    sv2_noise_ctx_t *noise_ctx = NULL;
    int len = -1;
    stratum_v1_transport_guard_lock(&state->v2_transport_guard);
    if (stratum_v1_transport_guard_matches_locked(&state->v2_transport_guard, generation) &&
        state->sv2_conn && state->sv2_noise_ctx && state->sv2_conn->channel_opened &&
        (extended == (state->sv2_conn->channel_type == SV2_CHANNEL_EXTENDED)) &&
        state->sv2_conn->sequence_number != UINT32_MAX) {
        sv2_conn_t *conn = state->sv2_conn;
        uint32_t sequence_number = conn->sequence_number;
        len = extended
            ? sv2_build_submit_shares_extended(buf, sizeof(buf), conn->channel_id,
                sequence_number, job_id, nonce, ntime, version, extranonce, extranonce_len)
            : sv2_build_submit_shares_standard(buf, sizeof(buf), conn->channel_id,
                sequence_number, job_id, nonce, ntime, version);
        if (len >= 0) {
            conn->sequence_number++;
            stratum_v2_track_submit(state, sequence_number);
            slot = sequence_number % SV2_SUBMIT_TIMING_SLOTS;
            started = stratum_v2_submit_time_us[slot];
            noise_ctx = state->sv2_noise_ctx;
        }
    }
    stratum_v1_transport_guard_unlock(&state->v2_transport_guard);
    const int64_t encrypt_start = esp_timer_get_time();
    int ret = len >= 0 ? sv2_noise_send_timed(noise_ctx, transport, buf, len, &write_start) : STRATUM_WRITE_DISCARDED;
    int64_t done = esp_timer_get_time();
    if (!ret && sent_us && done >= 0) *sent_us = (uint64_t)done;
    if (!ret && done >= started && done - started < UINT32_MAX)
        __atomic_store_n(&tx_elapsed[slot], (uint32_t)(done - started) + 1, __ATOMIC_RELEASE);
    if (len >= 0 && ret < 0) stratum_v1_transport_guard_interrupt(&state->v2_transport_guard);
    stratum_v1_transport_guard_release(&state->v2_transport_guard);
    // Single sender owns these counters. Never log while leasing a socket.
    if (!ret && encrypt_start >= started && write_start >= encrypt_start && done >= write_start) {
        static uint32_t n;
        static uint64_t pre_max, crypto_max, write_max;
        uint64_t pre = encrypt_start - started, crypto = write_start - encrypt_start, write_us = done - write_start;
        if (crypto > crypto_max) crypto_max = crypto;
        if (pre > pre_max) pre_max = pre;
        if (write_us > write_max) write_max = write_us;
        if (++n == 128) {
            ESP_LOGI(TAG, "SV2 TX n=128 precrypto_max=%" PRIu64 "us encrypt_max=%" PRIu64 "us write_max=%" PRIu64 "us", pre_max, crypto_max, write_max);
            n = 0; pre_max = crypto_max = write_max = 0;
        }
    }
    return ret;
}
static void snapshot_v2_context(GlobalState *state, const sv2_conn_t *conn, bool clean, bool allows_rolling,
                                sv2_job_context_t *ctx)
{
    stratum_v1_transport_guard_lock(&state->v2_transport_guard);
    ctx->generation = clean ? stratum_v1_transport_guard_advance_work_locked(&state->v2_transport_guard)
                            : stratum_v1_transport_guard_generation_locked(&state->v2_transport_guard);
    stratum_v1_transport_guard_unlock(&state->v2_transport_guard);
    ctx->version_mask = sv2_job_version_mask(conn, STRATUM_DEFAULT_VERSION_MASK, allows_rolling);
    memcpy(ctx->target, conn->target, 32);
    if (clean) SYSTEM_clean_jobs_queue(state);
}

static void stratum_v2_publish_work(GlobalState *state, sv2_conn_t *conn, work_item *item)
{
    uint32_t ntime;
    if (item->kind == WORK_V2_STANDARD) {
        sv2_job_t *job = item->data;
        snapshot_v2_context(state, conn, job->clean_jobs, true, &job->context);
        ntime = job->ntime;
    } else {
        sv2_ext_job_t *job = item->data;
        snapshot_v2_context(state, conn, job->clean_jobs, job->version_rolling_allowed, &job->context);
        ntime = job->ntime;
    }
    queue_enqueue_latest(&state->stratum_queue, item);
    state->SYSTEM_MODULE.work_received++;
    conn->has_queued_work = true;
    SYSTEM_notify_new_ntime(state, ntime);
}

static void stratum_v2_deliver_work(GlobalState *state, sv2_conn_t *conn, work_item **staged,
                                    work_item *item, uint32_t job_id, bool clean, int64_t received_us)
{
    if (!item) return;
    if (clean) clear_active_job_ids(conn->active_job_ids, &conn->active_job_ids_count);
    add_active_job_id(conn->active_job_ids, &conn->active_job_ids_count, job_id);
    item->received_us = received_us;
    if (staged) *staged = item;
    else stratum_v2_publish_work(state, conn, item);
}

static void stratum_v2_enqueue_job(GlobalState *GLOBAL_STATE, sv2_conn_t *conn,
                                   uint32_t job_id, uint32_t version,
                                   const uint8_t merkle_root[32], const uint8_t prev_hash[32],
                                   uint32_t ntime, uint32_t nbits, bool clean_jobs, work_item **staged, int64_t received_us)
{
    if (!clean_jobs && active_job_id_seen(conn, job_id)) return;
    sv2_job_t *job = malloc(sizeof(sv2_job_t));
    if (!job) {
        ESP_LOGE(TAG, "Failed to allocate sv2_job_t");
        return;
    }

    job->job_id = job_id;
    job->version = version;
    memcpy(job->merkle_root, merkle_root, 32);
    memcpy(job->prev_hash, prev_hash, 32);
    job->ntime = ntime;
    job->nbits = nbits;
    job->clean_jobs = clean_jobs;

    job->context = (sv2_job_context_t){0};
    work_item *item = work_item_create(WORK_V2_STANDARD, job, free);
    if (!item) { free(job); return; }
    stratum_v2_deliver_work(GLOBAL_STATE, conn, staged, item, job_id, clean_jobs, received_us);
}

// Enqueue an sv2_ext_job_t onto the stratum queue (extended channels)
static void stratum_v2_enqueue_ext_job(GlobalState *GLOBAL_STATE, sv2_conn_t *conn,
                                        sv2_ext_job_t *job, work_item **staged, int64_t received_us)
{
    if (!job->clean_jobs && active_job_id_seen(conn, job->job_id)) {
        sv2_ext_job_free(job);
        return;
    }
    work_item *item = work_item_create(WORK_V2_EXTENDED, job, (void (*)(void *))sv2_ext_job_free);
    if (!item) { sv2_ext_job_free(job); return; }
    stratum_v2_deliver_work(GLOBAL_STATE, conn, staged, item, job->job_id, job->clean_jobs, received_us);
}

// Decode coinbase from extended job prefix/suffix by converting to hex and reusing V1 decoder
void stratum_v2_decode_coinbase(GlobalState *GLOBAL_STATE, const sv2_ext_job_t *job)
{
    bool use_fallback = GLOBAL_STATE->SYSTEM_MODULE.is_using_fallback;
    uint16_t pool_idx = use_fallback ? GLOBAL_STATE->SYSTEM_MODULE.secondary_pool_index
                                     : GLOBAL_STATE->SYSTEM_MODULE.primary_pool_index;
    bool decode_coinbase = GLOBAL_STATE->SYSTEM_MODULE.pools[pool_idx].decode_coinbase_tx;

    // Check for BIP141 SegWit marker/flag in prefix (bytes[4]==0x00, bytes[5]!=0x00).
    // Some SV2 pools send the coinbase in witness format; the V1 decoder expects
    // non-witness format, so strip the 2-byte marker+flag if present.
    const uint8_t *prefix = job->coinbase_prefix;
    uint16_t prefix_len = job->coinbase_prefix_len;
    uint8_t *stripped_prefix = NULL;

    if (prefix_len > 5 && prefix[4] == 0x00 && prefix[5] != 0x00) {
        ESP_LOGD(TAG, "Stripping BIP141 marker/flag from coinbase prefix");
        prefix_len -= 2;
        stripped_prefix = malloc(prefix_len);
        if (!stripped_prefix) {
            ESP_LOGE(TAG, "Failed to allocate stripped prefix");
            return;
        }
        memcpy(stripped_prefix, prefix, 4);              // version
        memcpy(stripped_prefix + 4, prefix + 6, prefix_len - 4); // skip marker+flag
        prefix = stripped_prefix;
    }

    // Convert binary prefix/suffix/extranonce to hex strings for the V1 decoder
    char *coinbase_1_hex = malloc(prefix_len * 2 + 1);
    char *coinbase_2_hex = malloc(job->coinbase_suffix_len * 2 + 1);
    char *extranonce1_hex = malloc(job->context.extranonce_prefix_len * 2 + 1);
    if (!coinbase_1_hex || !coinbase_2_hex || !extranonce1_hex) {
        ESP_LOGE(TAG, "Failed to allocate hex buffers for coinbase decode");
        free(coinbase_1_hex);
        free(coinbase_2_hex);
        free(extranonce1_hex);
        free(stripped_prefix);
        return;
    }

    bin2hex(prefix, prefix_len,
            coinbase_1_hex, prefix_len * 2 + 1);
    bin2hex(job->coinbase_suffix, job->coinbase_suffix_len,
            coinbase_2_hex, job->coinbase_suffix_len * 2 + 1);
    bin2hex(job->context.extranonce_prefix, job->context.extranonce_prefix_len,
            extranonce1_hex, job->context.extranonce_prefix_len * 2 + 1);
    free(stripped_prefix);

    // SV2 spec: extranonce_size is the miner's rollable portion (not total)
    int extranonce2_len = job->context.extranonce_size;

    // Build a temporary mining_notify for the existing V1 decoder
    mining_notify notify = {
        .coinbase_1 = coinbase_1_hex,
        .coinbase_2 = coinbase_2_hex,
        .target = job->nbits,
    };

    mining_notification_result_t *result = heap_caps_malloc(sizeof(mining_notification_result_t),
                                                            MALLOC_CAP_SPIRAM);
    if (!result) {
        ESP_LOGE(TAG, "Failed to allocate coinbase decode result");
        free(coinbase_1_hex);
        free(coinbase_2_hex);
        free(extranonce1_hex);
        return;
    }
    memset(result, 0, sizeof(mining_notification_result_t));

    const char *user = GLOBAL_STATE->SYSTEM_MODULE.pools[pool_idx].user;

    esp_err_t err = coinbase_process_notification(&notify, extranonce1_hex, extranonce2_len,
                                                   user, decode_coinbase, result);
    free(coinbase_1_hex);
    free(coinbase_2_hex);
    free(extranonce1_hex);

    if (err != ESP_OK) {
        // Log first bytes of prefix for debugging format issues
        char prefix_hex[13] = {0}; // 6 bytes = 12 hex chars + null
        bin2hex(job->coinbase_prefix,
                job->coinbase_prefix_len < 6 ? job->coinbase_prefix_len : 6,
                prefix_hex, sizeof(prefix_hex));
        ESP_LOGE(TAG, "Failed to decode extended job coinbase (err=0x%x, prefix_len=%u, "
                 "suffix_len=%u, en_prefix_len=%u, en_size=%u, prefix_start=%s)",
                 err, job->coinbase_prefix_len, job->coinbase_suffix_len,
                 job->context.extranonce_prefix_len, job->context.extranonce_size, prefix_hex);
        free(result);
        return;
    }

    if (result->block_height != 0 && (uint32_t)GLOBAL_STATE->block_height != result->block_height) {
        ESP_LOGI(TAG, "Block height %d", result->block_height);
        GLOBAL_STATE->block_height = result->block_height;
    }

    if (result->scriptsig) {
        if (strcmp(result->scriptsig, GLOBAL_STATE->scriptsig) != 0) {
            ESP_LOGD(TAG, "Scriptsig: %s", result->scriptsig);
            strncpy(GLOBAL_STATE->scriptsig, result->scriptsig, sizeof(GLOBAL_STATE->scriptsig) - 1);
            GLOBAL_STATE->scriptsig[sizeof(GLOBAL_STATE->scriptsig) - 1] = '\0';
        }
        free(result->scriptsig);
    }

    if (result->output_count > MAX_COINBASE_TX_OUTPUTS) {
        result->output_count = MAX_COINBASE_TX_OUTPUTS;
    }

    GLOBAL_STATE->coinbase_value_total_satoshis = result->total_value_satoshis;
    if (result->decode_coinbase_tx)
        ESP_LOGD(TAG, "Decoded Coinbase outputs: %d", result->output_count);

    if (result->output_count != GLOBAL_STATE->coinbase_output_count ||
        memcmp(result->outputs, GLOBAL_STATE->coinbase_outputs,
               sizeof(coinbase_output_t) * result->output_count) != 0) {

        GLOBAL_STATE->coinbase_output_count = result->output_count;
        memcpy(GLOBAL_STATE->coinbase_outputs, result->outputs,
               sizeof(coinbase_output_t) * result->output_count);
        GLOBAL_STATE->coinbase_value_user_satoshis = result->user_value_satoshis;
        for (int i = 0; i < result->output_count; i++) {
            if (result->outputs[i].value_satoshis > 0) {
                if (result->outputs[i].is_user_output) {
                    ESP_LOGI(TAG, "  Output %d: %s (%llu sat) (Your payout address)",
                             i, result->outputs[i].address, result->outputs[i].value_satoshis);
                } else {
                    ESP_LOGI(TAG, "  Output %d: %s (%llu sat)",
                             i, result->outputs[i].address, result->outputs[i].value_satoshis);
                }
            } else {
                ESP_LOGI(TAG, "  Output %d: %s", i, result->outputs[i].address);
            }
        }
    }

    free(result);
}

// At most eight slots, with the usual ID modulo slot checked first. ID low
// bits are not unique. Reuse an exact match before evicting any other job.
static int pending_slot(sv2_conn_t *c, uint32_t id, bool extended, bool insert)
{
    unsigned base = id % SV2_PENDING_JOBS_SIZE;
    int empty = -1;
    for (unsigned i = 0; i < SV2_PENDING_JOBS_SIZE; ++i) {
        unsigned n = (base + i) % SV2_PENDING_JOBS_SIZE;
        bool used = extended ? c->ext_pending_jobs[n] != NULL : c->pending_jobs[n].valid;
        if (!used) { if (empty < 0) empty = n; }
        else if ((extended ? c->ext_pending_jobs[n]->job_id : c->pending_jobs[n].job_id) == id) return (int)n;
    }
    if (!insert) return -1;
    if (empty >= 0) return empty;
    return c->pending_victim++ % SV2_PENDING_JOBS_SIZE;
}

// Handle NewExtendedMiningJob message
static void stratum_v2_handle_new_extended_mining_job(GlobalState *GLOBAL_STATE, sv2_conn_t *conn,
                                                       const uint8_t *payload, uint32_t len, work_item **staged, int64_t received_us)
{
    uint32_t channel_id;
    sv2_ext_job_t *job = sv2_parse_new_extended_mining_job(payload, len, &channel_id);
    if (!job) {
        ESP_LOGE(TAG, "Failed to parse NewExtendedMiningJob");
        return;
    }
    if (conn->channel_type != SV2_CHANNEL_EXTENDED || !sv2_channel_matches(conn, channel_id, true)) {
        sv2_ext_job_free(job);
        return;
    }

    ESP_LOGD(TAG, "New extended mining job: id=%lu, version=%08lx, merkle_branches=%d, "
             "coinbase_prefix=%u, coinbase_suffix=%u, future=%s",
             job->job_id, job->version, job->merkle_path_count,
             job->coinbase_prefix_len, job->coinbase_suffix_len,
             job->ntime > 0 ? "no" : "yes");

    sv2_bind_job_extranonce(conn, job);
    int slot = job->ntime && conn->has_prev_hash ? -1 : pending_slot(conn, job->job_id, true, true);

    if (job->ntime > 0) {
        // Has min_ntime — this is a current job
        if (conn->has_prev_hash) {
            memcpy(job->prev_hash, conn->prev_hash, 32);
            job->nbits = conn->prev_hash_nbits;
            job->clean_jobs = false;
            stratum_v2_enqueue_ext_job(GLOBAL_STATE, conn, job, staged, received_us);
        } else {
            // Store as pending until we get SetNewPrevHash
            if (conn->ext_pending_jobs[slot]) {
                sv2_ext_job_free(conn->ext_pending_jobs[slot]);
            }
            conn->ext_pending_jobs[slot] = job;
        }
    } else {
        // Future job — store in pending ring
        if (conn->ext_pending_jobs[slot]) {
            sv2_ext_job_free(conn->ext_pending_jobs[slot]);
        }
        conn->ext_pending_jobs[slot] = job;
    }
}

// Handle NewMiningJob message
static void stratum_v2_handle_new_mining_job(GlobalState *GLOBAL_STATE, sv2_conn_t *conn,
                                             const uint8_t *payload, uint32_t len, work_item **staged, int64_t received_us)
{
    uint32_t channel_id, job_id, version, min_ntime;
    bool has_min_ntime;
    uint8_t merkle_root[32];

    if (sv2_parse_new_mining_job(payload, len, &channel_id, &job_id,
                                 &has_min_ntime, &min_ntime,
                                 &version, merkle_root) != 0) {
        ESP_LOGE(TAG, "Failed to parse NewMiningJob");
        return;
    }
    if (conn->channel_type != SV2_CHANNEL_STANDARD || !sv2_channel_matches(conn, channel_id, false)) return;

    ESP_LOGD(TAG, "New mining job: id=%lu, version=%08lx, future=%s",
             job_id, version, has_min_ntime ? "no" : "yes");

    int slot = has_min_ntime && conn->has_prev_hash ? -1 : pending_slot(conn, job_id, false, true);

    if (has_min_ntime) {
        if (conn->has_prev_hash) {
            stratum_v2_enqueue_job(GLOBAL_STATE, conn, job_id, version, merkle_root,
                                   conn->prev_hash, min_ntime,
                                   conn->prev_hash_nbits, false, staged, received_us);
        } else {
            conn->pending_jobs[slot].job_id = job_id;
            conn->pending_jobs[slot].version = version;
            memcpy(conn->pending_jobs[slot].merkle_root, merkle_root, 32);
            conn->pending_jobs[slot].valid = true;
        }
    } else {
        conn->pending_jobs[slot].job_id = job_id;
        conn->pending_jobs[slot].version = version;
        memcpy(conn->pending_jobs[slot].merkle_root, merkle_root, 32);
        conn->pending_jobs[slot].valid = true;
    }
}

static void stratum_v2_report_network_target(GlobalState *state, uint32_t nbits)
{
    const double difficulty = networkDifficulty(nbits);
    state->network_nonce_diff = difficulty >= 0x1p64 ? UINT64_MAX : (uint64_t)difficulty;
    suffixString(state->network_nonce_diff, state->network_diff_string, DIFF_STRING_SIZE, 0);
}

// Handle SetNewPrevHash message
static void stratum_v2_handle_set_new_prev_hash(GlobalState *GLOBAL_STATE, sv2_conn_t *conn,
                                                 const uint8_t *payload, uint32_t len, work_item **staged, int64_t received_us)
{
    uint32_t channel_id, job_id, min_ntime, nbits;
    uint8_t prev_hash[32];

    if (sv2_parse_set_new_prev_hash(payload, len, &channel_id, &job_id,
                                     prev_hash, &min_ntime, &nbits) != 0) {
        ESP_LOGE(TAG, "Failed to parse SetNewPrevHash");
        return;
    }

    if (!sv2_channel_matches(conn, channel_id, true)) return;
    uint8_t block_target[32];
    if (!min_ntime || !mining_target_from_compact(nbits, block_target)) {
        ESP_LOGW(TAG, "Invalid timestamp or target in SetNewPrevHash; ignoring");
        return;
    }
    if (conn->has_prev_hash && conn->activation_job_id == job_id &&
        conn->prev_hash_nbits == nbits && conn->prev_hash_ntime == min_ntime &&
        !memcmp(conn->prev_hash, prev_hash, sizeof(prev_hash)) && active_job_id_seen(conn, job_id)) return;
    conn->activation_job_id = job_id;
    conn->has_queued_work = false;
    ESP_LOGD(TAG, "New prev_hash: job_id=%lu, ntime=%lu, nbits=%08lx", job_id, min_ntime, nbits);

    if (!staged) {
        stratum_v1_transport_guard_lock(&GLOBAL_STATE->v2_transport_guard);
        stratum_v1_transport_guard_advance_work_locked(&GLOBAL_STATE->v2_transport_guard);
        stratum_v1_transport_guard_unlock(&GLOBAL_STATE->v2_transport_guard);
        SYSTEM_clean_jobs_queue(GLOBAL_STATE);
    }
    clear_active_job_ids(conn->active_job_ids, &conn->active_job_ids_count);

    memcpy(conn->prev_hash, prev_hash, 32);
    conn->prev_hash_ntime = min_ntime;
    conn->prev_hash_nbits = nbits;
    bool extended = conn->channel_type == SV2_CHANNEL_EXTENDED;
    int slot = pending_slot(conn, job_id, extended, false);
    const bool standard_match = !extended && slot >= 0;
    const bool extended_match = extended && slot >= 0;
    conn->has_prev_hash = !staged || standard_match || extended_match;

    // Resolve standard channel pending jobs
    if (standard_match) {
        stratum_v2_enqueue_job(GLOBAL_STATE, conn, job_id,
                               conn->pending_jobs[slot].version,
                               conn->pending_jobs[slot].merkle_root,
                               prev_hash, min_ntime, nbits, false, staged, received_us);
        conn->pending_jobs[slot].valid = false;
    }

    // Resolve extended channel pending jobs
    if (extended_match) {
        sv2_ext_job_t *ext_job = conn->ext_pending_jobs[slot];
        conn->ext_pending_jobs[slot] = NULL;
        memcpy(ext_job->prev_hash, prev_hash, 32);
        ext_job->ntime = min_ntime;
        ext_job->nbits = nbits;
        ext_job->clean_jobs = false;
        stratum_v2_enqueue_ext_job(GLOBAL_STATE, conn, ext_job, staged, received_us);
    }

    for (int i = 0; i < SV2_PENDING_JOBS_SIZE; i++) {
        conn->pending_jobs[i].valid = false;
        sv2_ext_job_free(conn->ext_pending_jobs[i]); conn->ext_pending_jobs[i] = NULL;
    }
    if (!staged) stratum_v2_report_network_target(GLOBAL_STATE, nbits);
}

static void stratum_v2_report_pool_target(GlobalState *state, const sv2_conn_t *conn)
{
    double pdiff = hash_to_pdiff(conn->target);
    ESP_LOGI(TAG, "Set pool difficulty: %g", pdiff);
    state->pool_difficulty = pdiff;
    state->new_set_mining_difficulty_msg = true;
}

// Handle SetTarget message
static void stratum_v2_handle_set_target(GlobalState *GLOBAL_STATE, sv2_conn_t *conn,
                                         const uint8_t *payload, uint32_t len, bool probing)
{
    uint32_t channel_id;
    uint8_t max_target[32];

    if (sv2_parse_set_target(payload, len, &channel_id, max_target) != 0) {
        ESP_LOGE(TAG, "Failed to parse SetTarget");
        return;
    }

    if (!sv2_channel_matches(conn, channel_id, true)) return;
    memcpy(conn->target, max_target, 32);
    if (!probing) stratum_v2_report_pool_target(GLOBAL_STATE, conn);
}

static bool stratum_v2_dispatch_work(GlobalState *state, sv2_conn_t *conn,
                                     const sv2_frame_header_t *hdr, const uint8_t *payload,
                                     work_item **staged)
{
    if (hdr->extension_type & ~SV2_CHANNEL_MSG_FLAG) return true;
    switch (hdr->msg_type) {
    case SV2_MSG_NEW_MINING_JOB:
        stratum_v2_handle_new_mining_job(state, conn, payload, hdr->msg_length, staged, esp_timer_get_time());
        break;
    case SV2_MSG_NEW_EXTENDED_MINING_JOB:
        stratum_v2_handle_new_extended_mining_job(state, conn, payload, hdr->msg_length, staged, esp_timer_get_time());
        break;
    case SV2_MSG_SET_NEW_PREV_HASH:
        stratum_v2_handle_set_new_prev_hash(state, conn, payload, hdr->msg_length, staged, esp_timer_get_time());
        break;
    case SV2_MSG_SET_TARGET:
        stratum_v2_handle_set_target(state, conn, payload, hdr->msg_length, staged != NULL);
        break;
    case SV2_MSG_SET_EXTRANONCE_PREFIX:
        if (sv2_apply_set_extranonce_prefix(conn, payload, hdr->msg_length) < 0)
            ESP_LOGW(TAG, "Malformed SetExtranoncePrefix ignored");
        break;
    case SV2_MSG_SET_GROUP_CHANNEL:
        if (conn->channel_type == SV2_CHANNEL_EXTENDED &&
            sv2_apply_set_group_channel(conn, payload, hdr->msg_length) < 0)
            ESP_LOGW(TAG, "Malformed SetGroupChannel ignored");
        break;
    default:
        return false;
    }
    return true;
}

static bool stratum_v2_channel_closed(const sv2_conn_t *conn, const sv2_frame_header_t *hdr,
                                      const uint8_t *payload)
{
    if (hdr->msg_type != SV2_MSG_CLOSE_CHANNEL || hdr->extension_type != SV2_CHANNEL_MSG_FLAG) return false;
    uint32_t channel_id;
    char reason[256];
    if (sv2_parse_connection_error(payload, hdr->msg_length, &channel_id, reason, sizeof(reason)) != 0 ||
        !sv2_channel_matches(conn, channel_id, true)) return false;
    ESP_LOGW(TAG, "Pool closed SV2 channel: %s", reason);
    return true;
}

static void stratum_v2_destroy_transport(esp_transport_handle_t transport)
{
    esp_transport_close(transport);
    esp_transport_destroy(transport);
}

static esp_transport_handle_t v2_new_transport(void *unused)
{
    (void)unused;
    return esp_transport_tcp_init();
}

static esp_transport_handle_t stratum_v2_connect(const PoolConfig *pool)
{
    return stratum_socket_connect_pool(pool->url, pool->port, TRANSPORT_TIMEOUT_MS, v2_new_transport, NULL, NULL);
}

// The same negotiation is used for ordinary connections and standby probes.
// It only edits the private connection. The caller publishes it afterwards.
static const char *stratum_v2_open_channel(const GlobalState *state, const PoolConfig *pool,
                                           sv2_conn_t *conn, sv2_noise_ctx_t *noise,
                                           esp_transport_handle_t transport, uint8_t *buf, bool *config_error, char reason[96])
{
    *config_error = false;
    const uint32_t channel_request_id = 1;
    const uint16_t min_extranonce = 2;
    const bool extended = conn->channel_type == SV2_CHANNEL_EXTENDED;
    const char *model = state->DEVICE_CONFIG.family.asic.name;
    const char *user = pool->user ? pool->user : "";
    uint8_t hdr_buf[SV2_FRAME_HEADER_SIZE];
    sv2_frame_header_t hdr;
    int len = sv2_build_setup_connection(buf, SV2_MAX_FRAME_SIZE, pool->url, pool->port,
                                          "bitaxe", model ? model : "", "", "",
                                          extended ? 0 : SV2_SETUP_CLIENT_REQUIRES_STANDARD_JOBS);
    int payload_len;
    if (len < 0 || sv2_noise_send(noise, transport, buf, len) != 0)
        return "Connection lost at SetupConnection";
    if (sv2_noise_recv(noise, transport, hdr_buf, buf, SV2_MAX_FRAME_SIZE, &payload_len,
                       esp_timer_get_time() + SV2_SETUP_REPLY_TIMEOUT_US) != 0)
        return "No SetupConnection reply";
    sv2_parse_frame_header(hdr_buf, &hdr);
    if (hdr.extension_type || hdr.msg_type != SV2_MSG_SETUP_CONNECTION_SUCCESS) {
        if (!hdr.extension_type && hdr.msg_type == SV2_MSG_SETUP_CONNECTION_ERROR)
            return channel_refusal(false, extended ? 0 : SV2_SETUP_CLIENT_REQUIRES_STANDARD_JOBS, buf, payload_len, config_error, reason);
        return "Pool rejected config";
    }
    uint16_t version;
    uint32_t flags;
    if (sv2_parse_setup_connection_success(buf, payload_len, &version, &flags) != 0)
        return "Invalid SetupConnection reply";
    if (!sv2_setup_accepts_channel(version, flags, conn->channel_type)) {
        *config_error = true;
        return version == 2 ? "Pool requires Extended" : "Unsupported version";
    }
    conn->fixed_version = (flags & SV2_SETUP_SERVER_REQUIRES_FIXED_VERSION) != 0;

    len = extended ? sv2_build_open_extended_mining_channel(buf, SV2_MAX_FRAME_SIZE,
                                                           channel_request_id, user, 1e12f, min_extranonce)
                   : sv2_build_open_standard_mining_channel(buf, SV2_MAX_FRAME_SIZE,
                                                           channel_request_id, user, 1e12f);
    if (len < 0 || sv2_noise_send(noise, transport, buf, len) != 0)
        return "Connection lost at OpenMiningChannel";
    if (sv2_noise_recv(noise, transport, hdr_buf, buf, SV2_MAX_FRAME_SIZE, &payload_len,
                       esp_timer_get_time() + SV2_SETUP_REPLY_TIMEOUT_US) != 0)
        return "No OpenMiningChannel reply";
    sv2_parse_frame_header(hdr_buf, &hdr);
    const uint8_t expected = extended ? SV2_MSG_OPEN_EXTENDED_MINING_CHANNEL_SUCCESS
                                      : SV2_MSG_OPEN_STANDARD_MINING_CHANNEL_SUCCESS;
    if (hdr.extension_type || hdr.msg_type != expected) {
        if (!hdr.extension_type && hdr.msg_type == SV2_MSG_OPEN_MINING_CHANNEL_ERROR)
            return channel_refusal(true, channel_request_id, buf, payload_len, config_error, reason);
        return "Pool rejected miner";
    }

    uint32_t request_id;
    int parsed;
    if (extended) {
        uint16_t extranonce_size;
        parsed = sv2_parse_open_extended_channel_success(buf, payload_len, &request_id, &conn->channel_id,
                            conn->target, &extranonce_size, conn->extranonce_prefix,
                            &conn->extranonce_prefix_len, &conn->group_channel_id);
        if (parsed != 0 || extranonce_size < min_extranonce || extranonce_size > 32)
            return "Invalid Extended channel or extranonce size";
        conn->extranonce_size = (uint8_t)extranonce_size;
    } else {
        parsed = sv2_parse_open_channel_success(buf, payload_len, &request_id, &conn->channel_id,
                            conn->target, conn->extranonce_prefix,
                            &conn->extranonce_prefix_len, &conn->group_channel_id);
    }
    if (parsed != 0 || request_id != channel_request_id ||
        memcmp(conn->target, (const uint8_t[32]){0}, 32) == 0)
        return "Invalid OpenMiningChannel reply";

    ESP_LOGI(TAG, "Mining channel opened: channel_id=%lu, group=%lu, type=%s",
             conn->channel_id, conn->group_channel_id,
             extended ? SV2_CHANNEL_TYPE_EXTENDED : SV2_CHANNEL_TYPE_STANDARD);
    return NULL;
}

static void stratum_v2_discard_prepared(stratum_v2_prepared_t *prepared)
{
    if (!prepared) return;
    if (prepared->transport) stratum_v2_destroy_transport(prepared->transport);
    if (prepared->noise) sv2_noise_destroy(prepared->noise);
    if (prepared->conn) {
        for (int i = 0; i < SV2_PENDING_JOBS_SIZE; ++i)
            sv2_ext_job_free(prepared->conn->ext_pending_jobs[i]);
        free(prepared->conn);
    }
    work_item_free(prepared->work);
    free(prepared->buffer);
    free(prepared);
}

static stratum_v2_prepared_t *stratum_v2_prepare(GlobalState *state, bool use_fallback)
{
    uint16_t idx = use_fallback ? state->SYSTEM_MODULE.secondary_pool_index
                                : state->SYSTEM_MODULE.primary_pool_index;
    const PoolConfig *pool = &state->SYSTEM_MODULE.pools[idx];
    if (!wifi_is_connected() || !pool->url || !pool->url[0] || !pool->port) return NULL;
    uint8_t authority[32];
    const bool verify = stratum_v2_load_authority_pubkey(state, authority, use_fallback);
    if (!verify && (pool->sv2_require_auth ||
                    (pool->sv2_authority_pubkey && pool->sv2_authority_pubkey[0]))) {
        ESP_LOGW(TAG, "SV2 probe cannot verify configured authority");
        return NULL;
    }
    if (verify && !sv2_clock_now()) {
        sv2_clock_start();
        return NULL;
    }

    stratum_v2_prepared_t *p = calloc(1, sizeof(*p));
    if (!p) return NULL;
    p->conn = calloc(1, sizeof(*p->conn));
    p->buffer = heap_caps_malloc(SV2_MAX_FRAME_SIZE, MALLOC_CAP_SPIRAM);
    if (!p->conn || !p->buffer) goto failed;
    p->transport = stratum_v2_connect(pool);
    if (!p->transport) goto failed;
    p->noise = sv2_noise_create();
    if (!p->noise || sv2_noise_handshake(p->noise, p->transport, verify ? authority : NULL) != 0)
        goto failed;

    p->conn->channel_type = sv2_select_channel_type(state, use_fallback);
    bool config_error; char reason[96];
    const char *error = stratum_v2_open_channel(state, pool, p->conn, p->noise, p->transport, p->buffer, &config_error, reason);
    if (error) {
        ESP_LOGW(TAG, "SV2 probe: %s", error);
        goto failed;
    }
    p->conn->channel_opened = true;
    const int64_t deadline = esp_timer_get_time() + SV2_PROBE_WORK_TIMEOUT_US;
    while (esp_timer_get_time() < deadline && wifi_is_connected()) {
        uint8_t hdr_buf[SV2_FRAME_HEADER_SIZE];
        sv2_frame_header_t hdr;
        int len;
        if (sv2_noise_recv(p->noise, p->transport, hdr_buf, p->buffer,
                          SV2_MAX_FRAME_SIZE, &len, deadline) != 0) break;
        sv2_parse_frame_header(hdr_buf, &hdr);
        if (stratum_v2_channel_closed(p->conn, &hdr, p->buffer)) break;
        stratum_v2_dispatch_work(state, p->conn, &hdr, p->buffer, &p->work);
        if (p->work) {
            if (esp_timer_get_time() <= deadline) return p;
            break;
        }
    }
    ESP_LOGD(TAG, "SV2 probe ended without usable work");

failed:
    stratum_v2_discard_prepared(p);
    return NULL;
}

static bool stratum_v2_attach(GlobalState *state, sv2_conn_t *conn, esp_transport_handle_t transport,
                              sv2_noise_ctx_t *noise)
{
    stratum_v1_transport_guard_lock(&state->v2_transport_guard);
    bool attach = !protocol_coordinator_v2_should_shutdown();
    if (attach) {
        state->sv2_conn = conn;
        state->sv2_noise_ctx = noise;
        stratum_v1_transport_guard_publish_locked(&state->v2_transport_guard, transport);
    }
    stratum_v1_transport_guard_unlock(&state->v2_transport_guard);
    return attach;
}

static void stratum_v2_report_connected(GlobalState *state, const sv2_conn_t *conn,
                                        esp_transport_handle_t transport)
{
    const char *ip_protocol = "IPv4";
    struct sockaddr_storage peer_addr;
    socklen_t peer_len = sizeof(peer_addr);
    int sock = esp_transport_get_socket(transport);
    if (sock >= 0 && getpeername(sock, (struct sockaddr *)&peer_addr, &peer_len) == 0 &&
        peer_addr.ss_family == AF_INET6) ip_protocol = "IPv6";
    snprintf(state->SYSTEM_MODULE.pool_connection_info,
             sizeof(state->SYSTEM_MODULE.pool_connection_info), "%s", ip_protocol);
    if (conn->channel_type == SV2_CHANNEL_EXTENDED) state->reset_extranonce2 = true;
    stratum_v2_update_pending_shares(state);
    stratum_v2_report_pool_target(state, conn);
}

// Bounded nearest-rank selection, no heap allocation or sorting.
typedef struct {
    uint32_t sample[128], used, missing, oldest_count;
    uint64_t oldest_max;
} ack_window;

static uint32_t ack_rank(const ack_window *a, unsigned rank)
{
    uint32_t prefix = 0, mask = 0;
    for (int shift = 28; shift >= 0; shift -= 4) {
        unsigned bins[16] = {0};
        for (unsigned i = 0; i < 128; ++i)
            if ((a->sample[i] & mask) == prefix)
                ++bins[(a->sample[i] >> shift) & 15];
        unsigned b = 0;
        while (b < 15 && rank > bins[b]) rank -= bins[b++];
        prefix |= (uint32_t)b << shift;
        mask |= UINT32_C(15) << shift;
    }
    return prefix;
}

static int64_t completed_at(uint32_t seq)
{
    unsigned i = seq % SV2_SUBMIT_TIMING_SLOTS;
    uint32_t delta = __atomic_load_n(&tx_elapsed[i], __ATOMIC_ACQUIRE);
    if (!delta || stratum_v2_submit_ids[i] != seq || stratum_v2_error_seen[i] ||
        stratum_v2_submit_time_us[i] <= 0) return 0;
    return stratum_v2_submit_time_us[i] + (delta - 1);
}

// Under the guard: infer an oldest successful submission only if the
// entire span is known. Bound scans for batches containing error replies.
static int64_t oldest_success(uint32_t first, uint32_t last, uint32_t count)
{
    if (count < 2 || first > last || last - first >= SV2_SUBMIT_TIMING_SLOTS) return 0;
    if (last - first + 1 == count) return completed_at(first);
    if (last - first >= 64) return 0;
    uint32_t successes = 0;
    int64_t oldest = 0;
    for (uint32_t seq = first; ; ++seq) {
        unsigned i = seq % SV2_SUBMIT_TIMING_SLOTS;
        if (stratum_v2_submit_ids[i] != seq) return 0;
        if (!stratum_v2_error_seen[i]) {
            if (!successes) oldest = completed_at(seq);
            ++successes;
        }
        if (seq == last) break;
    }
    return successes == count ? oldest : 0;
}

static void stratum_v2_run(GlobalState *GLOBAL_STATE, stratum_v2_prepared_t *prepared)
{
    const bool use_fallback = GLOBAL_STATE->SYSTEM_MODULE.is_using_fallback;
    uint16_t pool_idx = use_fallback ? GLOBAL_STATE->SYSTEM_MODULE.secondary_pool_index
                                    : GLOBAL_STATE->SYSTEM_MODULE.primary_pool_index;
    const PoolConfig *pool = &GLOBAL_STATE->SYSTEM_MODULE.pools[pool_idx];
    sv2_channel_type_t channel_type = sv2_select_channel_type(GLOBAL_STATE, use_fallback);
    sv2_conn_t *conn = prepared ? prepared->conn : calloc(1, sizeof(*conn));
    uint8_t *recv_buf = prepared ? prepared->buffer : heap_caps_malloc(SV2_MAX_FRAME_SIZE, MALLOC_CAP_SPIRAM);

    if (!conn || !recv_buf) {
        free(conn);
        free(recv_buf);
        if (protocol_coordinator_v2_should_shutdown()) protocol_coordinator_v2_exited();
        else protocol_coordinator_notify_failure();
        return;
    }

    GLOBAL_STATE->version_mask = STRATUM_DEFAULT_VERSION_MASK;
    GLOBAL_STATE->new_stratum_version_rolling_msg = true;
    int retry_attempts = 0;
    int64_t fast_retry_after = 0;
    ack_window ack_stats[2] = {0};
    while (!protocol_coordinator_v2_should_shutdown() && retry_attempts < MAX_RETRY_ATTEMPTS) {
        esp_transport_handle_t transport;
        sv2_noise_ctx_t *noise_ctx;
        uint8_t hdr_buf[SV2_FRAME_HEADER_SIZE];
        sv2_frame_header_t hdr;
        int payload_len;
        stratum_work_gate_t work_gate = {0};
        memset(ack_stats, 0, sizeof(ack_stats));
        if (prepared) {
            transport = prepared->transport;
            noise_ctx = prepared->noise;
            if (!stratum_v2_attach(GLOBAL_STATE, conn, transport, noise_ctx)) break;

            // Take ownership before publishing. The exact Noise session and
            // the job that proved it are now the normal RX task's responsibility.
            work_item *work = prepared->work;
            free(prepared);
            prepared = NULL;
            stratum_v2_report_connected(GLOBAL_STATE, conn, transport);
            stratum_v2_publish_work(GLOBAL_STATE, conn, work);
            stratum_v2_report_network_target(GLOBAL_STATE, conn->prev_hash_nbits);
            protocol_coordinator_notify_success();
            ESP_LOGI(TAG, "Adopted already qualified SV2 connection");
        } else {
            if (!wifi_is_connected()) {
                vTaskDelay(pdMS_TO_TICKS(1000));
                continue;
            }

            uint8_t authority[32];
            const bool key_configured = pool->sv2_authority_pubkey && pool->sv2_authority_pubkey[0];
            const bool verify = stratum_v2_load_authority_pubkey(GLOBAL_STATE, authority, use_fallback);
            bool config_error = false; char reason[96];
            const char *error = NULL;
            if (!verify && (key_configured || pool->sv2_require_auth)) {
                error = key_configured ? "Invalid authority key" : "Missing authority key";
            } else if (verify && !sv2_clock_now()) {
                snprintf(GLOBAL_STATE->SYSTEM_MODULE.pool_connection_info,
                         sizeof(GLOBAL_STATE->SYSTEM_MODULE.pool_connection_info), "SV2: Waiting for clock sync");
                esp_err_t clock_err = stratum_v2_wait_for_clock();
                if (protocol_coordinator_v2_should_shutdown() || !wifi_is_connected()) continue;
                if (clock_err != ESP_OK)
                    error = clock_err == ESP_ERR_TIMEOUT ? "Clock sync timeout" : "Clock sync unavailable";
            }
            if (error) {
                ESP_LOGW(TAG, "SV2: %s", error);
                snprintf(GLOBAL_STATE->SYSTEM_MODULE.pool_connection_info,
                         sizeof(GLOBAL_STATE->SYSTEM_MODULE.pool_connection_info), "SV2: %s", error);
                break;
            }

            transport = stratum_v2_connect(pool);
            if (!transport) {
                snprintf(GLOBAL_STATE->SYSTEM_MODULE.pool_connection_info,
                         sizeof(GLOBAL_STATE->SYSTEM_MODULE.pool_connection_info), "SV2: Pool unreachable");
                retry_attempts++;
                vTaskDelay(pdMS_TO_TICKS(1000));
                continue;
            }
            noise_ctx = sv2_noise_create();
            memset(conn, 0, sizeof(*conn));
            conn->channel_type = channel_type;
            if (!stratum_v2_attach(GLOBAL_STATE, conn, transport, noise_ctx)) {
                stratum_v2_destroy_transport(transport);
                if (noise_ctx) sv2_noise_destroy(noise_ctx);
                break;
            }

            if (!verify) ESP_LOGW(TAG, "No authority key configured; server identity will not be verified");
            if (!noise_ctx || sv2_noise_handshake(noise_ctx, transport, verify ? authority : NULL) != 0)
                error = "Noise handshake failed";
            else
                error = stratum_v2_open_channel(GLOBAL_STATE, pool, conn, noise_ctx, transport, recv_buf, &config_error, reason);
            if (error) {
                ESP_LOGW(TAG, "SV2: %s", error);
                snprintf(GLOBAL_STATE->SYSTEM_MODULE.pool_connection_info,
                         sizeof(GLOBAL_STATE->SYSTEM_MODULE.pool_connection_info), "SV2: %s", error);
                if (config_error) { stratum_v2_reset_connection(GLOBAL_STATE); break; }
                stratum_v2_close_connection(GLOBAL_STATE);
                retry_attempts++;
                continue;
            }
            stratum_v1_transport_guard_lock(&GLOBAL_STATE->v2_transport_guard);
            conn->channel_opened = true;
            stratum_v1_transport_guard_unlock(&GLOBAL_STATE->v2_transport_guard);
            stratum_v2_report_connected(GLOBAL_STATE, conn, transport);
            work_gate = stratum_work_gate_start(esp_timer_get_time(), true);
        }

        // --- Main receive loop ---
        while (1) {
            if (sv2_noise_recv(noise_ctx, transport, hdr_buf, recv_buf,
                               SV2_MAX_FRAME_SIZE, &payload_len, work_gate.deadline_us) != 0) {
                if (protocol_coordinator_v2_should_shutdown()) break;
                ESP_LOGW(TAG, "SV2 %s, reconnecting",
                         work_gate.deadline_us && esp_timer_get_time() >= work_gate.deadline_us
                             ? "timed out waiting for first work" : "receive failed");
                retry_attempts++;
                // Skip only the sleep after an established session drops.
                // Repeated failures and unqualified peers keep normal backoff.
                const int64_t failed_at = esp_timer_get_time();
                if (stratum_fast_retry(conn->has_queued_work && !work_gate.deadline_us,
                                       retry_attempts, wifi_is_connected(), failed_at, &fast_retry_after)) {
                    stratum_v2_reset_connection(GLOBAL_STATE);
                } else {
                    stratum_v2_close_connection(GLOBAL_STATE);
                }
                break;
            }

            sv2_parse_frame_header(hdr_buf, &hdr);

            if (stratum_v2_channel_closed(conn, &hdr, recv_buf)) {
                retry_attempts++;
                stratum_v2_close_connection(GLOBAL_STATE);
                break;
            }

            if (!stratum_v2_dispatch_work(GLOBAL_STATE, conn, &hdr, recv_buf, NULL)) switch (hdr.msg_type) {
                case SV2_MSG_SUBMIT_SHARES_SUCCESS: {
                    uint32_t channel_id, seq, count;
                    uint64_t credited;
                    if (hdr.extension_type != SV2_CHANNEL_MSG_FLAG ||
                        sv2_parse_submit_shares_success_full(recv_buf, hdr.msg_length, &channel_id, &seq, &count, &credited) != 0) break;
                    int64_t now = esp_timer_get_time();
                    bool accepted = false;
                    int64_t finished = 0, oldest = 0;
                    float ms = -1;
                    stratum_v1_transport_guard_lock(&GLOBAL_STATE->v2_transport_guard);
                    if (channel_id == conn->channel_id && seq < conn->sequence_number &&
                        (!conn->success_ack_seen || seq > conn->last_success_ack) && count && count <= seq + 1 &&
                        count <= conn->sequence_number - conn->resolved_shares &&
                        (!conn->success_ack_seen || count <= seq - conn->last_success_ack)) {
                        int slot = seq % SV2_SUBMIT_TIMING_SLOTS;
                        int64_t stamp = stratum_v2_submit_time_us[slot];
                        if (stamp > 0 && now >= stamp && stratum_v2_submit_ids[slot] == seq) {
                            finished = completed_at(seq);
                            if (count > 1)
                                oldest = oldest_success(conn->success_ack_seen ? conn->last_success_ack + 1 : 0, seq, count);
                            ms = (float)(now - stamp) / 1000.0f;
                            stratum_v2_submit_time_us[slot] = 0;
                        }
                        conn->success_ack_seen = true;
                        conn->last_success_ack = seq;
                        conn->resolved_shares += count;
                        sv2_credit_batch(conn, credited);
                        stratum_v2_update_pending_shares(GLOBAL_STATE);
                        accepted = true;
                    }
                    stratum_v1_transport_guard_unlock(&GLOBAL_STATE->v2_transport_guard);
                    if (accepted) {
                        GLOBAL_STATE->SYSTEM_MODULE.shares_accepted += count;
                        if (!(conn->credited_batches % 128))
                            ESP_LOGI(TAG, "SV2 credited difficulty channel=%" PRIu32 " batches=%" PRIu32 " sum=%" PRIu64 " saturated=%d",
                                     conn->channel_id, conn->credited_batches, conn->credited_difficulty, conn->credited_overflow);
                        if (ms >= 0) {
                            GLOBAL_STATE->SYSTEM_MODULE.response_share_batch = count > UINT16_MAX ? UINT16_MAX : (uint16_t)count;
                            GLOBAL_STATE->SYSTEM_MODULE.response_time = ms;
                            ack_window *a = &ack_stats[count > 1];
                            if (finished && now >= finished && now - finished <= UINT32_MAX) {
                                a->sample[a->used++] = (uint32_t)(now - finished);
                                if (oldest && oldest <= finished) {
                                    uint64_t age = now - oldest;
                                    if (age > a->oldest_max) a->oldest_max = age;
                                    a->oldest_count++;
                                }
                                if (a->used == 128) {
                                    ESP_LOGI(TAG, "SV2 post-write ACK %s n=128 p50=%" PRIu32 "us p99=%" PRIu32 "us max=%" PRIu32 "us oldest_n=%" PRIu32 " oldest_max=%" PRIu64 "us missing=%" PRIu32,
                                             count > 1 ? "batch-last" : "single", ack_rank(a,64),
                                             ack_rank(a,127), ack_rank(a,128), a->oldest_count,
                                             a->oldest_max, a->missing);
                                    *a = (ack_window){0};
                                }
                            } else a->missing++;
                            ESP_LOGD(TAG, "Shares accepted: %lu (%.1f ms)", (unsigned long)count, ms);
                        }
                    }
                    break;
                }
                case SV2_MSG_SUBMIT_SHARES_ERROR: {
                    uint32_t channel_id, seq;
                    char error_code[64];
                    if (hdr.extension_type != SV2_CHANNEL_MSG_FLAG ||
                        sv2_parse_submit_shares_error(recv_buf, hdr.msg_length, &channel_id, &seq,
                                                      error_code, sizeof(error_code)) != 0) break;
                    bool rejected = false;
                    stratum_v1_transport_guard_lock(&GLOBAL_STATE->v2_transport_guard);
                    int slot = seq % SV2_SUBMIT_TIMING_SLOTS;
                    if (channel_id == conn->channel_id && seq < conn->sequence_number &&
                        conn->resolved_shares < conn->sequence_number &&
                        (!conn->success_ack_seen || seq != conn->last_success_ack) &&
                        stratum_v2_submit_ids[slot] == seq && !stratum_v2_error_seen[slot]) {
                        stratum_v2_error_seen[slot] = true;
                        conn->resolved_shares++;
                        stratum_v2_update_pending_shares(GLOBAL_STATE);
                        rejected = true;
                    }
                    stratum_v1_transport_guard_unlock(&GLOBAL_STATE->v2_transport_guard);
                    if (rejected) {
                        SYSTEM_notify_rejected_share(GLOBAL_STATE, error_code);
                        ESP_LOGW(TAG, "Share rejected: %s", error_code);
                    }
                    break;
                }

                default:
                    ESP_LOGW(TAG, "Unknown SV2 message type: 0x%02x (len=%lu)", hdr.msg_type, hdr.msg_length);
                    break;
            }
            // An unknown activation invalidated the old tip. ACKs, targets or
            // keepalives alone must not extend the replacement-work deadline.
            if (!conn->has_queued_work && !work_gate.deadline_us)
                work_gate = stratum_work_gate_start(esp_timer_get_time(), true);
            if (work_gate.deadline_us && conn->has_queued_work) {
                work_gate.work_queued = true;
                if (stratum_work_gate_qualify(&work_gate)) {
                    retry_attempts = 0;
                    protocol_coordinator_notify_success();
                }
            }
        }
    }

    stratum_v2_reset_connection(GLOBAL_STATE);
    GLOBAL_STATE->sv2_conn = NULL;
    if (prepared) {
        stratum_v2_discard_prepared(prepared);
    } else {
        free(recv_buf);
        free(conn);
    }
    if (protocol_coordinator_v2_should_shutdown()) protocol_coordinator_v2_exited();
    else protocol_coordinator_notify_failure();
}

void stratum_v2_task(void *pvParameters)
{
    stratum_v2_run(pvParameters, NULL);
    vTaskDelete(NULL);
}

void stratum_v2_probe_task(void *pvParameters)
{
    const stratum_v2_probe_args_t args = *(stratum_v2_probe_args_t *)pvParameters;
    stratum_v2_prepared_t *prepared = stratum_v2_prepare(args.state, args.use_fallback);
    xTaskNotify(args.coordinator, prepared != NULL, eSetValueWithOverwrite);
    uint32_t activate;
    if (prepared && xTaskNotifyWait(0, 0, &activate, portMAX_DELAY) == pdTRUE && activate)
        stratum_v2_run(args.state, prepared);
    else
        stratum_v2_discard_prepared(prepared);
    vTaskDelete(NULL);
}
