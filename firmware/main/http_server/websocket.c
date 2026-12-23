#include <stdint.h>
#include <stdatomic.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/semphr.h"
#include "esp_log.h"
#include "esp_http_server.h"
#include "websocket.h"
#include "websocket_log.h"
#include "websocket_api.h"
#include "http_server.h"
#include "log_buffer.h"

#define WS_MAX_INBOUND_PAYLOAD 4096

static const char * TAG = "websocket";

typedef struct {
    int fd;
    uint32_t type;
    uint32_t generation;
} ws_client_t;

static ws_client_t clients[MAX_WEBSOCKET_CLIENTS];
static _Atomic int type_counts[WS_TYPE_MAX];
static _Atomic uint32_t type_epochs[WS_TYPE_MAX];
static uint32_t next_generation;
static _Atomic bool broadcast_pending[WS_TYPE_MAX];
static SemaphoreHandle_t clients_mutex = NULL;
static httpd_handle_t server_handle = NULL;
static TaskHandle_t s_websocket_log_task_handle = NULL;

void websocket_set_log_task_handle(TaskHandle_t task_handle)
{
    s_websocket_log_task_handle = task_handle;
}

int websocket_get_active_client_count(WebSocketClientType type)
{
    if (type >= 0 && type < WS_TYPE_MAX) return atomic_load(&type_counts[type]);
    return 0;
}

uint32_t websocket_get_client_epoch(WebSocketClientType type)
{
    if (type >= 0 && type < WS_TYPE_MAX) return atomic_load(&type_epochs[type]);
    return 0;
}

void websocket_log_notify(void)
{
    if (s_websocket_log_task_handle != NULL && websocket_get_active_client_count(WS_TYPE_LOGS) > 0) {
        xTaskNotifyGive(s_websocket_log_task_handle);
    }
}

esp_err_t websocket_add_client(int fd, WebSocketClientType type)
{
    if (fd < 0 || type < 0 || type >= WS_TYPE_MAX || !clients_mutex ||
        xSemaphoreTake(clients_mutex, portMAX_DELAY) != pdTRUE) {
        ESP_LOGE(TAG, "Failed to acquire mutex for adding client");
        return ESP_FAIL;
    }

    esp_err_t ret = ESP_FAIL;
    int slot = -1;
    for (int i = 0; i < MAX_WEBSOCKET_CLIENTS; i++) {
        if (clients[i].fd == fd) {
            bool same = clients[i].type == type;
            xSemaphoreGive(clients_mutex);
            return same ? ESP_OK : ESP_FAIL;
        }
    }
    for (int i = 0; i < MAX_WEBSOCKET_CLIENTS; i++) {
        if (clients[i].fd == -1) {
            clients[i].fd = fd;
            clients[i].type = type;
            clients[i].generation = ++next_generation;
            atomic_fetch_add(&type_counts[type], 1);
            atomic_fetch_add(&type_epochs[type], 1);
            slot = i;
            ret = ESP_OK;
            break;
        }
    }
    xSemaphoreGive(clients_mutex);
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "Max WebSocket clients reached, cannot add fd: %d", fd);
    } else {
        ESP_LOGI(TAG, "Added WebSocket %s client, fd: %d, slot: %d, type_count: %d",
                 type == WS_TYPE_LOGS ? "log" : "api", fd, slot, websocket_get_active_client_count(type));
        if (type == WS_TYPE_LOGS && s_websocket_log_task_handle) xTaskNotifyGive(s_websocket_log_task_handle);
    }
    return ret;
}

void websocket_remove_client(int fd)
{
    if (!clients_mutex || xSemaphoreTake(clients_mutex, portMAX_DELAY) != pdTRUE) return;
    int slot = -1;
    WebSocketClientType type = WS_TYPE_MAX;
    for (int i = 0; i < MAX_WEBSOCKET_CLIENTS; i++) {
        if (clients[i].fd == fd) {
            type = (WebSocketClientType)clients[i].type;
            clients[i].fd = -1;
            clients[i].type = 0;
            atomic_fetch_sub(&type_counts[type], 1);
            atomic_fetch_add(&type_epochs[type], 1);
            slot = i;
            break;
        }
    }
    xSemaphoreGive(clients_mutex);
    if (slot >= 0) {
        ESP_LOGI(TAG, "Removed WebSocket %s client, fd: %d, slot: %d, type_count: %d",
                 type == WS_TYPE_LOGS ? "log" : "api", fd, slot, websocket_get_active_client_count(type));
    }
}

void websocket_send_to_client(int fd, httpd_ws_frame_t *pkt)
{
    if (server_handle == NULL || fd == -1) return;
    if (httpd_ws_get_fd_info(server_handle, fd) != HTTPD_WS_CLIENT_WEBSOCKET) {
        websocket_remove_client(fd);
        return;
    }

    esp_err_t err = httpd_ws_send_frame_async(server_handle, fd, pkt);

    if (err != ESP_OK) {
        ESP_LOGW(TAG,
                 "Send failed: fd=%d err=%s (%d) - removing client",
                 fd,
                 esp_err_to_name(err),
                 err);

        websocket_remove_client(fd);

        esp_err_t close_err = httpd_sess_trigger_close(server_handle, fd);
        if (close_err != ESP_OK) {
            ESP_LOGW(TAG,
                "Failed to trigger HTTP session close for fd=%d: %s (%d)",
                fd,
                esp_err_to_name(close_err),
                close_err);
        }
    }
}

