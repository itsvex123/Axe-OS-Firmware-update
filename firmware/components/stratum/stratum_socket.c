#include "stratum_socket.h"

#include "esp_log.h"
#include "esp_netif.h"
#include "esp_timer.h"

#include <errno.h>
#include <inttypes.h>
#include <stdio.h>
#include <stdbool.h>
#include <string.h>

static const char *TAG = "stratum_socket";

enum { POOL_ADDRESS_LIMIT = 3 };
typedef struct { char ip[INET6_ADDRSTRLEN + 16]; int family; } pool_address;

static bool add_address(pool_address *addrs, unsigned *n, const struct addrinfo *p)
{
    if (!p->ai_addr || *n >= POOL_ADDRESS_LIMIT) return false;
    const void *src;
    uint32_t zone = 0;
    if (p->ai_family == AF_INET && p->ai_addrlen >= sizeof(struct sockaddr_in)) {
        src = &((const struct sockaddr_in *)p->ai_addr)->sin_addr;
    } else if (p->ai_family == AF_INET6 && p->ai_addrlen >= sizeof(struct sockaddr_in6)) {
        const struct sockaddr_in6 *a = (const struct sockaddr_in6 *)p->ai_addr;
        src = &a->sin6_addr;
        if (IN6_IS_ADDR_LINKLOCAL(&a->sin6_addr)) {
            zone = a->sin6_scope_id;
            if (!zone) {
                esp_netif_t *sta = esp_netif_get_handle_from_ifkey("WIFI_STA_DEF");
                int idx = sta ? esp_netif_get_netif_impl_index(sta) : 0;
                if (idx <= 0) return false;
                zone = (uint32_t)idx;
            }
        }
    } else return false;
    pool_address *a = addrs + *n;
    if (!inet_ntop(p->ai_family, src, a->ip, sizeof(a->ip))) return false;
    if (zone) {
        size_t used = strlen(a->ip);
        snprintf(a->ip + used, sizeof(a->ip) - used, "%%%" PRIu32, zone);
    }
    for (unsigned i = 0; i < *n; i++) if (!strcmp(addrs[i].ip, a->ip)) return false;
    a->family = p->ai_family;
    ++*n;
    return true;
}

esp_transport_handle_t stratum_socket_connect_pool(const char *hostname, uint16_t port, int timeout_ms,
    stratum_transport_factory create, void *context, int *connected_family)
{
    if (!hostname || !hostname[0] || !port || !create || timeout_ms <= 0) return NULL;
    struct addrinfo hints = {.ai_family=AF_UNSPEC, .ai_socktype=SOCK_STREAM, .ai_protocol=IPPROTO_TCP, .ai_flags=AI_NUMERICSERV};
    struct addrinfo *res = NULL;
    char service[6];
    snprintf(service, sizeof(service), "%u", port);
    if (getaddrinfo(hostname, service, &hints, &res) != 0 || !res) return NULL;
    pool_address addresses[POOL_ADDRESS_LIMIT];
    unsigned count = 0;
    // Prefer IPv4, but reserve an opportunity for IPv6 when both exist.
    for (unsigned pass = 0; pass < 3 && count < POOL_ADDRESS_LIMIT; ++pass) {
        for (const struct addrinfo *a = res; a && count < POOL_ADDRESS_LIMIT; a = a->ai_next) {
            if (pass < 2 && a->ai_family != (pass == 0 ? AF_INET : AF_INET6)) continue;
            if (add_address(addresses, &count, a) && pass < 2) break;
        }
    }
    freeaddrinfo(res);
    int64_t deadline = esp_timer_get_time() + (int64_t)timeout_ms * 1000;
    for (unsigned i = 0; i < count; ++i) {
        esp_transport_handle_t t = create(context);
        if (!t) return NULL;
        int64_t left = deadline - esp_timer_get_time();
        if (left > 0) {
            int ms = (int)((left + 999) / 1000);
            int reserve = (int)(count - i - 1) * 1000;
            if (reserve) ms = ms > reserve ? ms - reserve : (ms + (int)(count - i) - 1) / (int)(count - i);
            if (esp_transport_connect(t, addresses[i].ip, port, ms) == ESP_OK) {
                if (connected_family) *connected_family = addresses[i].family;
                stratum_socket_set_options(t);
                return t;
            }
        }
        esp_transport_close(t);
        esp_transport_destroy(t);
        if (left <= 0) break;
    }
    ESP_LOGW(TAG, "Could not reach %s:%u using its resolved addresses", hostname, port);
    return NULL;
}

void stratum_socket_set_options(esp_transport_handle_t transport)
{
    int sock = esp_transport_get_socket(transport);
    if (sock < 0) {
        ESP_LOGE(TAG, "Failed to get socket from transport");
        return;
    }

    // Send and receive timeouts
    struct timeval snd_timeout = { .tv_sec = 5, .tv_usec = 0 };
    struct timeval rcv_timeout = { .tv_sec = 60 * 3, .tv_usec = 0 };
    if (setsockopt(sock, SOL_SOCKET, SO_SNDTIMEO, &snd_timeout, sizeof(snd_timeout)) < 0) {
        ESP_LOGE(TAG, "Failed to set SO_SNDTIMEO");
    }
    if (setsockopt(sock, SOL_SOCKET, SO_RCVTIMEO, &rcv_timeout, sizeof(rcv_timeout)) < 0) {
        ESP_LOGE(TAG, "Failed to set SO_RCVTIMEO");
    }

    // Disable Nagle's algorithm so share submits are sent immediately. Stratum
    // frames can be written in more than one segment; with Nagle on, later
    // segments are held until earlier ones are ACKed, which collides with the
    // pool's delayed-ACK and adds latency per submit.
    int nodelay = 1;
    if (setsockopt(sock, IPPROTO_TCP, TCP_NODELAY, &nodelay, sizeof(nodelay)) < 0) {
        ESP_LOGE(TAG, "Failed to set TCP_NODELAY");
    }

    // Keepalive
    int keepalive = 1;
    if (setsockopt(sock, SOL_SOCKET, SO_KEEPALIVE, &keepalive, sizeof(keepalive)) < 0) {
        ESP_LOGE(TAG, "Failed to set SO_KEEPALIVE");
    }
    int keepidle = 60;  // seconds before sending keepalive probes
    int keepintvl = 10; // seconds between keepalive probes
    int keepcnt = 3;    // number of keepalive probes before dropping
    if (setsockopt(sock, IPPROTO_TCP, TCP_KEEPIDLE, &keepidle, sizeof(keepidle)) < 0) {
        ESP_LOGE(TAG, "Failed to set TCP_KEEPIDLE");
    }
    if (setsockopt(sock, IPPROTO_TCP, TCP_KEEPINTVL, &keepintvl, sizeof(keepintvl)) < 0) {
        ESP_LOGE(TAG, "Failed to set TCP_KEEPINTVL");
    }
    if (setsockopt(sock, IPPROTO_TCP, TCP_KEEPCNT, &keepcnt, sizeof(keepcnt)) < 0) {
        ESP_LOGE(TAG, "Failed to set TCP_KEEPCNT");
    }
}
