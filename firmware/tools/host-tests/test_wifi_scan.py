"""Exercise the actual scan function using an IDF API stub and guard canaries."""
import os
from pathlib import Path
import subprocess
import tempfile

root = Path(__file__).resolve().parents[2]
source = (root / "components/connect/connect.c").read_text()
start = source.index("esp_err_t wifi_scan(")
end = source.index("\nstatic void ip_timeout_callback", start)
scan = source[start:end]
timer_start = source.index("static void schedule_wifi_retry(void)")
timer_end = source.index("static wifi_ap_record_t ap_info", timer_start)
retry = source[timer_start:timer_end]
assert "Still scanning, ignore wifi event." not in source, "Do not discard IP/Wi-Fi events during scans"
assert "&& !atomic_load(&is_scanning)" in source
assert "if (atomic_load(&is_scanning)) schedule_wifi_retry();" in source
harness = r'''
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdatomic.h>
#include <string.h>
#include <stdio.h>
#define MAX_AP_COUNT 20
#define ESP_OK 0
#define ESP_ERR_INVALID_STATE 1
#define ESP_ERR_WIFI_TIMEOUT 2
#define ESP_FAIL 3
#define ESP_LOGW(...) ((void)0)
typedef int esp_err_t;
typedef struct { bool show_hidden; } wifi_scan_config_t;
typedef struct { unsigned char ssid[33]; int rssi, authmode; } wifi_ap_record_t;
typedef wifi_ap_record_t wifi_ap_record_simple_t;
static atomic_bool is_scanning = false;
static wifi_ap_record_t ap_info[MAX_AP_COUNT];
static unsigned start_calls, record_calls, clear_calls, stop_calls;
#define pdPASS 1
#define pdFALSE 0
#define pdMS_TO_TICKS(x) (x)
#define ESP_LOGE(...) ((void)0)
typedef void *TimerHandle_t;
typedef int StaticTimer_t;
static TimerHandle_t retry_timer;
static StaticTimer_t retry_timer_storage;
static bool retry_pending, retry_fallback_used;
static int timer_reset_ok, immediate_connects, creates, resets;
static void post_wifi_retry(TimerHandle_t t) { (void)t; }
static TimerHandle_t xTimerCreateStatic(const char *name, int period, int repeat, void *id, void (*cb)(TimerHandle_t), StaticTimer_t *storage) {
    (void)name; (void)id; assert(period==5000 && repeat==0 && cb==post_wifi_retry);
    creates++;
    return storage;
}
static int xTimerReset(TimerHandle_t t, int wait) { assert(t && wait==1); resets++; return timer_reset_ok; }
static void esp_wifi_connect(void) { immediate_connects++; }
static unsigned discovered = 42;
static esp_err_t start_error, record_error;
static esp_err_t esp_wifi_scan_start(const wifi_scan_config_t *config, bool block) {
    assert(!config->show_hidden && block && atomic_load(&is_scanning));
    start_calls++;
    return start_error;
}
static esp_err_t esp_wifi_scan_get_ap_records(uint16_t *count, wifi_ap_record_t *records) {
    record_calls++;
    assert(*count == MAX_AP_COUNT);
    if (record_error) return record_error;
    if (*count > discovered) *count = discovered;
    for (int i=0; i<*count; ++i) { records[i].ssid[0]='A'; records[i].rssi=-i; }
    return ESP_OK;
}
static void esp_wifi_clear_ap_list(void) { clear_calls++; }
static void esp_wifi_scan_stop(void) { stop_calls++; }
'''
tests = r'''
int main(void) {
    struct { wifi_ap_record_simple_t items[MAX_AP_COUNT]; uint32_t guard; } out={.guard=0x12345678};
    uint16_t count=0;
    assert(wifi_scan(out.items,&count)==ESP_OK && count==20);
    assert(out.guard==0x12345678 && out.items[19].rssi==-19);
    assert(start_calls==1 && record_calls==1);
    discovered=0;
    assert(wifi_scan(out.items,&count)==ESP_OK && count==0);
    discovered=3;
    assert(wifi_scan(out.items,&count)==ESP_OK && count==3);
    record_error=ESP_FAIL;
    assert(wifi_scan(out.items,&count)==ESP_FAIL && count==0 && clear_calls==1);
    record_error=ESP_OK; start_error=ESP_ERR_WIFI_TIMEOUT;
    assert(wifi_scan(out.items,&count)==ESP_ERR_WIFI_TIMEOUT && count==0);
    assert(clear_calls==2 && stop_calls==1);
    start_error=ESP_ERR_INVALID_STATE;
    assert(wifi_scan(out.items,&count)==ESP_ERR_INVALID_STATE && count==0);
    assert(clear_calls==2 && !atomic_load(&is_scanning));
    start_error=ESP_OK; atomic_store(&is_scanning,true);
    assert(wifi_scan(out.items,&count)==ESP_ERR_INVALID_STATE);
    assert(start_calls==6 && atomic_load(&is_scanning));
    atomic_store(&is_scanning,false);
    assert(wifi_scan(out.items,&count)==ESP_OK && count==3);
    // Timer command queue saturation cannot produce a reconnect on every
    // disconnect event, including if the event arrives during a scan.
    atomic_store(&is_scanning, true);
    for (unsigned i=0; i<20; i++) schedule_wifi_retry();
    assert(retry_pending && creates==1 && resets==20 && immediate_connects==1);
    timer_reset_ok=1; schedule_wifi_retry();
    assert(immediate_connects==1 && !retry_fallback_used);
    timer_reset_ok=0; schedule_wifi_retry(); schedule_wifi_retry();
    assert(immediate_connects==2 && retry_fallback_used);
    puts("Wi-Fi scan: capacity, failure cleanup, timeout, concurrent scan gate and retry hooks passed");
}
'''
with tempfile.TemporaryDirectory() as tmp:
    src=Path(tmp)/"scan.c"; exe=Path(tmp)/"scan"
    src.write_text(harness+scan+retry+tests)
    subprocess.run(["gcc",os.environ.get("HOST_TEST_OPT","-O0"),"-g","-std=gnu11","-Wall","-Wextra","-Werror","-fno-pie","-no-pie","-fsanitize=address,undefined",str(src),"-o",str(exe)],check=True)
    subprocess.run([str(exe)],check=True,env=dict(os.environ,ASAN_OPTIONS="detect_leaks=0"))
