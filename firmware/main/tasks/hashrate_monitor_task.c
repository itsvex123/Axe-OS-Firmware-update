#include <string.h>
#include <inttypes.h>
#include <esp_heap_caps.h>
#include <math.h>
#include "esp_log.h"
#include "global_state.h"
#include "system.h"
#include "asic_common.h"
#include "asic.h"
#include "utils.h"
#include "esp_timer.h"
#include "esp_psram.h"
#include "mining_health.h"

#define EPSILON 0.0001f

#define HASHRATE_UNIT 0x100000uLL // Hashrate register unit (2^20 hashes)

#define POLL_RATE 1000
#define HASHRATE_1M_SIZE (60000 / POLL_RATE)  // 12
#define HASHRATE_10M_SIZE 10
#define HASHRATE_1H_SIZE 6
#define DIV_10M (HASHRATE_1M_SIZE)
#define DIV_1H (HASHRATE_10M_SIZE * DIV_10M)

static unsigned long poll_count = 0;
static float hashrate_1m[HASHRATE_1M_SIZE];
static float hashrate_10m_prev;
static float hashrate_10m[HASHRATE_10M_SIZE];
static float hashrate_1h_prev;
static float hashrate_1h[HASHRATE_1H_SIZE];

static const char *TAG = "hashrate_monitor";

static float sum_hashrates(measurement_t * measurement, int asic_count)
{
    if (asic_count == 1) return measurement[0].hashrate;

    float total = 0;
    for (int asic_nr = 0; asic_nr < asic_count; asic_nr++) {
        total += measurement[asic_nr].hashrate;
    }
    return total;
}

void hashrate_monitor_reset_measurements(void *pvParameters)
{
    GlobalState * GLOBAL_STATE = (GlobalState *)pvParameters;    
    HashrateMonitorModule * HASHRATE_MONITOR_MODULE = &GLOBAL_STATE->HASHRATE_MONITOR_MODULE;

    if (!HASHRATE_MONITOR_MODULE->is_initialized) {
        return;
    }

    int asic_count = GLOBAL_STATE->DEVICE_CONFIG.family.asic_count;
    int hash_domains = GLOBAL_STATE->DEVICE_CONFIG.family.asic.hash_domains;

    pthread_mutex_lock(&HASHRATE_MONITOR_MODULE->lock);
    memset(HASHRATE_MONITOR_MODULE->total_measurement, 0, asic_count * sizeof(measurement_t));
    memset(HASHRATE_MONITOR_MODULE->domain_measurements[0], 0, asic_count * hash_domains * sizeof(measurement_t));
    memset(HASHRATE_MONITOR_MODULE->error_measurement, 0, asic_count * sizeof(measurement_t));
    pthread_mutex_unlock(&HASHRATE_MONITOR_MODULE->lock);
}

void update_hashrate(measurement_t * measurement, uint32_t value)
{
    uint8_t flag_long = (value & 0x80000000) >> 31;
    uint32_t hashrate_value = value & 0x7FFFFFFF;    

    if (hashrate_value != 0x007FFFFF && !flag_long) {
        float hashrate = hashrate_value * (float)HASHRATE_UNIT; // Make sure it stays in float
        measurement->hashrate =  hashrate / 1e9f; // Convert to Gh/s
    }
}

void update_hash_counter(measurement_t * measurement, uint32_t value, uint64_t time_us)
{
    uint64_t previous_time_us = measurement->time_us;
    if (previous_time_us != 0) {
        if (time_us <= previous_time_us) return;
        uint64_t duration_us = time_us - previous_time_us;
        if (duration_us < 500000) {
            // Ignore updates that are too close (e.g. rapid bursts) to avoid huge hashrate spikes
            return;
        }
        measurement->interval_us = duration_us > UINT32_MAX ? 0 : (uint32_t)duration_us;
        uint32_t counter = value - measurement->value; // Compute counter difference, handling uint32_t wraparound
        measurement->hashrate = hashCounterToGhs(duration_us, counter);
    }

    measurement->value = value;
    measurement->time_us = time_us;
}

