#include <inttypes.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/time.h>
#include "cJSON.h"

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/queue.h"
#include "driver/gpio.h"
#include "esp_log.h"
#include "esp_check.h"
#include "esp_attr.h"
#include "esp_system.h"
#include "mining_checkpoint.h"
#include "share_sender.h"
#include "esp_partition.h"
#include "esp_image_format.h"
#include "esp_ota_ops.h"

#include "driver/gpio.h"
#include "esp_app_desc.h"
#include "esp_timer.h"
#include "esp_heap_caps.h"

#include "global_state.h"
#include "system.h"
#include "connect.h"
#include "nvs_config.h"
#include "display.h"
#include "input.h"
#include "screen.h"
#include "vcore.h"
#include "thermal.h"
#include "utils.h"
#include "self_test.h"
#include "filesystem.h"
#include "embedded_web_ui.h"
#include "work_queue.h"
#include "hashrate_monitor_task.h"

#define MINING_CHECKPOINT_KEY "vex_minstats1"
#define NOINIT_SENTINEL_VALUE 0x4C4F4732       // "LOG2" in hex

typedef struct
{
    uint64_t total_uptime;            // Total uptime in seconds
    uint64_t cumulative_hashes_high;  // High 64 bits of 128-bit cumulative hash count
    uint64_t cumulative_hashes_low;   // Low 64 bits of 128-bit cumulative hash count
    uint32_t sentinel;                // Magic value to detect valid noinit data
} NoinitState;    

__NOINIT_ATTR static NoinitState noinit_state; // Noinit state survives soft reboots but is lost on power cycle
static uint64_t last_update_time_ms;
__NOINIT_ATTR static retained_best_t retained_best[2];
static portMUX_TYPE mining_checkpoint_mux = portMUX_INITIALIZER_UNLOCKED;
static mining_checkpoint_t last_checkpoint;
static bool warm_stats_boot(void)
{
    esp_reset_reason_t reason = esp_reset_reason();
    return reason == ESP_RST_SW || reason == ESP_RST_PANIC ||
           reason == ESP_RST_WDT || reason == ESP_RST_TASK_WDT || reason == ESP_RST_INT_WDT;
}
static uint64_t total_uptime_at_system_start;

static const char * TAG = "system";

//local function prototypes
static esp_err_t ensure_overheat_mode_config();

