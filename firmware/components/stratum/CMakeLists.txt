idf_component_register(
SRCS
    "utils.c"
    "mining.c"
    "mining_target.c"
    "version_mask.c"
    "stratum_api.c"
    "stratum_socket.c"
    "stratum_write.c"
    "stratum_format.c"
    "stratum_reader.c"
    "stratum_v1_transport.c"
    "coinbase_decoder.c"
    "segwit_addr.c"
    "base58.c"

INCLUDE_DIRS
    "include"

REQUIRES
    "mbedtls"
    "app_update"
    "esp_timer"
    "tcp_transport"
    "esp_netif"
    "esp_psram"
)
