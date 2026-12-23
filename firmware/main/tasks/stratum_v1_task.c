#include "esp_log.h"
#include "system.h"
#include "global_state.h"
#include <lwip/tcpip.h>
#include "stratum_v1_task.h"
#include "share_sender.h"
#include "stratum_api.h"
#include "stratum_reader.h"
#include "stratum_probe.h"
#include "stratum_socket.h"
#include "stratum_work_gate.h"
#include "protocol_coordinator.h"
#include "connect.h"
#include "work_queue.h"
#include "esp_timer.h"
#include "esp_transport.h"
#include <stdbool.h>
#include <string.h>
#include "utils.h"
#include "mining_target.h"
#include "coinbase_decoder.h"
#include <esp_heap_caps.h>
#include "esp_transport_ssl.h"
#include "freertos/task.h"

#define MAX_RETRY_ATTEMPTS 3
#define TRANSPORT_TIMEOUT_MS 5000
#define V1_PROBE_WORK_TIMEOUT_US INT64_C(8000000)
enum { V1_CONFIGURE_ID = 1, V1_SUBSCRIBE_ID, V1_AUTHORIZE_ID, V1_SUGGEST_ID, V1_EXTRANONCE_ID };
static const char *TAG = "stratum_v1_task";

static uint32_t invalidate_v1_work(GlobalState *state)
{
    stratum_v1_transport_guard_lock(&state->v1_transport_guard);
    uint32_t generation = stratum_v1_transport_guard_advance_work_locked(&state->v1_transport_guard);
    stratum_v1_transport_guard_unlock(&state->v1_transport_guard);
    queue_clear(&state->stratum_queue);
    return generation;
}