static bool parse_pool_config_json(const char *json_str, PoolConfig *cfg, int index) {
    // Set default values first
    cfg->protocol = STRATUM_PROTOCOL_V1;
    cfg->url = strdup(index == 0 ? CONFIG_STRATUM_URL : "");
    cfg->port = index == 0 ? CONFIG_STRATUM_PORT : 3333;
    cfg->user = strdup(index == 0 ? CONFIG_STRATUM_USER : "");
    cfg->pass = strdup(index == 0 ? CONFIG_STRATUM_PW : "x");
    cfg->difficulty = index == 0 ? CONFIG_STRATUM_DIFFICULTY : 0;
#ifdef CONFIG_STRATUM_EXTRANONCE_SUBSCRIBE
    cfg->extranonce_subscribe = true;
#else
    cfg->extranonce_subscribe = false;
#endif
    cfg->tls = index == 0 ? CONFIG_STRATUM_TLS : 0;
    cfg->cert = strdup("");
    cfg->decode_coinbase_tx = true;
    cfg->sv2_channel_type = SV2_CHANNEL_EXTENDED;
    cfg->sv2_authority_pubkey = strdup("");
    cfg->sv2_require_auth = false;

    if (!json_str || strlen(json_str) == 0) {
        return true;
    }

    cJSON *root = cJSON_Parse(json_str);
    if (!root) {
        return false;
    }

    cJSON *item;

    item = cJSON_GetObjectItem(root, "stratumProtocol");
    if (item && cJSON_IsString(item)) {
        stratum_protocol_t p = stratum_protocol_from_string(item->valuestring);
        if (p != STRATUM_PROTOCOL_UNKNOWN) cfg->protocol = p;
    }

    item = cJSON_GetObjectItem(root, "stratumURL");
    if (item && cJSON_IsString(item)) {
        free(cfg->url);
        cfg->url = strdup(item->valuestring);
    }

    item = cJSON_GetObjectItem(root, "stratumPort");
    if (item && cJSON_IsNumber(item)) {
        cfg->port = item->valueint;
    }

    item = cJSON_GetObjectItem(root, "stratumUser");
    if (item && cJSON_IsString(item)) {
        free(cfg->user);
        cfg->user = strdup(item->valuestring);
    }

    item = cJSON_GetObjectItem(root, "stratumPassword");
    if (item && cJSON_IsString(item)) {
        free(cfg->pass);
        cfg->pass = strdup(item->valuestring);
    }

    item = cJSON_GetObjectItem(root, "stratumSuggestedDifficulty");
    if (item && cJSON_IsNumber(item)) {
        cfg->difficulty = item->valueint;
    }

    item = cJSON_GetObjectItem(root, "stratumExtranonceSubscribe");
    if (item && (cJSON_IsBool(item) || cJSON_IsNumber(item))) {
        cfg->extranonce_subscribe = cJSON_IsTrue(item) || (cJSON_IsNumber(item) && item->valueint != 0);
    }

    item = cJSON_GetObjectItem(root, "stratumTLS");
    if (item && cJSON_IsNumber(item)) {
        cfg->tls = item->valueint;
    }

    item = cJSON_GetObjectItem(root, "stratumCert");
    if (item && cJSON_IsString(item)) {
        free(cfg->cert);
        cfg->cert = strdup(item->valuestring);
    }

    item = cJSON_GetObjectItem(root, "stratumDecodeCoinbase");
    if (item && (cJSON_IsBool(item) || cJSON_IsNumber(item))) {
        cfg->decode_coinbase_tx = cJSON_IsTrue(item) || (cJSON_IsNumber(item) && item->valueint != 0);
    }

    item = cJSON_GetObjectItem(root, "stratumV2ChannelType");
    if (item && cJSON_IsString(item)) {
        sv2_channel_type_t t = sv2_channel_type_from_string(item->valuestring);
        if (t != SV2_CHANNEL_UNKNOWN) cfg->sv2_channel_type = t;
    }

    item = cJSON_GetObjectItem(root, "stratumV2AuthorityPubkey");
    if (item && cJSON_IsString(item)) {
        free(cfg->sv2_authority_pubkey);
        cfg->sv2_authority_pubkey = strdup(item->valuestring);
    }

    item = cJSON_GetObjectItem(root, "stratumV2RequireAuth");
    if (item && (cJSON_IsBool(item) || cJSON_IsNumber(item))) {
        cfg->sv2_require_auth = cJSON_IsTrue(item) || (cJSON_IsNumber(item) && item->valueint != 0);
    }

    cJSON_Delete(root);
    return true;
}

void SYSTEM_check_firmware_migration(void)
{
    const esp_app_desc_t *app_desc = esp_app_get_description();
    char current_fp[80];
    snprintf(current_fp, sizeof(current_fp), "%s_%s_%s", app_desc->version, app_desc->date, app_desc->time);

    char *last_fw_fp = nvs_config_get_string(NVS_CONFIG_LAST_FW_FINGERPRINT);
    if (!last_fw_fp || strcmp(last_fw_fp, current_fp) != 0) {
        if (nvs_config_get_bool(NVS_CONFIG_USE_CUSTOM_WWW)) {
            ESP_LOGI(TAG, "Firmware build changed (%s -> %s). Resetting custom WWW to default (false).⁠​‌‌​​​‌​​‌‌​‌​​‌​‌‌‌​‌​​​‌‌​​​​‌​‌‌‌‌​​​​‌‌​​‌​‌⁠",
                     (last_fw_fp && strlen(last_fw_fp) > 0) ? last_fw_fp : "none", current_fp);
            nvs_config_set_bool(NVS_CONFIG_USE_CUSTOM_WWW, false);
        }
        nvs_config_set_string(NVS_CONFIG_LAST_FW_FINGERPRINT, current_fp);
    }
    free(last_fw_fp);
}

