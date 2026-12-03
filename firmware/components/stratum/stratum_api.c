#include <limits.h>
/******************************************************************************
 *  *
 * References:
 *  1. Stratum Protocol - [link](https://reference.cash/mining/stratum-protocol)
 *****************************************************************************/

#include "stratum_api.h"
#include "cJSON.h"
#include "esp_log.h"
#include "esp_app_desc.h"
#include "esp_transport.h"
#include "stratum_write.h"
#include "stratum_format.h"
#include <errno.h>
#include "esp_transport_ssl.h"
#include "esp_transport_tcp.h"
#include "esp_crt_bundle.h"
#include "utils.h"
#include "esp_timer.h"
#include "esp_heap_caps.h"
#include <inttypes.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <stdbool.h>
#include <math.h>
#include <pthread.h>

#define TRANSPORT_TIMEOUT_MS 5000
#define BUFFER_SIZE 1024
#define MAX_EXTRANONCE_2_LEN 32
static const char * TAG = "stratum_api";

static RequestTiming *request_timings = NULL;
static pthread_mutex_t timing_lock = PTHREAD_MUTEX_INITIALIZER;

static RequestTiming* get_request_timing(int request_id) {
    if (request_id < 0 || request_timings == NULL) return NULL;
    int index = request_id % MAX_REQUEST_IDS;
    return &request_timings[index];
}

float STRATUM_V1_get_response_time_ms(int request_id, int64_t receive_time_us)
{
    float response_time = -1.0f;
    pthread_mutex_lock(&timing_lock);
    RequestTiming *timing = get_request_timing(request_id);
    if (timing && timing->tracking && timing->request_id == request_id) {
        if (receive_time_us >= timing->timestamp_us) {
            response_time = (receive_time_us - timing->timestamp_us) / 1000.0f;
        }
        timing->tracking = false;
    }
    pthread_mutex_unlock(&timing_lock);
    return response_time;
}

esp_transport_handle_t STRATUM_V1_transport_init(tls_mode tls, char * cert)
{
    esp_transport_handle_t transport;
    // tls_transport
    if (tls == DISABLED)
    {
        // tcp_transport
        ESP_LOGI(TAG, "TLS disabled, Using TCP transport");
        transport = esp_transport_tcp_init();
    }
    else{
        // tls_transport
        ESP_LOGI(TAG, "Using TLS transport");
        transport = esp_transport_ssl_init();
        if (transport == NULL) {
            ESP_LOGE(TAG, "Failed to initialize SSL transport");
            return NULL;
        }
        switch(tls){
            case BUNDLED_CRT:
                ESP_LOGI(TAG, "Using default cert bundle");
                esp_transport_ssl_crt_bundle_attach(transport, esp_crt_bundle_attach);
                break;
            case CUSTOM_CRT:
                ESP_LOGI(TAG, "Using custom cert");
                if (cert == NULL) {
                    esp_transport_destroy(transport);
                    ESP_LOGE(TAG, "Error: no TLS certificate");
                    return NULL;
                }
                esp_transport_ssl_set_cert_data(transport, cert, strlen(cert));
                break;
            default:
                ESP_LOGE(TAG, "Invalid TLS mode");
                esp_transport_destroy(transport);
                return NULL;
        }
    }
    return transport;
}

bool STRATUM_V1_reset_submit_timings(void)
{
    pthread_mutex_lock(&timing_lock);
    if (!request_timings)
        request_timings = heap_caps_malloc(sizeof(RequestTiming) * MAX_REQUEST_IDS, MALLOC_CAP_SPIRAM);
    if (request_timings) memset(request_timings, 0, sizeof(RequestTiming) * MAX_REQUEST_IDS);
    bool ready = request_timings != NULL;
    pthread_mutex_unlock(&timing_lock);
    return ready;
}

void STRATUM_V1_free_submit_timings(void)
{
    pthread_mutex_lock(&timing_lock);
    free(request_timings);
    request_timings = NULL;
    pthread_mutex_unlock(&timing_lock);
}