void stratum_v1_decode_notification(GlobalState * GLOBAL_STATE, const mining_notify *mining_notification)
{
    mining_notification_result_t *result = heap_caps_malloc(sizeof(mining_notification_result_t), MALLOC_CAP_SPIRAM);
    if (!result) {
        ESP_LOGE(TAG, "Failed to allocate result in PSRAM");
        return;
    }
    memset(result, 0, sizeof(mining_notification_result_t));

    uint16_t pool_idx = GLOBAL_STATE->SYSTEM_MODULE.is_using_fallback ? GLOBAL_STATE->SYSTEM_MODULE.secondary_pool_index : GLOBAL_STATE->SYSTEM_MODULE.primary_pool_index;
    const char *user = GLOBAL_STATE->SYSTEM_MODULE.pools[pool_idx].user;
    bool decode_coinbase_tx = GLOBAL_STATE->SYSTEM_MODULE.pools[pool_idx].decode_coinbase_tx;

    if (coinbase_process_notification(mining_notification,
                                     mining_notification->extranonce_snapshot,
                                     mining_notification->extranonce_2_len,
                                     user,
                                     decode_coinbase_tx,
                                     result) != ESP_OK) {
        ESP_LOGE(TAG, "Failed to process mining notification");
        free(result);
        return;
    }

    // Update network difficulty
    GLOBAL_STATE->network_nonce_diff = (uint64_t) result->network_difficulty;
    suffixString(result->network_difficulty, GLOBAL_STATE->network_diff_string, DIFF_STRING_SIZE, 0);

    // Update block height
    if (result->block_height != GLOBAL_STATE->block_height) {
        ESP_LOGI(TAG, "Block height %d", result->block_height);
        GLOBAL_STATE->block_height = result->block_height;
    }

    // Update block signals (BIP-110, BIP-54, etc.)
    GLOBAL_STATE->block_signals_count = 0;
    if (result->bip54_signaling) {
        strncpy(GLOBAL_STATE->block_signals[GLOBAL_STATE->block_signals_count], "BIP-54", MAX_BLOCK_SIGNAL_LEN - 1);
        GLOBAL_STATE->block_signals[GLOBAL_STATE->block_signals_count][MAX_BLOCK_SIGNAL_LEN - 1] = '\0';
        GLOBAL_STATE->block_signals_count++;
        ESP_LOGI(TAG, "BIP-54 signaling detected");
    }
    if (result->bip110_signaling) {
        strncpy(GLOBAL_STATE->block_signals[GLOBAL_STATE->block_signals_count], "BIP-110", MAX_BLOCK_SIGNAL_LEN - 1);
        GLOBAL_STATE->block_signals[GLOBAL_STATE->block_signals_count][MAX_BLOCK_SIGNAL_LEN - 1] = '\0';
        GLOBAL_STATE->block_signals_count++;
        ESP_LOGI(TAG, "BIP-110 signaling detected");
    }

    // Update scriptsig
    if (result->scriptsig) {
        if (strcmp(result->scriptsig, GLOBAL_STATE->scriptsig) != 0) {
            ESP_LOGI(TAG, "Scriptsig: %s", result->scriptsig);
            strncpy(GLOBAL_STATE->scriptsig, result->scriptsig, sizeof(GLOBAL_STATE->scriptsig) - 1);
            GLOBAL_STATE->scriptsig[sizeof(GLOBAL_STATE->scriptsig) - 1] = '\0';
        }
        free(result->scriptsig);
    }

    // Update coinbase outputs
    // Safety guard: ensure output_count doesn't exceed array capacity
    if (result->output_count > MAX_COINBASE_TX_OUTPUTS) {
        result->output_count = MAX_COINBASE_TX_OUTPUTS;
    }

    GLOBAL_STATE->coinbase_value_total_satoshis = result->total_value_satoshis;
    ESP_LOGI(TAG, "Coinbase outputs: %d, total value: %llu%s", result->output_count, result->total_value_satoshis, result->decode_coinbase_tx ? " sats" : "");

    if (result->output_count != GLOBAL_STATE->coinbase_output_count ||
        memcmp(result->outputs, GLOBAL_STATE->coinbase_outputs, sizeof(coinbase_output_t) * result->output_count) != 0) {

        GLOBAL_STATE->coinbase_output_count = result->output_count;
        memcpy(GLOBAL_STATE->coinbase_outputs, result->outputs, sizeof(coinbase_output_t) * result->output_count);
        GLOBAL_STATE->coinbase_value_user_satoshis = result->user_value_satoshis;
        for (int i = 0; i < result->output_count; i++) {
            if (result->outputs[i].value_satoshis > 0) {
                if (result->outputs[i].is_user_output) {
                    ESP_LOGI(TAG, "  Output %d: %s (%llu sat) (Your payout address)", i, result->outputs[i].address, result->outputs[i].value_satoshis);
                } else {
                    ESP_LOGI(TAG, "  Output %d: %s (%llu sat)", i, result->outputs[i].address, result->outputs[i].value_satoshis);
                }
            } else {
                ESP_LOGI(TAG, "  Output %d: %s", i, result->outputs[i].address);
            }
        }
    }

    free(result);
}

typedef struct {
    esp_transport_handle_t transport;
    stratum_reader reader;
    const PoolConfig *pool;
    work_item *pending;
    char *extranonce;
    double difficulty;
    uint32_t mask;
    uint32_t generation, session_id;
    int addr_family;
    int width;
    bool rolling;
    bool subscribed;
    bool authorized;
    bool live;
    bool work_usable;
} stratum_v1_session_t;

static const PoolConfig *v1_pool(GlobalState *state, bool use_fallback)
{
    uint16_t idx = use_fallback ? state->SYSTEM_MODULE.secondary_pool_index : state->SYSTEM_MODULE.primary_pool_index;
    return &state->SYSTEM_MODULE.pools[idx];
}

static esp_transport_handle_t v1_new_transport(void *ctx)
{
    const PoolConfig *pool = ctx;
    esp_transport_handle_t t = STRATUM_V1_transport_init(pool->tls, pool->cert);
    if (t && pool->tls != DISABLED) esp_transport_ssl_set_common_name(t, pool->url);
    return t;
}

static bool v1_open(const PoolConfig *pool, stratum_v1_session_t *session)
{
    session->pool = pool;
    session->difficulty = 1.0;
    session->transport = stratum_socket_connect_pool(pool->url, pool->port, TRANSPORT_TIMEOUT_MS,
        v1_new_transport, (void *)pool, &session->addr_family);
    return session->transport != NULL;
}