void SYSTEM_reset_custom_www(void)
{
    nvs_config_set_bool(NVS_CONFIG_USE_CUSTOM_WWW, false);
    nvs_config_set_string(NVS_CONFIG_LAST_FW_FINGERPRINT, "");
}

void SYSTEM_init_system(GlobalState * GLOBAL_STATE)
{
    SystemModule * module = &GLOBAL_STATE->SYSTEM_MODULE;

    module->screen_page = 0;
    module->shares_accepted = 0;
    module->shares_rejected = 0;
    module->best_session_nonce_diff = 0;
    module->start_time_us = esp_timer_get_time();
    module->lastClockSync = 0;
    module->block_found = 0;
    module->show_new_block = false;

    const bool warm = warm_stats_boot();
    if (!warm || noinit_state.sentinel != NOINIT_SENTINEL_VALUE) {
        memset(&noinit_state, 0, sizeof(noinit_state));
        noinit_state.sentinel = NOINIT_SENTINEL_VALUE;
        memset(retained_best, 0, sizeof(retained_best));
    }

    const mining_checkpoint_t legacy = {
        .uptime = nvs_config_get_u64(NVS_CONFIG_TOTAL_UPTIME),
        .hashes_hi = nvs_config_get_u64(NVS_CONFIG_CUMULATIVE_HASHES_HIGH),
        .hashes_lo = nvs_config_get_u64(NVS_CONFIG_CUMULATIVE_HASHES_LOW),
        .best = nvs_config_get_u64(NVS_CONFIG_BEST_DIFF),
    };
    if (!nvs_config_read_idle_blob(MINING_CHECKPOINT_KEY, &last_checkpoint, sizeof(last_checkpoint)))
        last_checkpoint = legacy;
    mining_checkpoint_t restored = last_checkpoint;
    if (legacy.uptime > restored.uptime) restored.uptime = legacy.uptime;
    if (mining_hashes_after(&legacy, &restored)) {
        restored.hashes_hi = legacy.hashes_hi;
        restored.hashes_lo = legacy.hashes_lo;
    }
    if (legacy.best > restored.best) restored.best = legacy.best;
    uint64_t hot_best = mining_best_read(retained_best);
    module->best_nonce_diff = hot_best > restored.best ? hot_best : restored.best;
    mining_best_note(retained_best, module->best_nonce_diff);
    if (restored.uptime > noinit_state.total_uptime) noinit_state.total_uptime = restored.uptime;
    total_uptime_at_system_start = noinit_state.total_uptime;
    const mining_checkpoint_t hot = {
        .hashes_hi = noinit_state.cumulative_hashes_high, .hashes_lo = noinit_state.cumulative_hashes_low
    };
    if (mining_hashes_after(&restored, &hot)) {
        noinit_state.cumulative_hashes_high = restored.hashes_hi;
        noinit_state.cumulative_hashes_low = restored.hashes_lo;
    }

    // Initialize network address strings
    strcpy(module->ip_addr_str, "");
    strcpy(module->ipv6_addr_str, "");
    strcpy(module->wifi_status, "Initializing...");
    
    // Load a stable runtime configuration before any socket task or HTTP user.
    pthread_mutex_init(&module->pool_settings_lock, NULL);
    for (int i = 0; i < MAX_POOLS; i++) {
        char *json = nvs_config_get_string_indexed(NVS_CONFIG_POOL, i);
        parse_pool_config_json(json, &module->pools[i], i);
        free(json);
    }

    // load primary and secondary pool index selectors
    module->primary_pool_index = nvs_config_get_u16(NVS_CONFIG_PRIMARY_POOL_INDEX);
    module->secondary_pool_index = nvs_config_get_u16(NVS_CONFIG_SECONDARY_POOL_INDEX);

    if (module->primary_pool_index >= MAX_POOLS) {
        module->primary_pool_index = 0;
    }
    if (module->secondary_pool_index >= MAX_POOLS) {
        module->secondary_pool_index = 1;
    }

    // use fallback stratum
    module->use_fallback_stratum = nvs_config_get_bool(NVS_CONFIG_USE_FALLBACK_STRATUM);

    // set based on config
    module->is_using_fallback = module->use_fallback_stratum;

    // Initialize pool connection info
    strcpy(module->pool_connection_info, "Not Connected");

    // Initialize overheat_mode
    module->overheat_mode = nvs_config_get_bool(NVS_CONFIG_OVERHEAT_MODE);
    ESP_LOGI(TAG, "Initial overheat_mode value: %d", module->overheat_mode);

    module->mining_paused = false;
    module->pools_unavailable = false;

    //Initialize power_fault fault mode
    module->power_fault = 0;

    // set the best diff string
    suffixString(module->best_nonce_diff, module->best_diff_string, DIFF_STRING_SIZE, 0);
    suffixString(module->best_session_nonce_diff, module->best_session_diff_string, DIFF_STRING_SIZE, 0);

    // Load stratum protocol selection from the active pool configuration
    uint16_t active_pool_idx = module->is_using_fallback ? module->secondary_pool_index : module->primary_pool_index;
    GLOBAL_STATE->stratum_protocol = module->pools[active_pool_idx].protocol;
    GLOBAL_STATE->sv2_conn = NULL;

    // Initialize mutexes
    pthread_mutex_init(&GLOBAL_STATE->valid_jobs_lock, NULL);
    stratum_v1_transport_guard_init(&GLOBAL_STATE->v1_transport_guard, &GLOBAL_STATE->transport);
    stratum_v1_transport_guard_init(&GLOBAL_STATE->v2_transport_guard, &GLOBAL_STATE->transport);
    GLOBAL_STATE->stratum_mux = (portMUX_TYPE)portMUX_INITIALIZER_UNLOCKED;

    // Allocate the job tracking tables here rather than in create_jobs_task().
    // The stratum tasks touch valid_jobs (SYSTEM_clean_jobs_queue) as soon as they
    // connect, so tying the allocation to create_jobs_task actually starting is a
    // NULL dereference waiting to happen if that task ever fails to spawn.
    GLOBAL_STATE->ASIC_TASK_MODULE.active_jobs = heap_caps_calloc(MAX_ASIC_JOBS, sizeof(bm_job *), MALLOC_CAP_SPIRAM);
    GLOBAL_STATE->valid_jobs = heap_caps_calloc(MAX_ASIC_JOBS, sizeof(uint8_t), MALLOC_CAP_SPIRAM);
    if (GLOBAL_STATE->ASIC_TASK_MODULE.active_jobs == NULL || GLOBAL_STATE->valid_jobs == NULL) {
        ESP_LOGE(TAG, "Failed to allocate job tracking tables");
        abort();
    }
}