void STRATUM_V1_reset_message(StratumApiV1Message *message)
{
    if (message->error_str) {
        free(message->error_str);
        message->error_str = NULL;
    }
    if (message->extranonce_str) {
        free(message->extranonce_str);
        message->extranonce_str = NULL;
    }
    if (message->show_message) {
        free(message->show_message);
        message->show_message = NULL;
    }
    if (message->version_string) {
        free(message->version_string);
        message->version_string = NULL;
    }
    if (message->mining_notification) {
        // mining_notification is usually handled by ownership transfer in stratum_task.c
        // but if it wasn't enqueued, we must free it here to avoid leaks.
        // In most cases where it *is* enqueued, the caller should have NULLed the pointer
        // after enqueuing.
        STRATUM_V1_free_mining_notify(message->mining_notification);
        message->mining_notification = NULL;
    }
    message->method = METHOD_UNKNOWN;
    message->message_id = -1;
    message->response_success = false;
    message->new_difficulty = 0.0;
    message->version_mask = 0;
}

static stratum_method parse_method(const cJSON *method_json)
{
    if (!method_json || !cJSON_IsString(method_json)) {
        return STRATUM_RESULT;
    }

    const char *method = method_json->valuestring;
    if (strcmp(method, "mining.notify") == 0) return MINING_NOTIFY;
    if (strcmp(method, "mining.set_difficulty") == 0) return MINING_SET_DIFFICULTY;
    if (strcmp(method, "mining.set_extranonce") == 0) return MINING_SET_EXTRANONCE;
    if (strcmp(method, "mining.set_version_mask") == 0) return MINING_SET_VERSION_MASK;
    if (strcmp(method, "client.reconnect") == 0) return CLIENT_RECONNECT;
    if (strcmp(method, "mining.ping") == 0) return MINING_PING;
    if (strcmp(method, "client.show_message") == 0) return CLIENT_SHOW_MESSAGE;
    if (strcmp(method, "client.get_version") == 0) return CLIENT_GET_VERSION;

    ESP_LOGI(TAG, "Unhandled method: %s", method);
    return METHOD_UNKNOWN;
}

static bool valid_hex_field(const cJSON *item, size_t exact_length)
{
    if (!cJSON_IsString(item) || !item->valuestring) return false;
    const char *p = item->valuestring; size_t length = strlen(p);
    if ((length & 1) || (exact_length != SIZE_MAX && length != exact_length)) return false;
    for (size_t i = 0; i < length; i++) {
        char c = p[i];
        if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F'))) return false;
    }
    return true;
}
static bool parse_mining_notify(cJSON *json, StratumApiV1Message *message)
{
    cJSON *params = cJSON_GetObjectItem(json, "params"); int count = cJSON_GetArraySize(params);
    if (!cJSON_IsArray(params) || count < 9) return false;
    cJSON *fields[8]; for (int i = 0; i < 8; i++) fields[i] = cJSON_GetArrayItem(params, i);
    cJSON *clean = cJSON_GetArrayItem(params, count - 1);
    if (!cJSON_IsString(fields[0]) || !fields[0]->valuestring ||
        !valid_hex_field(fields[1], 64) || !valid_hex_field(fields[2], SIZE_MAX) ||
        !valid_hex_field(fields[3], SIZE_MAX) || !cJSON_IsArray(fields[4]) ||
        !valid_hex_field(fields[5], 8) || !valid_hex_field(fields[6], 8) ||
        !valid_hex_field(fields[7], 8) || !cJSON_IsBool(clean)) return false;
    int branches = cJSON_GetArraySize(fields[4]); if (branches > MAX_MERKLE_BRANCHES) return false;
    for (int i = 0; i < branches; i++) if (!valid_hex_field(cJSON_GetArrayItem(fields[4], i), HASH_SIZE * 2)) return false;
    mining_notify *work = calloc(1, sizeof(*work)); if (!work) return false;
    work->job_id = strdup(fields[0]->valuestring); work->prev_block_hash = strdup(fields[1]->valuestring);
    work->coinbase_1 = strdup(fields[2]->valuestring); work->coinbase_2 = strdup(fields[3]->valuestring);
    if (!work->job_id || !work->prev_block_hash || !work->coinbase_1 || !work->coinbase_2) goto fail;
    work->n_merkle_branches = branches;
    if (branches) { work->merkle_branches = malloc(HASH_SIZE * branches); if (!work->merkle_branches) goto fail; }
    for (int i = 0; i < branches; i++) hex2bin(cJSON_GetArrayItem(fields[4], i)->valuestring, work->merkle_branches + HASH_SIZE * i, HASH_SIZE);
    work->version = strtoul(fields[5]->valuestring, NULL, 16); work->target = strtoul(fields[6]->valuestring, NULL, 16);
    work->ntime = strtoul(fields[7]->valuestring, NULL, 16); work->clean_jobs = cJSON_IsTrue(clean);
    message->mining_notification = work; return true;
fail:
    STRATUM_V1_free_mining_notify(work); return false;
}
static bool parse_extranonce_fields(cJSON *nonce, cJSON *size, StratumApiV1Message *message)
{
    if (!valid_hex_field(nonce, SIZE_MAX) || !cJSON_IsNumber(size) || !isfinite(size->valuedouble) ||
        size->valuedouble < 0 || size->valuedouble > MAX_EXTRANONCE_2_LEN || size->valuedouble != (double)size->valueint) return false;
    char *copy = strdup(nonce->valuestring); if (!copy) return false;
    free(message->extranonce_str); message->extranonce_str = copy; message->extranonce_2_len = size->valueint; return true;
}

