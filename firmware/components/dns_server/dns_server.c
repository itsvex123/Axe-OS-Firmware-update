/*
 * SPDX-FileCopyrightText: 2021-2023 Espressif Systems (Shanghai) CO LTD
 *
 * SPDX-License-Identifier: Unlicense OR CC0-1.0
 */

#include <inttypes.h>
#include <errno.h>
#include <strings.h>
#include <sys/param.h>

#include "esp_check.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_system.h"

#include "dns_server.h"
#include "dns_packet.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/semphr.h"
#include <stdatomic.h>
#include "lwip/err.h"
#include "lwip/netdb.h"
#include "lwip/sockets.h"
#include "lwip/sys.h"

#define DNS_PORT (53)
#define DNS_MAX_LEN (256)

#define OPCODE_MASK (0x7800)
#define QR_FLAG (1 << 7)
#define QD_TYPE_A (0x0001)
#define ANS_TTL_SEC (300)

static const char * TAG = "dns_server";

struct dns_server_handle {
    atomic_bool started;
    TaskHandle_t task;
    SemaphoreHandle_t finished;
    int num_of_entries;
    dns_entry_pair_t entry[];
};
static bool ap_ip(esp_netif_ip_info_t *info) {
    esp_netif_t *ap = esp_netif_get_handle_from_ifkey("WIFI_AP_DEF");
    return ap && esp_netif_is_netif_up(ap) &&
           esp_netif_get_ip_info(ap, info) == ESP_OK && info->ip.addr && info->netmask.addr;
}
static uint32_t lookup(const char *name, void *ctx) {
    dns_server_handle_t h = ctx;
    for (int i=0; i<h->num_of_entries; i++) {
        if (strcmp(h->entry[i].name, "*") && strcasecmp(h->entry[i].name, name)) continue;
        if (!h->entry[i].if_key) return h->entry[i].ip.addr;
        esp_netif_ip_info_t info;
        if (ap_ip(&info)) return info.ip.addr;
    }
    return 0;
}
void dns_server_task(void *pvParameters) {
    dns_server_handle_t h = pvParameters;
    // Wait idle while AP is down; bind to AP's actual address, never INADDR_ANY.
    while (atomic_load(&h->started)) {
        esp_netif_ip_info_t info;
        if (!ap_ip(&info)) { vTaskDelay(pdMS_TO_TICKS(500)); continue; }
        int sock = socket(AF_INET, SOCK_DGRAM, IPPROTO_IP);
        if (sock < 0) { vTaskDelay(pdMS_TO_TICKS(500)); continue; }
        struct timeval timeout = {.tv_sec=0,.tv_usec=500000};
        struct sockaddr_in dest = {.sin_family=AF_INET,.sin_port=htons(DNS_PORT),.sin_addr.s_addr=info.ip.addr};
        if (setsockopt(sock,SOL_SOCKET,SO_RCVTIMEO,&timeout,sizeof(timeout)) || bind(sock,(struct sockaddr*)&dest,sizeof(dest))) {
            close(sock); vTaskDelay(pdMS_TO_TICKS(500)); continue;
        }
        while (atomic_load(&h->started)) {
            esp_netif_ip_info_t current;
            if (!ap_ip(&current) || current.ip.addr != info.ip.addr) break;
            uint8_t rx[DNS_MAX_LEN+1], reply[DNS_MAX_LEN];
            struct sockaddr_in source;
            socklen_t slen=sizeof(source);
            int n=recvfrom(sock,rx,sizeof(rx),0,(struct sockaddr*)&source,&slen);
            if(n<0) { if(errno==EAGAIN || errno==EWOULDBLOCK || errno==EINTR) continue; break; }
            if(n>DNS_MAX_LEN || source.sin_family!=AF_INET ||
               (source.sin_addr.s_addr & info.netmask.addr)!=(info.ip.addr & info.netmask.addr) ||
               !ap_ip(&current) || current.ip.addr!=info.ip.addr) continue;
            int r=captive_dns_reply(rx,n,reply,sizeof(reply),lookup,h);
            if(r>0) sendto(sock,reply,r,0,(struct sockaddr*)&source,slen);
        }
        close(sock);
    }
    xSemaphoreGive(h->finished);
    vTaskDelete(NULL);
}

dns_server_handle_t start_dns_server(dns_server_config_t * config)
{
    if (!config || config->num_of_entries <= 0 || config->num_of_entries > DNS_SERVER_MAX_ITEMS) return NULL;
    dns_server_handle_t handle = calloc(1, sizeof(struct dns_server_handle) + config->num_of_entries * sizeof(dns_entry_pair_t));
    ESP_RETURN_ON_FALSE(handle, NULL, TAG, "Failed to allocate dns server handle");

    atomic_init(&handle->started, true);
    handle->finished = xSemaphoreCreateBinary();
    if (!handle->finished) { free(handle); return NULL; }
    handle->num_of_entries = config->num_of_entries;
    memcpy(handle->entry, config->item, config->num_of_entries * sizeof(dns_entry_pair_t));

    if (xTaskCreateWithCaps(dns_server_task, "dns_server", 8192, handle, 5, &handle->task, MALLOC_CAP_SPIRAM) != pdPASS) { vSemaphoreDelete(handle->finished); free(handle); return NULL; }
    return handle;
}

void stop_dns_server(dns_server_handle_t handle)
{
    if (handle) {
        atomic_store(&handle->started, false);
        xSemaphoreTake(handle->finished, portMAX_DELAY);
        vSemaphoreDelete(handle->finished);
        free(handle);
    }
}