static uint64_t apart(uint64_t a, uint64_t b) { return a > b ? a - b : b - a; }

bool hashrate_counters_paired(const measurement_t *total, const measurement_t *error, uint64_t now_us)
{
    // Same sampling window at both ends. A missed reply must not combine a
    // two-second error delta with a one-second total. Timestamps are monotonic.
    if (!total->interval_us || !error->interval_us || total->interval_us > total->time_us ||
        error->interval_us > error->time_us || total->time_us > now_us || error->time_us > now_us ||
        now_us - total->time_us > 2500000 || now_us - error->time_us > 2500000) return false;
    return apart(total->time_us, error->time_us) <= 250000 &&
           apart(total->time_us - total->interval_us, error->time_us - error->interval_us) <= 250000;
}

static void init_averages()
{
    poll_count = 0;
    float nan_val = nanf("");
    for (int i = 0; i < HASHRATE_1M_SIZE; i++) hashrate_1m[i] = nan_val;
    for (int i = 0; i < HASHRATE_10M_SIZE; i++) hashrate_10m[i] = nan_val;
    for (int i = 0; i < HASHRATE_1H_SIZE; i++) hashrate_1h[i] = nan_val;
}

static float calculate_avg_nan_safe(const float arr[], int size) {
    float sum = 0.0f;
    int count = 0;
    for (int i = 0; i < size; i++) {
        if (!isnanf(arr[i])) {
            sum += arr[i];
            count++;
        }
    }
    return (count > 0) ? (sum / count) : 0.0f;
}

static void update_hashrate_averages(SystemModule * SYSTEM_MODULE)
{
    hashrate_1m[poll_count % HASHRATE_1M_SIZE] = SYSTEM_MODULE->current_hashrate;
    SYSTEM_MODULE->hashrate_1m = calculate_avg_nan_safe(hashrate_1m, HASHRATE_1M_SIZE);

    int hashrate_10m_blend = poll_count % HASHRATE_1M_SIZE;
    if (hashrate_10m_blend == 0) {
        hashrate_10m_prev = hashrate_10m[(poll_count / DIV_10M) % HASHRATE_10M_SIZE];
    }
    float hashrate_1m_value = SYSTEM_MODULE->hashrate_1m;
    if (!isnanf(hashrate_10m_prev)) {
        float f = (hashrate_10m_blend + 1.0f) / (float)HASHRATE_1M_SIZE;
        hashrate_1m_value = f * hashrate_1m_value + (1.0f - f) * hashrate_10m_prev;
    }

    hashrate_10m[(poll_count / DIV_10M) % HASHRATE_10M_SIZE] = hashrate_1m_value;
    SYSTEM_MODULE->hashrate_10m = calculate_avg_nan_safe(hashrate_10m, HASHRATE_10M_SIZE);

    int hashrate_1h_blend = poll_count % DIV_1H;
    if (hashrate_1h_blend == 0) {
        hashrate_1h_prev = hashrate_1h[(poll_count / DIV_1H) % HASHRATE_1H_SIZE];
    }
    float hashrate_10m_value = SYSTEM_MODULE->hashrate_10m;
    if (!isnanf(hashrate_1h_prev)) {
        float f = (hashrate_1h_blend + 1.0f) / (float)DIV_1H;
        hashrate_10m_value = f * hashrate_10m_value + (1.0f - f) * hashrate_1h_prev;
    }

    hashrate_1h[(poll_count / DIV_1H) % HASHRATE_1H_SIZE] = hashrate_10m_value;
    SYSTEM_MODULE->hashrate_1h = calculate_avg_nan_safe(hashrate_1h, HASHRATE_1H_SIZE);

    poll_count++;
}