static bool parse_set_difficulty(cJSON *json, StratumApiV1Message *message)
{
    cJSON *params = cJSON_GetObjectItem(json, "params");
    if (!params || !cJSON_IsArray(params) || cJSON_GetArraySize(params) == 0) {
        ESP_LOGE(TAG, "Invalid params for set_difficulty");
        return false;
    }
    cJSON *difficulty = cJSON_GetArrayItem(params, 0);
    if (!cJSON_IsNumber(difficulty) || !isfinite(difficulty->valuedouble) || difficulty->valuedouble <= 0) {
        ESP_LOGE(TAG, "Invalid difficulty value in set_difficulty");
        return false;
    }
    message->new_difficulty = difficulty->valuedouble;
    ESP_LOGI(TAG, "Set pool difficulty: %.2f", message->new_difficulty);
    return true;
}

static bool parse_set_version_mask(cJSON *json, StratumApiV1Message *message)
{
    cJSON *params = cJSON_GetObjectItem(json, "params");
    if (!params || !cJSON_IsArray(params) || cJSON_GetArraySize(params) == 0) {
        ESP_LOGE(TAG, "Invalid params for set_version_mask");
        return false;
    }
    cJSON *mask = cJSON_GetArrayItem(params, 0);
    if (!valid_hex_field(mask, 8)) {
        ESP_LOGE(TAG, "Invalid version mask in set_version_mask");
        return false;
    }
    message->version_mask = strtoul(mask->valuestring, NULL, 16);
    ESP_LOGI(TAG, "Set version mask: %08lx", message->version_mask);
    return true;
}

static bool parse_set_extranonce(cJSON *json, StratumApiV1Message *message)
{
    cJSON *params = cJSON_GetObjectItem(json, "params");
    if (!params || !cJSON_IsArray(params) || cJSON_GetArraySize(params) < 2) {
        ESP_LOGE(TAG, "Invalid params for set_extranonce");
        return false;
    }
    cJSON *extranonce1 = cJSON_GetArrayItem(params, 0);
    cJSON *extranonce2_size = cJSON_GetArrayItem(params, 1);
    if (!parse_extranonce_fields(extranonce1, extranonce2_size, message)) return false;
    return true;
}

static bool parse_show_message(cJSON *json, StratumApiV1Message *message)
{
    cJSON *params = cJSON_GetObjectItem(json, "params");
    if (!params || !cJSON_IsArray(params) || cJSON_GetArraySize(params) == 0) {
        ESP_LOGE(TAG, "Invalid params for show_message");
        return false;
    }
    cJSON *msg = cJSON_GetArrayItem(params, 0);
    if (!msg || !cJSON_IsString(msg)) {
        ESP_LOGE(TAG, "Invalid message in show_message");
        return false;
    }
    if (message->show_message) free(message->show_message);
    message->show_message = strdup(msg->valuestring);
    if (!message->show_message) return false;
    
    size_t msg_len = strlen(message->show_message);
    if (msg_len > MAX_POOL_MESSAGE_LEN) {
        char capped_msg[MAX_POOL_MESSAGE_LEN + 1];
        strncpy(capped_msg, message->show_message, MAX_POOL_MESSAGE_LEN);
        capped_msg[MAX_POOL_MESSAGE_LEN] = '\0';
        ESP_LOGI(TAG, "Pool message: %s...", capped_msg);
    } else {
        ESP_LOGI(TAG, "Pool message: %s", message->show_message);
    }
    return true;
}

