#ifndef STRATUM_SOCKET_H_
#define STRATUM_SOCKET_H_

#include <stdint.h>
#include "esp_err.h"
#include "esp_transport.h"
#include <lwip/sockets.h>
#include <lwip/netdb.h>

// Resolve once at connect time. Each alternative gets a fresh transport.
typedef esp_transport_handle_t (*stratum_transport_factory)(void *context);
esp_transport_handle_t stratum_socket_connect_pool(const char *hostname, uint16_t port, int timeout_ms,
    stratum_transport_factory create, void *context, int *connected_family);

// Apply the common pool-socket options (timeouts, TCP_NODELAY, keepalive) used
// by both the SV1 and SV2 stratum tasks.
void stratum_socket_set_options(esp_transport_handle_t transport);

#endif /* STRATUM_SOCKET_H_ */