void SYSTEM_init_versions(GlobalState * GLOBAL_STATE)
{
    const esp_app_desc_t *app_desc = esp_app_get_description();
    
    // Store the firmware version
    GLOBAL_STATE->SYSTEM_MODULE.version = strdup(app_desc->version);
    if (GLOBAL_STATE->SYSTEM_MODULE.version == NULL) {
        ESP_LOGE(TAG, "Failed to allocate memory for version");
        GLOBAL_STATE->SYSTEM_MODULE.version = strdup("Unknown");
    }
    
    bool use_custom = nvs_config_get_bool(NVS_CONFIG_USE_CUSTOM_WWW) && GLOBAL_STATE->filesystem_is_available;
    char version[64] = "Unified";

    if (use_custom) {
        // Read AxeOS version from SPIFFS
        FILE *f = fopen("/version.txt", "r");
        if (f != NULL) {
            if (fgets(version, sizeof(version), f) != NULL) {
                // Remove trailing newline if present
                size_t len = strlen(version);
                if (len > 0 && version[len - 1] == '\n') {
                    version[len - 1] = '\0';
                }
            }
            fclose(f);
        } else {
            strlcpy(version, "Unknown", sizeof(version));
            ESP_LOGW(TAG, "Failed to open /version.txt from SPIFFS");
        }
    }

    GLOBAL_STATE->SYSTEM_MODULE.axeOSVersion = strdup(version);
    if (GLOBAL_STATE->SYSTEM_MODULE.axeOSVersion == NULL) {
        GLOBAL_STATE->SYSTEM_MODULE.axeOSVersion = strdup("Unknown");
    }
    
    ESP_LOGI(TAG, "Firmware Version: %s", GLOBAL_STATE->SYSTEM_MODULE.version);
    ESP_LOGI(TAG, "AxeOS Version: %s", GLOBAL_STATE->SYSTEM_MODULE.axeOSVersion);
}