static bool parse_get_version(cJSON *json, StratumApiV1Message *message)
{
    (void)json;
    if (message->version_string) free(message->version_string);
    message->version_string = strdup("unknown");
    if (!message->version_string) return false;
    ESP_LOGI(TAG, "Get version requested");
    return true;
}

static bool parse_subscribe_result(cJSON *json, StratumApiV1Message *message)
{
    cJSON *result = cJSON_GetObjectItem(json, "result");
    cJSON *extranonce = cJSON_GetArrayItem(result, 1);
    cJSON *extranonce2_len = cJSON_GetArrayItem(result, 2);
    if (!cJSON_IsArray(result) || !parse_extranonce_fields(extranonce, extranonce2_len, message)) return false;
    message->response_success = true;
    ESP_LOGI(TAG, "Subscribe result: extranonce=%s, extranonce2_len=%d",
             message->extranonce_str, message->extranonce_2_len);
    return true;
}

static bool parse_configure_result(cJSON *json, StratumApiV1Message *message)
{
    cJSON *result = cJSON_GetObjectItem(json, "result");
    cJSON *version_rolling = cJSON_GetObjectItem(result, "version-rolling");
    cJSON *mask = cJSON_GetObjectItem(result, "version-rolling.mask");
    if (cJSON_IsFalse(version_rolling) || cJSON_IsString(version_rolling)) {
        message->version_mask = 0;
        message->response_success = false;
        return true;
    }
    if (!version_rolling || !cJSON_IsTrue(version_rolling) || !valid_hex_field(mask, 8)) {
        ESP_LOGE(TAG, "Invalid configure result fields");
        return false;
    }
    message->version_mask = strtoul(mask->valuestring, NULL, 16);
    message->response_success = true;
    ESP_LOGI(TAG, "Configure result: version_mask=%08lx", message->version_mask);
    return true;
}

static bool parse_result(cJSON *json, StratumApiV1Message *message)
{
    cJSON *result = cJSON_GetObjectItem(json, "result");
    cJSON *error = cJSON_GetObjectItem(json, "error");
    cJSON *reject_reason = cJSON_GetObjectItem(json, "reject-reason");

    message->method = STRATUM_RESULT;

    // Handle error array format: [code, message, extra]
    if (error && cJSON_IsArray(error) && cJSON_GetArraySize(error) >= 2) {
        cJSON *error_msg = cJSON_GetArrayItem(error, 1);
        if (cJSON_IsString(error_msg)) {
            message->response_success = false;
            if (message->error_str) free(message->error_str);
            message->error_str = strdup(error_msg->valuestring);
        if (!message->error_str) return false;
            ESP_LOGI(TAG, "Result failed: %s", message->error_str);
            return true;
        }
    } else if (error && cJSON_IsString(error)) {
        message->response_success = false;
        if (message->error_str) free(message->error_str);
        message->error_str = strdup(error->valuestring);
        if (!message->error_str) return false;
        ESP_LOGI(TAG, "Result failed: %s", message->error_str);
        return true;
    } else if (error && cJSON_IsObject(error)) {
        cJSON *error_msg = cJSON_GetObjectItem(error, "message");
        if (error_msg && cJSON_IsString(error_msg)) {
            message->response_success = false;
            if (message->error_str) free(message->error_str);
            message->error_str = strdup(error_msg->valuestring);
        if (!message->error_str) return false;
            ESP_LOGI(TAG, "Result failed: %s", message->error_str);
            return true;
        }
    }

    // Handle null result or non-null error
    if ((!result || cJSON_IsNull(result)) && (error && !cJSON_IsNull(error))) {
        message->response_success = false;
        if (message->error_str) free(message->error_str);
        message->error_str = reject_reason && cJSON_IsString(reject_reason)
            ? strdup(reject_reason->valuestring)
            : strdup("unknown");
        if (!message->error_str) return false;
        ESP_LOGI(TAG, "Result failed: %s", message->error_str);
        return true;
    }

    // Handle boolean result
    if (cJSON_IsBool(result)) {
        message->response_success = cJSON_IsTrue(result);
        if (!message->response_success) {
            if (message->error_str) free(message->error_str);
            message->error_str = reject_reason && cJSON_IsString(reject_reason)
                ? strdup(reject_reason->valuestring)
                : strdup("unknown");
        if (!message->error_str) return false;
            ESP_LOGI(TAG, "Result failed: %s", message->error_str);
        } else {
            ESP_LOGD(TAG, "Result success");
        }
        return true;
    }

    // Handle subscribe result
    if (cJSON_IsArray(result) && cJSON_GetArraySize(result) >= 3) {
        message->method = STRATUM_RESULT_SUBSCRIBE;
        return parse_subscribe_result(json, message);
    }

    // Handle configure result
    if (cJSON_IsObject(result) && cJSON_GetObjectItem(result, "version-rolling")) {
        message->method = STRATUM_RESULT_CONFIGURE;
        return parse_configure_result(json, message);
    }

    ESP_LOGI(TAG, "Unhandled result format");
    return false;
}

