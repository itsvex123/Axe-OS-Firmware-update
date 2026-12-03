#include "sv2_clock.h"
#include "esp_netif_sntp.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include <pthread.h>
static portMUX_TYPE clock_lock = portMUX_INITIALIZER_UNLOCKED;
static pthread_mutex_t init_lock = PTHREAD_MUTEX_INITIALIZER;
static uint64_t sync_unix;
static int64_t sync_monotonic_us;
static bool started;
static void clock_synchronized(struct timeval *tv)
{
    if (tv->tv_sec <= 0) return;
    int64_t now = esp_timer_get_time();
    taskENTER_CRITICAL(&clock_lock);
    sync_unix = (uint64_t)tv->tv_sec;
    sync_monotonic_us = now;
    taskEXIT_CRITICAL(&clock_lock);
}
esp_err_t sv2_clock_start(void)
{
    pthread_mutex_lock(&init_lock);
    if (started) {
        pthread_mutex_unlock(&init_lock);
        return ESP_OK;
    }
    esp_sntp_config_t config = ESP_NETIF_SNTP_DEFAULT_CONFIG("pool.ntp.org");
    config.sync_cb = clock_synchronized;
    config.wait_for_sync = false;
    esp_err_t ret = esp_netif_sntp_init(&config);
    if (ret == ESP_OK) started = true;
    pthread_mutex_unlock(&init_lock);
    return ret;
}
uint64_t sv2_clock_now(void)
{
    taskENTER_CRITICAL(&clock_lock);
    uint64_t unix_time = sync_unix;
    int64_t elapsed = esp_timer_get_time() - sync_monotonic_us;
    taskEXIT_CRITICAL(&clock_lock);
    if (!unix_time || elapsed < 0) return 0;
    return unix_time + (uint64_t)elapsed / 1000000;
}