esp_err_t SYSTEM_init_peripherals(GlobalState * GLOBAL_STATE) {
    esp_err_t ret = gpio_install_isr_service(0);
    if (ret != ESP_OK) {
        self_test_show_message(GLOBAL_STATE, "ISR:FAIL");
        ESP_LOGE(TAG, "Error installing ISR service");
        return ret;
    }

    ret = display_init(GLOBAL_STATE);
    if (ret != ESP_OK) {
        self_test_show_message(GLOBAL_STATE, "DISPLAY:FAIL");
        ESP_LOGE(TAG, "Display init failed");
        return ret;
    }

    if (!GLOBAL_STATE->SELF_TEST_MODULE.is_active) {
        ret = input_init(screen_button_press, toggle_wifi_softap);
    } else {
        ret = input_init(NULL, self_test_reset);
    }
    if (ret != ESP_OK) {
        self_test_show_message(GLOBAL_STATE, "INPUT:FAIL");
        ESP_LOGE(TAG, "Input init failed");
        return ret;
    }

    ret = screen_start(GLOBAL_STATE);
    if (ret != ESP_OK) {
        self_test_show_message(GLOBAL_STATE, "SCREEN:FAIL");
        ESP_LOGE(TAG, "Screen start failed");
        return ret;
    }

    ret = ensure_overheat_mode_config();
    if (ret != ESP_OK) {
        self_test_show_message(GLOBAL_STATE, "CONFIG:FAIL");
        ESP_LOGE(TAG, "Failed to ensure overheat_mode config");
        return ret;
    }

    if (nvs_config_get_bool(NVS_CONFIG_USE_CUSTOM_WWW)) {
        ret = filesystem_init(GLOBAL_STATE);
        if (ret != ESP_OK) {
            self_test_show_message(GLOBAL_STATE, "FILESYS:FAIL");
            ESP_LOGE(TAG, "Filesystem init failed");
            if (GLOBAL_STATE->SELF_TEST_MODULE.is_active) {
                return ret;
            }
        }
    } else {
        GLOBAL_STATE->filesystem_is_available = false;
        ESP_LOGI(TAG, "Custom WWW disabled; skipping SPIFFS filesystem initialization");
    }

    // Initialize the core voltage regulator
    ret = VCORE_init(GLOBAL_STATE);
    if (ret != ESP_OK) {
        self_test_show_message(GLOBAL_STATE, "VCORE:FAIL");
        ESP_LOGE(TAG, "VCORE init failed");
        return ret;
    }

    // For self-test, we set a stable known voltage before ASIC initialization
    if (GLOBAL_STATE->SELF_TEST_MODULE.is_active) {
        vTaskDelay(500 / portTICK_PERIOD_MS);

        ret = VCORE_set_voltage(GLOBAL_STATE, (float)GLOBAL_STATE->DEVICE_CONFIG.family.asic.default_voltage_mv / 1000.0f);
        if (ret != ESP_OK) {
            self_test_show_message(GLOBAL_STATE, "VCORE:FAIL");
            ESP_LOGE(TAG, "VCORE set failed");
            return ret;
        }
    }

    ret = Thermal_init(&GLOBAL_STATE->DEVICE_CONFIG);
    if (ret != ESP_OK) {
        self_test_show_message(GLOBAL_STATE, "THERMAL:FAIL");
        ESP_LOGE(TAG, "Thermal init failed");
        return ret;
    }

    return ESP_OK;
}