bool STRATUM_V1_parse(StratumApiV1Message *message, const char *stratum_json)
{
    STRATUM_V1_reset_message(message);

    ESP_LOGD(TAG, "rx: %s", stratum_json); // debug incoming stratum messages

    cJSON *json = cJSON_Parse(stratum_json);
    if (!json) {
        ESP_LOGE(TAG, "JSON parse failed: %s", stratum_json);
        message->method = METHOD_UNKNOWN;
        return false;
    }

    // Parse message ID
    cJSON *id_json = cJSON_GetObjectItem(json, "id");
    if (id_json && cJSON_IsNumber(id_json)) {
        if (!isfinite(id_json->valuedouble) || id_json->valuedouble < 0 || id_json->valuedouble > INT_MAX || floor(id_json->valuedouble) != id_json->valuedouble) {
            cJSON_Delete(json); return false;
        }
        message->message_id = id_json->valueint;
    }

    // Parse method or result
    cJSON *method_json = cJSON_GetObjectItem(json, "method");
    message->method = parse_method(method_json);

    bool result = false;
    // Handle requests or results
    switch (message->method) {
        case STRATUM_RESULT:
            result = parse_result(json, message);
            break;
        case MINING_NOTIFY:
            result = parse_mining_notify(json, message);
            break;
        case MINING_SET_DIFFICULTY:
            result = parse_set_difficulty(json, message);
            break;
        case MINING_SET_VERSION_MASK:
            result = parse_set_version_mask(json, message);
            break;
        case MINING_SET_EXTRANONCE:
            result = parse_set_extranonce(json, message);
            break;
        case CLIENT_RECONNECT:
            ESP_LOGI(TAG, "Received client.reconnect");
            result = true;
            break;
        case MINING_PING:
            ESP_LOGI(TAG, "Received mining.ping");
            result = true;
            break;
        case CLIENT_SHOW_MESSAGE:
            result = parse_show_message(json, message);
            break;
        case CLIENT_GET_VERSION:
            result = parse_get_version(json, message);
            break;
        case METHOD_UNKNOWN:
            break;
        default:
            ESP_LOGI(TAG, "No handler for method: %d", message->method);
            break;
    }

    cJSON_Delete(json);
    return result;
}

void STRATUM_V1_free_mining_notify(mining_notify * mining_notify)
{
    if (!mining_notify) return;
    free(mining_notify->job_id);
    free(mining_notify->prev_block_hash);
    free(mining_notify->coinbase_1);
    free(mining_notify->coinbase_2);
    free(mining_notify->merkle_branches);
    free(mining_notify->extranonce_snapshot);
    free(mining_notify);
}

static void stamp_tx(int request_id, uint64_t timestamp_us)
{
    pthread_mutex_lock(&timing_lock);
    RequestTiming *timing = get_request_timing(request_id);
    if (timing) {
        timing->timestamp_us = timestamp_us;
        timing->request_id = request_id;
        timing->tracking = true;
    }
    pthread_mutex_unlock(&timing_lock);
}

static void cancel_tx(int request_id)
{
    pthread_mutex_lock(&timing_lock);
    RequestTiming *timing = get_request_timing(request_id);
    if (timing && timing->request_id == request_id) timing->tracking = false;
    pthread_mutex_unlock(&timing_lock);
}