static bool v1_login(GlobalState *state, const stratum_v1_session_t *session)
{
    const PoolConfig *pool = session->pool;
    return STRATUM_V1_configure_version_rolling(session->transport, V1_CONFIGURE_ID) >= 0 &&
           STRATUM_V1_subscribe(session->transport, V1_SUBSCRIBE_ID, state->DEVICE_CONFIG.family.asic.name) >= 0 &&
           STRATUM_V1_authorize(session->transport, V1_AUTHORIZE_ID, pool->user, pool->pass) >= 0;
}

static void v1_install_mask(GlobalState *state, const stratum_v1_session_t *session)
{
    stratum_v1_transport_guard_t *guard = &state->v1_transport_guard;
    stratum_v1_transport_guard_lock(guard);
    guard->v1_version_rolling = session->rolling;
    atomic_store_explicit(&guard->v1_version_mask, session->mask, memory_order_release);
    stratum_v1_transport_guard_unlock(guard);
    state->version_mask = session->mask;
}

static bool v1_attach(GlobalState *state, stratum_v1_session_t *session)
{
    stratum_v1_transport_guard_t *guard = &state->v1_transport_guard;
    if (!STRATUM_V1_reset_submit_timings())
        ESP_LOGW(TAG, "SV1 response timing table could not be allocated");
    SYSTEM_clean_jobs_queue(state);
    taskENTER_CRITICAL(&state->stratum_mux);
    // Reserve the low IDs already used by this login, even on takeover.
    state->send_uid = 16;
    taskEXIT_CRITICAL(&state->stratum_mux);

    stratum_v1_transport_guard_lock(guard);
    if (protocol_coordinator_v1_should_shutdown()) {
        stratum_v1_transport_guard_unlock(guard);
        return false;
    }
    guard->v1_submit_user = session->pool->user;
    guard->v1_version_rolling = session->rolling;
    atomic_store_explicit(&guard->v1_version_mask, session->mask, memory_order_release);
    stratum_v1_transport_guard_publish_locked(guard, session->transport);
    session->generation = stratum_v1_transport_guard_generation_locked(guard);
    session->session_id = session->generation;
    session->live = true;
    stratum_v1_transport_guard_unlock(guard);
    state->version_mask = session->mask;
    state->pool_difficulty = session->difficulty;
    state->new_set_mining_difficulty_msg = true;
    state->new_stratum_version_rolling_msg = true;
    snprintf(state->SYSTEM_MODULE.pool_connection_info, sizeof(state->SYSTEM_MODULE.pool_connection_info),
             "%s%s", session->addr_family == AF_INET6 ? "IPv6" : "IPv4",
             session->pool->tls == DISABLED ? "" : session->pool->tls == CUSTOM_CRT ? " (TLS Cert)" : " (TLS)");
    return true;
}

static void v1_session_close(GlobalState *state, stratum_v1_session_t *session)
{
    if (session->live) {
        stratum_v1_transport_guard_retire(&state->v1_transport_guard);
        SYSTEM_clean_jobs_queue(state);
    } else if (session->transport) {
        esp_transport_close(session->transport);
        esp_transport_destroy(session->transport);
    }
    stratum_reader_reset(&session->reader);
    free(session->extranonce);
    work_item_free(session->pending);
    *session = (stratum_v1_session_t){0};
}

static void v1_accept_notify(GlobalState *state, stratum_v1_session_t *session,
                             StratumApiV1Message *msg, int64_t received_us)
{
    mining_notify *notify = msg->mining_notification;
    uint8_t target[32];
    if (!notify || !notify->ntime || !mining_target_from_compact(notify->target, target)) return;
    if (notify->clean_jobs) {
        work_item_free(session->pending);
        session->pending = NULL;
        if (session->live) { session->work_usable = false; session->generation = invalidate_v1_work(state); }
    }
    work_item *item = work_item_create(WORK_V1, notify, (void (*)(void *))STRATUM_V1_free_mining_notify);
    if (!item) return;
    notify->pool_difficulty = session->difficulty;
    item->received_us = received_us;
    work_item_free(session->pending);
    session->pending = item;
    msg->mining_notification = NULL;
}