void SYSTEM_clean_jobs_queue(GlobalState * GLOBAL_STATE)
{
    ESP_LOGI(TAG, "Clean Jobs: clearing queue");
    queue_clear(&GLOBAL_STATE->stratum_queue);

    pthread_mutex_lock(&GLOBAL_STATE->valid_jobs_lock);
    for (int i = 0; i < MAX_ASIC_JOBS; i = i + 4) {
        GLOBAL_STATE->valid_jobs[i] = 0;
    }
    pthread_mutex_unlock(&GLOBAL_STATE->valid_jobs_lock);

    // Pool epochs invalidate jobs, not free-running ASIC hardware counters.
    // The monitor clears its baselines when the chip actually stops.
}

void SYSTEM_notify_accepted_share(GlobalState * GLOBAL_STATE)
{
    SystemModule * module = &GLOBAL_STATE->SYSTEM_MODULE;

    module->shares_accepted++;
}

static int compare_rejected_reason_stats(const void *a, const void *b) {
    const RejectedReasonStat *ea = a;
    const RejectedReasonStat *eb = b;
    return (eb->count > ea->count) - (ea->count > eb->count);
}

void SYSTEM_notify_rejected_share(GlobalState * GLOBAL_STATE, char * error_msg)
{
    SystemModule * module = &GLOBAL_STATE->SYSTEM_MODULE;

    module->shares_rejected++;

    for (int i = 0; i < module->rejected_reason_stats_count; i++) {
        if (strncmp(module->rejected_reason_stats[i].message, error_msg, sizeof(module->rejected_reason_stats[i].message) - 1) == 0) {
            module->rejected_reason_stats[i].count++;
            return;
        }
    }

    if (module->rejected_reason_stats_count < (int)(sizeof(module->rejected_reason_stats) / sizeof(module->rejected_reason_stats[0]))) {
        strncpy(module->rejected_reason_stats[module->rejected_reason_stats_count].message, 
                error_msg, 
                sizeof(module->rejected_reason_stats[module->rejected_reason_stats_count].message) - 1);
        module->rejected_reason_stats[module->rejected_reason_stats_count].message[sizeof(module->rejected_reason_stats[module->rejected_reason_stats_count].message) - 1] = '\0'; // Ensure null termination
        module->rejected_reason_stats[module->rejected_reason_stats_count].count = 1;
        module->rejected_reason_stats_count++;
    }

    if (module->rejected_reason_stats_count > 1) {
        qsort(module->rejected_reason_stats, module->rejected_reason_stats_count, 
            sizeof(module->rejected_reason_stats[0]), compare_rejected_reason_stats);
    }    
}

void SYSTEM_notify_new_ntime(GlobalState * GLOBAL_STATE, uint32_t ntime)
{
    SystemModule * module = &GLOBAL_STATE->SYSTEM_MODULE;

    // Hourly clock sync
    if (module->lastClockSync + (60 * 60) > ntime) {
        return;
    }
    ESP_LOGI(TAG, "Syncing clock");
    module->lastClockSync = ntime;
    struct timeval tv;
    tv.tv_sec = ntime;
    tv.tv_usec = 0;
    settimeofday(&tv, NULL);
}

void SYSTEM_notify_found_nonce(GlobalState * GLOBAL_STATE, double diff, bool block_candidate)
{
    SystemModule * module = &GLOBAL_STATE->SYSTEM_MODULE;

    uint64_t display_diff = !(diff > 0.0) ? 0 : diff >= (double)UINT64_MAX ? UINT64_MAX : (uint64_t)diff;
    if (display_diff > module->best_session_nonce_diff) {
        module->best_session_nonce_diff = display_diff;
        suffixString(display_diff, module->best_session_diff_string, DIFF_STRING_SIZE, 0);
    }

    if (block_candidate) {
        module->block_found++;
        module->show_new_block = true;
        ESP_LOGI(TAG, "Network-target candidate found: diff %f (count: %d)", diff, module->block_found);
    }

    if (display_diff <= module->best_nonce_diff) {
        return;
    }
    module->best_nonce_diff = display_diff;

    taskENTER_CRITICAL(&mining_checkpoint_mux);
    mining_best_note(retained_best, display_diff);
    taskEXIT_CRITICAL(&mining_checkpoint_mux);

    // make the best_nonce_diff into a string
    suffixString(display_diff, module->best_diff_string, DIFF_STRING_SIZE, 0);

    ESP_LOGI(TAG, "New best difficulty: %s", module->best_diff_string);
}