bool STRATUM_V1_bind_notification(mining_notify *notify, const char *extranonce,
                                  int width, double difficulty, uint32_t version_mask)
{
    if (!notify || !extranonce || width < 0 || width > MAX_EXTRANONCE_2_LEN ||
        !isfinite(difficulty) || difficulty <= 0) return false;
    char *snapshot = strdup(extranonce);
    if (!snapshot) return false;
    free(notify->extranonce_snapshot);
    notify->extranonce_snapshot = snapshot;
    notify->extranonce_2_len = width;
    notify->pool_difficulty = difficulty;
    notify->work_version_mask = version_mask;
    return true;
}

static void debug_stratum_tx(const char * msg)
{
#if CONFIG_LOG_MAXIMUM_LEVEL >= 4
    char *newline = strchr(msg, '\n');
    if (newline) {
        ESP_LOGD(TAG, "tx: %.*s", (int)(newline - msg), msg);
    } else {
        ESP_LOGD(TAG, "tx: %s", msg);
    }
#else
    (void)msg;
#endif
}

int STRATUM_V1_subscribe(esp_transport_handle_t transport, int send_uid, const char * model)
{
    // Subscribe
    char subscribe_msg[BUFFER_SIZE];
    const esp_app_desc_t *app_desc = esp_app_get_description();
    const char *version = app_desc->version;	
    snprintf(subscribe_msg, sizeof(subscribe_msg),
        "{\"id\":%d,\"method\":\"mining.subscribe\",\"params\":[\"bitaxe/%s/%s\"]}\n",
        send_uid, model, version);
    debug_stratum_tx(subscribe_msg);

    return stratum_write_line(transport, subscribe_msg, TRANSPORT_TIMEOUT_MS);
}

int STRATUM_V1_suggest_difficulty(esp_transport_handle_t transport, int send_uid, uint32_t difficulty)
{
    char difficulty_msg[BUFFER_SIZE];
    snprintf(difficulty_msg, sizeof(difficulty_msg),
        "{\"id\":%d,\"method\":\"mining.suggest_difficulty\",\"params\":[%" PRIu32 "]}\n",
        send_uid, difficulty);
    debug_stratum_tx(difficulty_msg);

    return stratum_write_line(transport, difficulty_msg, TRANSPORT_TIMEOUT_MS);
}

int STRATUM_V1_extranonce_subscribe(esp_transport_handle_t transport, int send_uid)
{
    char extranonce_msg[BUFFER_SIZE];
    snprintf(extranonce_msg, sizeof(extranonce_msg),
        "{\"id\":%d,\"method\":\"mining.extranonce.subscribe\",\"params\":[]}\n",
        send_uid);
    debug_stratum_tx(extranonce_msg);

    return stratum_write_line(transport, extranonce_msg, TRANSPORT_TIMEOUT_MS);
}

int STRATUM_V1_authorize(esp_transport_handle_t transport, int send_uid, const char * username, const char * pass)
{
    char authorize_msg[BUFFER_SIZE];
    const char *params[] = {username, pass};
    if (!stratum_format_request(authorize_msg, sizeof(authorize_msg), send_uid, "mining.authorize", params, 2)) {
        errno = EMSGSIZE; return -1;
    }
    // Credentials must not enter the dashboard/debug log.

    return stratum_write_line(transport, authorize_msg, TRANSPORT_TIMEOUT_MS);
}

typedef struct {
    esp_transport_handle_t t;
    int id;
    bool version;
    bool (*yield)(void);
    char line[128];
} v1_control_msg;

static int prepare_control(void *arg, const char **line)
{
    v1_control_msg *c = arg;
    if (c->yield) {
        if (c->yield()) return STRATUM_WRITE_DEFERRED;
        int ready = esp_transport_poll_write(c->t, 0);
        if (ready < 0) return -1;
        if (!ready || c->yield()) return STRATUM_WRITE_DEFERRED;
    }
    int n = c->version ? snprintf(c->line, sizeof(c->line), "{\"id\":%d,\"result\":\"%s\",\"error\":null}\n",
                                  c->id, esp_app_get_description()->version)
                       : snprintf(c->line, sizeof(c->line), "{\"id\":%d,\"method\":\"pong\",\"params\":[]}\n", c->id);
    if (n < 0 || n >= (int)sizeof(c->line)) return -1;
    *line = c->line;
    return 0;
}