static bool v1_pending_ready(stratum_v1_session_t *session)
{
    if (!session->pending || !session->authorized || !session->subscribed) return false;
    mining_notify *notify = session->pending->data;
    uint32_t mask = session->mask & STRATUM_DEFAULT_VERSION_MASK;
    if (!notify->extranonce_snapshot &&
        !STRATUM_V1_bind_notification(notify, session->extranonce, session->width, notify->pool_difficulty, mask))
        return false;
    notify->work_version_mask = mask;
    notify->version_rolling = session->rolling;
    return true;
}

static bool v1_publish_pending(GlobalState *state, stratum_v1_session_t *session)
{
    if (!session->generation || !v1_pending_ready(session)) return false;
    work_item *item = session->pending;
    session->pending = NULL;
    mining_notify *notify = item->data;
    notify->connection_generation = session->generation;
    uint32_t ntime = notify->ntime;
    queue_enqueue_latest(&state->stratum_queue, item);
    SYSTEM_notify_new_ntime(state, ntime);
    state->SYSTEM_MODULE.work_received++;
    session->work_usable = true;
    return true;
}

static bool v1_process_message(GlobalState *state, stratum_v1_session_t *session,
                               StratumApiV1Message *msg, int64_t received_us)
{
    switch (msg->method) {
    case MINING_NOTIFY:
        v1_accept_notify(state, session, msg, received_us);
        break;
    case MINING_SET_DIFFICULTY:
        session->difficulty = msg->new_difficulty;
        if (session->live) {
            state->pool_difficulty = session->difficulty;
            state->new_set_mining_difficulty_msg = true;
        }
        break;
    case STRATUM_RESULT_CONFIGURE:
        if (msg->message_id != V1_CONFIGURE_ID) break;
        session->rolling = msg->response_success;
        session->mask = session->rolling ? msg->version_mask : 0;
        if (session->live) v1_install_mask(state, session);
        break;
    case MINING_SET_VERSION_MASK:
        if (!session->rolling) break;
        session->mask = msg->version_mask;
        if (session->live) v1_install_mask(state, session);
        break;
    case STRATUM_RESULT_SUBSCRIBE:
    case MINING_SET_EXTRANONCE:
        if ((msg->method == STRATUM_RESULT_SUBSCRIBE &&
             (msg->message_id != V1_SUBSCRIBE_ID || session->subscribed)) ||
            (msg->method == MINING_SET_EXTRANONCE && !session->subscribed)) break;
        if (session->subscribed) {
            // Duplicate notifications should not erase otherwise usable work.
            if (session->width == msg->extranonce_2_len &&
                strcmp(session->extranonce, msg->extranonce_str) == 0) break;
            work_item_free(session->pending);
            session->pending = NULL;
            if (session->live) { session->work_usable = false; session->generation = invalidate_v1_work(state); }
        }
        free(session->extranonce);
        session->extranonce = msg->extranonce_str;
        msg->extranonce_str = NULL;
        session->width = msg->extranonce_2_len;
        session->subscribed = true;
        break;
    case MINING_PING:
        if (session->live) return share_sender_enqueue_control(session->session_id, msg->message_id, false);
        return STRATUM_V1_pong(session->transport, msg->message_id) >= 0;
    case CLIENT_GET_VERSION:
        if (session->live) return share_sender_enqueue_control(session->session_id, msg->message_id, true);
        return STRATUM_V1_send_version(session->transport, msg->message_id) >= 0;
    case CLIENT_RECONNECT:
        return false;
    case STRATUM_RESULT:
        if (msg->message_id == V1_AUTHORIZE_ID) {
            if (!msg->response_success) {
                ESP_LOGW(TAG, "SV1 authorization rejected");
                return false;
            }
            if (!session->authorized) {
                session->authorized = true;
                if (session->pool->difficulty &&
                    STRATUM_V1_suggest_difficulty(session->transport, V1_SUGGEST_ID, session->pool->difficulty) < 0) return false;
                if (session->pool->extranonce_subscribe &&
                    STRATUM_V1_extranonce_subscribe(session->transport, V1_EXTRANONCE_ID) < 0) return false;
            }
        } else if (session->live && msg->message_id >= 16) {
            float ms = STRATUM_V1_get_response_time_ms(msg->message_id, received_us);
            if (ms >= 0) {
                state->SYSTEM_MODULE.response_time = ms;
                if (msg->response_success) SYSTEM_notify_accepted_share(state);
                else SYSTEM_notify_rejected_share(state, msg->error_str ? msg->error_str : "unknown");
            }
        }
        break;
    default:
        break;
    }
    return true;
}