static esp_err_t ensure_overheat_mode_config() {
    bool overheat_mode = nvs_config_get_bool(NVS_CONFIG_OVERHEAT_MODE);

    ESP_LOGI(TAG, "Existing overheat_mode value: %d", overheat_mode);

    return ESP_OK;
}

static mining_checkpoint_t mining_stats_snapshot(void)
{
    taskENTER_CRITICAL(&mining_checkpoint_mux);
    const mining_checkpoint_t stats = {
        .uptime = noinit_state.total_uptime,
        .hashes_hi = noinit_state.cumulative_hashes_high,
        .hashes_lo = noinit_state.cumulative_hashes_low,
        .best = mining_best_read(retained_best),
    };
    taskEXIT_CRITICAL(&mining_checkpoint_mux);
    return stats;
}

void SYSTEM_checkpoint_mining_stats(GlobalState *state)
{
    // Only app startup and the ASIC power owner call this. The latter waits
    // here with the chip off before it can start hashing again.
    if (state->ASIC_initalized || share_sender_candidate_busy()) return;
    const mining_checkpoint_t stats = mining_stats_snapshot();
    if (memcmp(&stats, &last_checkpoint, sizeof(stats)) != 0 &&
        nvs_config_write_idle_blob(MINING_CHECKPOINT_KEY, &stats, sizeof(stats)))
        last_checkpoint = stats;
    scoreboard_checkpoint(&state->SYSTEM_MODULE.scoreboard);
}

void SYSTEM_noinit_update(SystemModule *module)
{
    uint64_t ms = esp_timer_get_time() / 1000;
    if (!last_update_time_ms) {
        last_update_time_ms = ms;
        return;
    }
    const uint64_t elapsed_ms = ms - last_update_time_ms;
    if (elapsed_ms < 1000) return;
    last_update_time_ms = ms;

    module->uptime_seconds = (esp_timer_get_time() - module->start_time_us) / 1000000;
    // GH/s times milliseconds times 1e6 gives hashes. Protect the 128-bit
    // carry and the idle snapshot with a short RAM-only critical section.
    double count = elapsed_ms * 1e6 * module->current_hashrate;
    uint64_t hashes_done = !(count > 0.0) ? 0 : count >= 0x1p64 ? UINT64_MAX : (uint64_t)count;
    taskENTER_CRITICAL(&mining_checkpoint_mux);
    noinit_state.total_uptime = total_uptime_at_system_start + module->uptime_seconds;
    uint64_t next = noinit_state.cumulative_hashes_low + hashes_done;
    if (next < noinit_state.cumulative_hashes_low) noinit_state.cumulative_hashes_high++;
    noinit_state.cumulative_hashes_low = next;
    taskEXIT_CRITICAL(&mining_checkpoint_mux);
}

uint64_t SYSTEM_noinit_get_total_uptime_seconds(void)
{
    return mining_stats_snapshot().uptime;
}

double SYSTEM_noinit_get_total_hashes(void)
{
    const mining_checkpoint_t stats = mining_stats_snapshot();
    return (double)stats.hashes_hi * 0x1p64 + (double)stats.hashes_lo;
}

double SYSTEM_noinit_get_total_log2_work(void)
{
    const mining_checkpoint_t stats = mining_stats_snapshot();
    return stats.hashes_hi ? 64.0 + log2((double)stats.hashes_hi + (double)stats.hashes_lo * 0x1p-64)
                           : stats.hashes_lo ? log2((double)stats.hashes_lo) : 0.0;
}

stratum_protocol_t stratum_protocol_from_string(const char *s)
{
    if (!s) return STRATUM_PROTOCOL_UNKNOWN;
    if (strcmp(s, STRATUM_V1) == 0) return STRATUM_PROTOCOL_V1;
    if (strcmp(s, STRATUM_V2) == 0) return STRATUM_PROTOCOL_V2;
    return STRATUM_PROTOCOL_UNKNOWN;
}