int STRATUM_V1_control_reply(esp_transport_handle_t t, int id, bool version, bool (*yield_to_candidate)(void))
{
    v1_control_msg c = {.t = t, .id = id, .version = version, .yield = yield_to_candidate};
    return stratum_write_line_prepared(t, TRANSPORT_TIMEOUT_MS, yield_to_candidate != NULL, prepare_control, &c);
}
int STRATUM_V1_pong(esp_transport_handle_t t, int id)
{
    return STRATUM_V1_control_reply(t, id, false, NULL);
}
int STRATUM_V1_send_version(esp_transport_handle_t t, int id)
{
    return STRATUM_V1_control_reply(t, id, true, NULL);
}

/// @param transport Transport to write to
/// @param send_uid Message ID
/// @param username The client’s user name.
/// @param job_id The job ID for the work being submitted.
/// @param extranonce_2 The hex-encoded value of extra nonce 2.
/// @param ntime The hex-encoded time value use in the block header.
/// @param nonce The hex-encoded nonce value to use in the block header.
/// @param version_bits The hex-encoded version bits set by miner (BIP310).
/// @param out_sent_time_us Pointer to store the time when the share was sent.
int STRATUM_V1_submit_share(esp_transport_handle_t transport, int send_uid, const char * username, const char * job_id,
                            const char * extranonce_2, const uint32_t ntime,
                            const uint32_t nonce, const uint32_t version_bits, uint64_t *out_sent_time_us)
{
    char submit_msg[BUFFER_SIZE];
    char time_hex[9], nonce_hex[9], version_hex[9];
    if (out_sent_time_us) *out_sent_time_us = 0;
    snprintf(time_hex, sizeof(time_hex), "%08" PRIx32, ntime);
    snprintf(nonce_hex, sizeof(nonce_hex), "%08" PRIx32, nonce);
    snprintf(version_hex, sizeof(version_hex), "%08" PRIx32, version_bits);
    const char *params[] = {username, job_id, extranonce_2, time_hex, nonce_hex, version_hex};
    if (!stratum_format_request(submit_msg, sizeof(submit_msg), send_uid, "mining.submit", params, 6)) {
        errno = EMSGSIZE; return -1;
    }

    return STRATUM_V1_submit_formatted(transport, send_uid, submit_msg, out_sent_time_us);
}
int STRATUM_V1_submit_formatted(esp_transport_handle_t transport, int send_uid, const char *submit_msg, uint64_t *out_sent_time_us)
{
    if (out_sent_time_us) *out_sent_time_us = 0;
    stamp_tx(send_uid, esp_timer_get_time());
    int ret = stratum_write_line(transport, submit_msg, TRANSPORT_TIMEOUT_MS);
    if (out_sent_time_us && ret > 0) *out_sent_time_us = esp_timer_get_time();
    debug_stratum_tx(submit_msg);
    if (ret <= 0) cancel_tx(send_uid);
    return ret;
}

typedef struct {
    stratum_prepare_line_fn prepare;
    void *arg;
    int uid;
    bool stamped;
} timed_submit_t;

static int prepare_timed_submit(void *arg, const char **line)
{
    timed_submit_t *submit = arg;
    int ret = submit->prepare(submit->arg, line);
    if (ret == 0) {
        stamp_tx(submit->uid, esp_timer_get_time());
        submit->stamped = true;
    }
    return ret;
}

int STRATUM_V1_submit_prepared(esp_transport_handle_t transport, int uid, bool opportunistic,
                               stratum_prepare_line_fn prepare, void *arg, uint64_t *sent_time_us)
{
    timed_submit_t submit = {.prepare = prepare, .arg = arg, .uid = uid};
    int ret = stratum_write_line_prepared(transport, TRANSPORT_TIMEOUT_MS, opportunistic,
                                         prepare_timed_submit, &submit);
    if (sent_time_us) *sent_time_us = ret > 0 ? esp_timer_get_time() : 0;
    if (ret <= 0 && submit.stamped) cancel_tx(uid);
    return ret;
}

int STRATUM_V1_configure_version_rolling(esp_transport_handle_t transport, int send_uid)
{
    char configure_msg[BUFFER_SIZE];
    snprintf(configure_msg, sizeof(configure_msg),
        "{\"id\":%d,\"method\":\"mining.configure\",\"params\":[[\"version-rolling\"],{\"version-rolling.mask\":\"1fffe000\"}]}\n",
        send_uid);
    debug_stratum_tx(configure_msg);

    return stratum_write_line(transport, configure_msg, TRANSPORT_TIMEOUT_MS);
}