void hashrate_monitor_task(void *pvParameters)
{
    GlobalState * GLOBAL_STATE = (GlobalState *)pvParameters;
    HashrateMonitorModule * HASHRATE_MONITOR_MODULE = &GLOBAL_STATE->HASHRATE_MONITOR_MODULE;
    SystemModule * SYSTEM_MODULE = &GLOBAL_STATE->SYSTEM_MODULE;

    int asic_count = GLOBAL_STATE->DEVICE_CONFIG.family.asic_count;
    int hash_domains = GLOBAL_STATE->DEVICE_CONFIG.family.asic.hash_domains;

    uint32_t caps = esp_psram_is_initialized() ? MALLOC_CAP_SPIRAM : MALLOC_CAP_8BIT;
    HASHRATE_MONITOR_MODULE->total_measurement = heap_caps_malloc(asic_count * sizeof(measurement_t), caps);
    measurement_t* data = heap_caps_malloc(asic_count * hash_domains * sizeof(measurement_t), caps);
    HASHRATE_MONITOR_MODULE->domain_measurements = heap_caps_malloc(asic_count * sizeof(measurement_t*), caps);
    HASHRATE_MONITOR_MODULE->error_measurement = heap_caps_malloc(asic_count * sizeof(measurement_t), caps);
    if (!HASHRATE_MONITOR_MODULE->total_measurement || !data ||
        !HASHRATE_MONITOR_MODULE->domain_measurements || !HASHRATE_MONITOR_MODULE->error_measurement) {
        free(HASHRATE_MONITOR_MODULE->total_measurement);
        free(data);
        free(HASHRATE_MONITOR_MODULE->domain_measurements);
        free(HASHRATE_MONITOR_MODULE->error_measurement);
        HASHRATE_MONITOR_MODULE->total_measurement = NULL;
        HASHRATE_MONITOR_MODULE->domain_measurements = NULL;
        HASHRATE_MONITOR_MODULE->error_measurement = NULL;
        ESP_LOGE(TAG, "Hashrate telemetry unavailable: allocation failed");
        vTaskDelete(NULL);
        return;
    }
    for (int asic_nr = 0; asic_nr < asic_count; asic_nr++) {
        HASHRATE_MONITOR_MODULE->domain_measurements[asic_nr] = data + (asic_nr * hash_domains);
    }

    pthread_mutex_init(&HASHRATE_MONITOR_MODULE->lock, NULL);
    HASHRATE_MONITOR_MODULE->is_initialized = true;

    hashrate_monitor_reset_measurements(GLOBAL_STATE);

    init_averages();

    mining_health_state health = {0};
    mining_health_status previous_health = HEALTH_WARMUP;
    bool was_asic_initialized = false;
    bool telemetry_stale = false;
    TickType_t taskWakeTime = xTaskGetTickCount();
    while (1) {
        bool is_asic_initialized = GLOBAL_STATE->ASIC_initalized;

        if (was_asic_initialized && !is_asic_initialized) {
            // ASIC just stopped (pause or overheat): clear measurements so that
            // time_us resets to 0. This prevents update_hash_counter from computing
            // a huge uint32_t wraparound diff (counter resets to 0 on ASIC reset)
            // which would cause a hashrate spike when resuming.
            hashrate_monitor_reset_measurements(GLOBAL_STATE);
        }
        was_asic_initialized = is_asic_initialized;

        mining_health_sample sample = {0};
        sample.eligible = asic_count == 1 && hash_domains == 4 &&
            GLOBAL_STATE->DEVICE_CONFIG.family.asic.id == BM1370 &&
            is_asic_initialized && !GLOBAL_STATE->SELF_TEST_MODULE.is_active &&
            !SYSTEM_MODULE->mining_paused && !SYSTEM_MODULE->hardware_fault &&
            !SYSTEM_MODULE->pools_unavailable && !SYSTEM_MODULE->overheat_mode &&
            fabsf(GLOBAL_STATE->POWER_MANAGEMENT_MODULE.actual_frequency -
                  GLOBAL_STATE->POWER_MANAGEMENT_MODULE.frequency_value) < 1.0f;
        sample.expected_ghs = GLOBAL_STATE->POWER_MANAGEMENT_MODULE.expected_hashrate;

        bool stale = false;
        if (is_asic_initialized) {
            ASIC_read_registers(GLOBAL_STATE);
            vTaskDelay(100 / portTICK_PERIOD_MS);

            pthread_mutex_lock(&HASHRATE_MONITOR_MODULE->lock);
            float current_hashrate = sum_hashrates(HASHRATE_MONITOR_MODULE->total_measurement, asic_count);
            float error_hashrate = sum_hashrates(HASHRATE_MONITOR_MODULE->error_measurement, asic_count);
            uint64_t now_us = esp_timer_get_time();
            bool gamma = asic_count == 1 && GLOBAL_STATE->DEVICE_CONFIG.family.asic.id == BM1370;
            const measurement_t *total = HASHRATE_MONITOR_MODULE->total_measurement;
            bool paired = !gamma || hashrate_counters_paired(total,
                                          HASHRATE_MONITOR_MODULE->error_measurement, now_us);
            // A cached Gamma counter is not sustained work. Require a fresh,
            // actually measured interval; zero is conservative when unavailable.
            stale = gamma && (!total->interval_us || !total->time_us ||
                         total->time_us > now_us || now_us - total->time_us > 2500000 ||
                         !isfinite(current_hashrate) || current_hashrate < 0);
            // Take total/domain data in the same lock acquisition so health
            // cannot compare measurements from different interrupt windows.
            if (sample.eligible) {
                sample.total_time_us = stale ? 0 : total->time_us;
                for (unsigned i = 0; i < 4; i++) {
                    sample.domain_ghs[i] = HASHRATE_MONITOR_MODULE->domain_measurements[0][i].hashrate;
                    sample.domain_time_us[i] = HASHRATE_MONITOR_MODULE->domain_measurements[0][i].time_us;
                }
            }
            pthread_mutex_unlock(&HASHRATE_MONITOR_MODULE->lock);

            SYSTEM_MODULE->current_hashrate = stale ? 0 : current_hashrate;
            SYSTEM_MODULE->error_percentage = !paired || stale ? NAN : (current_hashrate > 0 ? error_hashrate / current_hashrate * 100.f : 0);
        } else {
            SYSTEM_MODULE->current_hashrate = 0;
            SYSTEM_MODULE->error_percentage = 0;
        }
        if (stale != telemetry_stale) {
            if (stale) ESP_LOGW(TAG, "Gamma counter unavailable; sustained-rate estimate excludes stale work");
            else if (is_asic_initialized) ESP_LOGI(TAG, "Gamma counter telemetry recovered");
            telemetry_stale = stale;
        }

        // A stopped or unobserved second cannot count toward sustained rate.
        update_hashrate_averages(SYSTEM_MODULE);
        sample.total_ghs = SYSTEM_MODULE->current_hashrate;
        mining_health_status status = mining_health_update(&health, &sample, esp_timer_get_time());
        if (status != previous_health) {
            if (status == HEALTH_SILENT_DOMAIN || status == HEALTH_NO_HASHING || status == HEALTH_WEAK_DOMAIN) {
                ESP_LOGW(TAG, "HEALTH: persistent weak/inactive domain mask=0x%02x, %.1f/%.1f GH/s; inspect cooling/power. Diagnostic only, no automatic restart.",
                         health.suspect_mask, sample.total_ghs, sample.expected_ghs);
            } else if (status == HEALTH_STALE) {
                ESP_LOGW(TAG, "HEALTH: stale/invalid ASIC telemetry; cannot diagnose domain health");
            } else {
                ESP_LOGI(TAG, "HEALTH: %s", status == HEALTH_OK ? "observations normal" : "waiting for stable mining");
            }
            previous_health = status;
        }
        SYSTEM_noinit_update(SYSTEM_MODULE);

        vTaskDelayUntil(&taskWakeTime, POLL_RATE / portTICK_PERIOD_MS);
    }
}