sv2_channel_type_t sv2_channel_type_from_string(const char *s)
{
    if (!s) return SV2_CHANNEL_UNKNOWN;
    if (strcmp(s, SV2_CHANNEL_TYPE_EXTENDED) == 0) return SV2_CHANNEL_EXTENDED;
    if (strcmp(s, SV2_CHANNEL_TYPE_STANDARD) == 0) return SV2_CHANNEL_STANDARD;
    return SV2_CHANNEL_UNKNOWN;
}

void SYSTEM_init_partitions(GlobalState * GLOBAL_STATE) {
    if (!GLOBAL_STATE) return;
    SystemModule *module = &GLOBAL_STATE->SYSTEM_MODULE;
    module->cached_partitions_count = 0;
    const esp_partition_t *running = esp_ota_get_running_partition();
    esp_partition_iterator_t it = esp_partition_find(ESP_PARTITION_TYPE_APP, ESP_PARTITION_SUBTYPE_ANY, NULL);
    while (it != NULL && module->cached_partitions_count < 3) {
        const esp_partition_t *p = esp_partition_get(it);

        // We only care about factory, ota_0, ota_1
        if (strcmp(p->label, "factory") == 0 || strcmp(p->label, "ota_0") == 0 || strcmp(p->label, "ota_1") == 0) {
            cached_partition_t *cp = &module->cached_partitions[module->cached_partitions_count];
            cp->part = p;
            cp->isCurrent = (p == running);
            cp->version[0] = '\0';
            cp->compileDate[0] = '\0';
            cp->compileTime[0] = '\0';
            cp->usagePercent = -1;

            esp_app_desc_t app_desc;
            if (esp_ota_get_partition_description(p, &app_desc) == ESP_OK) {
                snprintf(cp->version, sizeof(cp->version), "%s", app_desc.version);
                snprintf(cp->compileDate, sizeof(cp->compileDate), "%s", app_desc.date);
                snprintf(cp->compileTime, sizeof(cp->compileTime), "%s", app_desc.time);
                
                esp_partition_pos_t part_pos = {
                    .offset = p->address,
                    .size = p->size,
                };
                esp_image_metadata_t metadata;
                if (esp_image_get_metadata(&part_pos, &metadata) == ESP_OK) {
                    cp->usagePercent = (metadata.image_len * 100) / p->size;
                }
            }
            module->cached_partitions_count++;
        }
        it = esp_partition_next(it);
    }
    if (it != NULL) {
        esp_partition_iterator_release(it);
    }
}

static void free_staged_pool(PoolConfig *cfg)
{
    if (!cfg) return;
    free(cfg->url);
    free(cfg->user);
    free(cfg->pass);
    free(cfg->cert);
    free(cfg->sv2_authority_pubkey);
    free(cfg);
}

bool SYSTEM_save_pool_settings(GlobalState *state, int slot, const char *json)
{
    if (slot < 0 || slot >= MAX_POOLS || !json) return false;
    PoolConfig *cfg = calloc(1, sizeof(*cfg));
    if (!cfg) return false;
    if (!parse_pool_config_json(json, cfg, slot) || !cfg->url || !cfg->user || !cfg->pass ||
        !cfg->cert || !cfg->sv2_authority_pubkey ||
        !nvs_config_set_string_indexed(NVS_CONFIG_POOL, slot, json)) {
        free_staged_pool(cfg);
        return false;
    }
    SystemModule *module = &state->SYSTEM_MODULE;
    // Existing pool editing requires a reboot. Publish the pending values for
    // the settings UI without replacing strings borrowed by live sessions.
    pthread_mutex_lock(&module->pool_settings_lock);
    PoolConfig *old = module->staged_pools[slot];
    module->staged_pools[slot] = cfg;
    pthread_mutex_unlock(&module->pool_settings_lock);
    free_staged_pool(old);
    return true;
}

const PoolConfig *SYSTEM_saved_pool_locked(const SystemModule *module, int slot)
{
    return module->staged_pools[slot] ? module->staged_pools[slot] : &module->pools[slot];
}