static bool v1_read_message(GlobalState *state, stratum_v1_session_t *session, int64_t deadline_us)
{
    char *line = stratum_reader_next_until(&session->reader, session->transport, deadline_us);
    if (!line) return false;
    int64_t received_us = esp_timer_get_time();
    StratumApiV1Message msg = {0};
    bool keep = !STRATUM_V1_parse(&msg, line) || v1_process_message(state, session, &msg, received_us);
    free(line);
    STRATUM_V1_reset_message(&msg);
    return keep;
}

static bool v1_prepare(GlobalState *state, const PoolConfig *pool, stratum_v1_session_t *session)
{
    if (!wifi_is_connected() || !v1_open(pool, session) || !v1_login(state, session)) return false;
    int64_t deadline = esp_timer_get_time() + V1_PROBE_WORK_TIMEOUT_US;
    while (wifi_is_connected() && esp_timer_get_time() < deadline && v1_read_message(state, session, deadline)) {
        if (v1_pending_ready(session)) return esp_timer_get_time() <= deadline;
    }
    return false;
}

static void v1_run(GlobalState *state, const PoolConfig *pool, stratum_v1_session_t *prepared)
{
    int retries = 0;
    int64_t fast_retry_after = 0;
    while (!protocol_coordinator_v1_should_shutdown() && retries < MAX_RETRY_ATTEMPTS) {
        if (!prepared && (!wifi_is_connected() || !state->ASIC_initalized)) {
            vTaskDelay(pdMS_TO_TICKS(500));
            continue;
        }
        stratum_v1_session_t local = {0};
        stratum_v1_session_t *session = prepared ? prepared : &local;
        bool qualified = false;
        bool open = prepared || v1_open(pool, session);
        if (open && v1_attach(state, session) && (prepared || v1_login(state, session))) {
            int64_t deadline = esp_timer_get_time() + STRATUM_FIRST_WORK_TIMEOUT_US;
            do {
                if (v1_publish_pending(state, session) && !qualified) {
                    qualified = true;
                    retries = 0;
                    protocol_coordinator_notify_success();
                }
                if (session->work_usable) deadline = 0;
                else if (!deadline) deadline = esp_timer_get_time() + STRATUM_FIRST_WORK_TIMEOUT_US;
                if (protocol_coordinator_v1_should_shutdown()) break;
            } while (v1_read_message(state, session, deadline));
        }
        bool working_at_drop = qualified && session->work_usable;
        v1_session_close(state, session);
        prepared = NULL;
        retries++;
        if (!protocol_coordinator_v1_should_shutdown() && retries < MAX_RETRY_ATTEMPTS &&
            !stratum_fast_retry(working_at_drop, retries, wifi_is_connected(),
                                esp_timer_get_time(), &fast_retry_after))
            vTaskDelay(pdMS_TO_TICKS(1000));
    }
    if (prepared) v1_session_close(state, prepared);
    STRATUM_V1_free_submit_timings();
    if (protocol_coordinator_v1_should_shutdown()) protocol_coordinator_v1_exited();
    else protocol_coordinator_notify_failure();
}

void stratum_v1_task(void *pvParameters)
{
    GlobalState *state = pvParameters;
    v1_run(state, v1_pool(state, state->SYSTEM_MODULE.is_using_fallback), NULL);
    vTaskDelete(NULL);
}

void stratum_v1_probe_task(void *pvParameters)
{
    const stratum_probe_args_t args = *(stratum_probe_args_t *)pvParameters;
    const PoolConfig *pool = v1_pool(args.state, args.use_fallback);
    stratum_v1_session_t session = {0};
    bool ready = v1_prepare(args.state, pool, &session);
    xTaskNotify(args.coordinator, ready, eSetValueWithOverwrite);
    uint32_t activate;
    if (ready && xTaskNotifyWait(0, 0, &activate, portMAX_DELAY) == pdTRUE && activate)
        v1_run(args.state, pool, &session);
    else
        v1_session_close(args.state, &session);
    vTaskDelete(NULL);
}