typedef struct {
    WebSocketClientType type;
    httpd_ws_frame_t frame;
    ws_client_t recipients[MAX_WEBSOCKET_CLIENTS];
    size_t count;
    uint8_t payload[];
} ws_broadcast_work_t;

// Only the HTTP server task sends frames; serialize against its control
// frames, handshake and fd close/reuse. One pending job per stream bounds
// allocations and control queue pressure when clients are slow.
static void ws_broadcast_work(void *arg)
{
    ws_broadcast_work_t *work = arg;
    for (size_t i = 0; i < work->count; i++) {
        ws_client_t target = work->recipients[i];
        bool live = false;
        if (xSemaphoreTake(clients_mutex, portMAX_DELAY) == pdTRUE) {
            for (int j = 0; j < MAX_WEBSOCKET_CLIENTS; j++) {
                if (clients[j].fd == target.fd && clients[j].generation == target.generation &&
                    clients[j].type == work->type) {
                    live = true;
                    break;
                }
            }
            xSemaphoreGive(clients_mutex);
        }
        if (live) websocket_send_to_client(target.fd, &work->frame);
    }
    WebSocketClientType type = work->type;
    free(work);
    atomic_store(&broadcast_pending[type], false);
    if (type == WS_TYPE_LOGS) websocket_log_notify();
}

bool websocket_broadcast(WebSocketClientType type, httpd_ws_frame_t *pkt)
{
    if (!server_handle || !clients_mutex || type < 0 || type >= WS_TYPE_MAX ||
        !pkt || (pkt->len && !pkt->payload) || pkt->len > SIZE_MAX - sizeof(ws_broadcast_work_t)) return false;
    if (atomic_exchange(&broadcast_pending[type], true)) return false;
    ws_broadcast_work_t *work = malloc(sizeof(*work) + pkt->len);
    if (!work) goto retry;
    work->type = type;
    work->frame = *pkt;
    if (pkt->len) memcpy(work->payload, pkt->payload, pkt->len);
    work->frame.payload = work->payload;
    work->count = 0;
    if (xSemaphoreTake(clients_mutex, portMAX_DELAY) != pdTRUE) {
        free(work);
        goto retry;
    }
    for (int i = 0; i < MAX_WEBSOCKET_CLIENTS; i++)
        if (clients[i].fd >= 0 && clients[i].type == type)
            work->recipients[work->count++] = clients[i];
    xSemaphoreGive(clients_mutex);
    if (!work->count) {
        free(work);
        atomic_store(&broadcast_pending[type], false);
        return true;
    }
    if (httpd_queue_work(server_handle, ws_broadcast_work, work) == ESP_OK) return true;
    free(work);
retry:
    atomic_store(&broadcast_pending[type], false);
    return false;
}

void websocket_close_fn(httpd_handle_t hd, int fd)
{
    (void)hd;
    websocket_remove_client(fd);
    close(fd);
}

void websocket_init(httpd_handle_t server)
{
    server_handle = server;
    for (int i = 0; i < MAX_WEBSOCKET_CLIENTS; i++) {
        clients[i].fd = -1;
        clients[i].type = 0;
    }

    if (clients_mutex == NULL) {
        clients_mutex = xSemaphoreCreateMutex();
    }
}

esp_err_t websocket_pre_handshake(httpd_req_t *req)
{
    if (is_network_allowed(req) != ESP_OK) {
        httpd_resp_send_err(req, HTTPD_401_UNAUTHORIZED, "Unauthorized");
        return ESP_FAIL;
    }

    int active_clients = 0;
    for (int i = 0; i < WS_TYPE_MAX; i++) {
        active_clients += websocket_get_active_client_count(i);
    }
    if (active_clients >= MAX_WEBSOCKET_CLIENTS) {
        ESP_LOGE(TAG, "Max WebSocket clients reached, rejecting new connection");
        httpd_resp_send_custom_err(req, "429 Too Many Requests", "Max WebSocket clients reached");
        return ESP_FAIL;
    }

    return ESP_OK;
}

esp_err_t websocket_post_handshake(httpd_req_t *req)
{
    WebSocketClientType type = (WebSocketClientType)(uintptr_t)req->user_ctx;
    int fd = httpd_req_to_sockfd(req);
    if (websocket_add_client(fd, type) != ESP_OK) {
        ESP_LOGE(TAG, "Unexpected failure adding client, fd: %d", fd);
        return ESP_FAIL;
    }

    if (type == WS_TYPE_API) {
        websocket_api_on_connect(fd);
    }

    return ESP_OK;
}

esp_err_t websocket_handler(httpd_req_t *req)
{
    // Handle WebSocket frame
    httpd_ws_frame_t ws_pkt;
    memset(&ws_pkt, 0, sizeof(httpd_ws_frame_t));

    // Get frame header to allow ESP-IDF to handle control frames (Ping/Pong/Close)
    esp_err_t ret = httpd_ws_recv_frame(req, &ws_pkt, 0);
    if (ret != ESP_OK) {
        return ret;
    }

    // If there's a payload, drain it
    if (ws_pkt.len > 0) {
        if (ws_pkt.len > WS_MAX_INBOUND_PAYLOAD) return ESP_FAIL;
        uint8_t *buf = (uint8_t *)malloc(ws_pkt.len);
        if (buf) {
            ws_pkt.payload = buf;
            ret = httpd_ws_recv_frame(req, &ws_pkt, ws_pkt.len);
            free(buf);
            return ret;
        }
        return ESP_ERR_NO_MEM;
    }

    return ESP_OK;
}
