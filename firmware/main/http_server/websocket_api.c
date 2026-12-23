#include <string.h>
#include <stdatomic.h>
#include <limits.h>
#include <unistd.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_log.h"
#include "esp_http_server.h"
#include "cJSON.h"
#include "websocket_api.h"
#include "websocket.h"
#include "global_state.h"
#include "system_api_json.h"
#include "cjson_utils.h"

#define WEBSOCKET_API_RATE_LIMIT_MS 500

static const char *TAG = "websocket_api";
static GlobalState *GLOBAL_STATE = NULL;

static _Atomic int prebuffer_len = 256;

/**
 * @brief Builds the JSON update message and broadcasts it.
 * 
 * @param last_state The previous full JSON state (will be used for diffing).
 * @param fd Client file descriptor (-1 for broadcast).
 * @return cJSON* The new full JSON state that should track current reality.
 */
static cJSON* process_and_send_update(cJSON *last_state, int fd)
{
    cJSON *current_full = system_api_get_full_json(GLOBAL_STATE);
    if (!current_full) return last_state; // Keep last state if we failed to generate new one

    cJSON *diff = cJSON_GetDiff(last_state, current_full);
    
    if (diff == NULL) {
        // NULL also signals allocation failure. Do not publish a new
        // baseline unless it is genuinely identical to the old one.
        if (last_state && cJSON_Compare(last_state, current_full, true))
            return current_full;
        cJSON_Delete(current_full);
        return last_state;
    }

    bool queued = true;
    if (diff) {
        cJSON *msg = cJSON_CreateObject();
        if (msg && cJSON_AddStringToObject(msg, "event", "update") &&
            cJSON_AddItemToObject(msg, "data", diff)) {
            char *json_str = cJSON_PrintBuffered(msg, atomic_load(&prebuffer_len), false);
            if (json_str != NULL) {
                int len = strlen(json_str);
                if (len > atomic_load(&prebuffer_len) && len < INT_MAX / 2) atomic_store(&prebuffer_len, len + len / 5);

                httpd_ws_frame_t ws_pkt;
                memset(&ws_pkt, 0, sizeof(httpd_ws_frame_t));
                ws_pkt.payload = (uint8_t *)json_str;
                ws_pkt.len = strlen(json_str);
                ws_pkt.type = HTTPD_WS_TYPE_TEXT;

                if (fd == -1) {
                    queued = websocket_broadcast(WS_TYPE_API, &ws_pkt);
                } else {
                    websocket_send_to_client(fd, &ws_pkt);
                }
                cJSON_free(json_str);
            } else queued = false;
            cJSON_Delete(msg);
        } else {
            cJSON_Delete(msg);
            cJSON_Delete(diff);
            queued = false;
        }
    }

    if (!queued && fd == -1) {
        cJSON_Delete(current_full);
        return last_state;
    }
    return current_full;
}

void websocket_api_on_connect(int fd)
{
    if (GLOBAL_STATE == NULL) {
        ESP_LOGW(TAG, "Cannot send initial state, GLOBAL_STATE not yet initialized");
        return;
    }

    // On connect, we diff against NULL to send the full current state
    cJSON *full = process_and_send_update(NULL, fd);
    cJSON_Delete(full);
}

void websocket_api_task(void *pvParameters)
{
    GLOBAL_STATE = (GlobalState *)pvParameters;
    ESP_LOGI(TAG, "websocket_api_task starting");

    // Wait until network is connected before proceeding
    while (!GLOBAL_STATE->SYSTEM_MODULE.is_connected) {
        vTaskDelay(pdMS_TO_TICKS(100));
    }

    // Initialize the baseline state
    cJSON *last_full_json = NULL;
    uint32_t last_epoch = websocket_get_client_epoch(WS_TYPE_API);

    while (true) {
        vTaskDelay(pdMS_TO_TICKS(WEBSOCKET_API_RATE_LIMIT_MS));

        // If no clients are connected, hibernate to save CPU/Memory churn
        if (websocket_get_active_client_count(WS_TYPE_API) == 0) {
            if (last_full_json) {
                cJSON_Delete(last_full_json);
                last_full_json = NULL;
            }
            continue;
        }

        // A membership change can occur after a producer computed its diff.
        // Resynchronize all clients from a full snapshot on the next tick.
        const uint32_t epoch = websocket_get_client_epoch(WS_TYPE_API);
        if (epoch != last_epoch) {
            cJSON_Delete(last_full_json);
            last_full_json = NULL;
            last_epoch = epoch;
        }
        // Process diff and rotate state
        cJSON *new_full_json = process_and_send_update(last_full_json, -1);
        
        if (new_full_json != last_full_json) {
            cJSON_Delete(last_full_json);
            last_full_json = new_full_json;
        }
    }
}