void hashrate_monitor_register_read(void *pvParameters, register_type_t register_type, uint8_t asic_nr, uint32_t value, uint64_t timestamp_us)
{
    GlobalState * GLOBAL_STATE = (GlobalState *)pvParameters;
    HashrateMonitorModule * HASHRATE_MONITOR_MODULE = &GLOBAL_STATE->HASHRATE_MONITOR_MODULE;

    int asic_count = GLOBAL_STATE->DEVICE_CONFIG.family.asic_count;

    if (!HASHRATE_MONITOR_MODULE->is_initialized) return;

    if (asic_nr >= asic_count) {
        ESP_LOGE(TAG, "Asic nr out of bounds [%d]", asic_nr);
        return;
    }

    int domains = GLOBAL_STATE->DEVICE_CONFIG.family.asic.hash_domains;
    if (register_type >= REGISTER_DOMAIN_0_COUNT && register_type <= REGISTER_DOMAIN_3_COUNT &&
        (int)(register_type - REGISTER_DOMAIN_0_COUNT) >= domains) {
        ESP_LOGW(TAG, "Ignoring unexpected domain register");
        return;
    }
    if (register_type == REGISTER_HASHRATE && domains <= 0) return;

    // Diagnostic-only events must not acquire the measurement mutex.
    if (register_type == REGISTER_PLL_PARAM) {
        ESP_LOGD(TAG, "PLL param read asic %d: 0x%08" PRIX32, asic_nr, value);
        return;
    }
    pthread_mutex_lock(&HASHRATE_MONITOR_MODULE->lock);

    switch(register_type) {
        case REGISTER_HASHRATE:
            update_hashrate(&HASHRATE_MONITOR_MODULE->total_measurement[asic_nr], value);
            update_hashrate(&HASHRATE_MONITOR_MODULE->domain_measurements[asic_nr][0], value);
            break;
        case REGISTER_TOTAL_COUNT:
            update_hash_counter(&HASHRATE_MONITOR_MODULE->total_measurement[asic_nr], value, timestamp_us);
            break;
        case REGISTER_DOMAIN_0_COUNT:
            update_hash_counter(&HASHRATE_MONITOR_MODULE->domain_measurements[asic_nr][0], value, timestamp_us);
            break;
        case REGISTER_DOMAIN_1_COUNT:
            update_hash_counter(&HASHRATE_MONITOR_MODULE->domain_measurements[asic_nr][1], value, timestamp_us);
            break;
        case REGISTER_DOMAIN_2_COUNT:
            update_hash_counter(&HASHRATE_MONITOR_MODULE->domain_measurements[asic_nr][2], value, timestamp_us);
            break;
        case REGISTER_DOMAIN_3_COUNT:
            update_hash_counter(&HASHRATE_MONITOR_MODULE->domain_measurements[asic_nr][3], value, timestamp_us);
            break;
        case REGISTER_ERROR_COUNT:
            update_hash_counter(&HASHRATE_MONITOR_MODULE->error_measurement[asic_nr], value, timestamp_us);
            break;
        case REGISTER_PLL_PARAM:
            ESP_LOGD(TAG, "PLL param read asic %d: 0x%08" PRIX32, asic_nr, value);
            break;
        case REGISTER_INVALID:
            ESP_LOGE(TAG, "Invalid register type");
            break;
    }

    pthread_mutex_unlock(&HASHRATE_MONITOR_MODULE->lock);
}

/*
    // From NerdAxe codebase, temparature conversion?
    if (asic_result.data & 0x80000000) {
        float ftemp = (float) (asic_result.data & 0x0000ffff) * 0.171342f - 299.5144f;
        ESP_LOGI(TAG, "asic %d temp: %.3f", (int) asic_result.asic_nr, ftemp);
        board->setChipTemp(asic_result.asic_nr, ftemp);
    }
    break;
*/
