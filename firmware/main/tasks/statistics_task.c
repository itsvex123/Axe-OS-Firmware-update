#include <stdint.h>
#include <pthread.h>
#include <math.h>
#include <string.h>
#include "esp_log.h"
#include "esp_timer.h"
#include <esp_heap_caps.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "statistics_task.h"
#include "global_state.h"
#include "nvs_config.h"
#include "connect.h"
#include "efficiency_window.h"
#include "power.h"

#define DEFAULT_POLL_RATE 1000

static const char * TAG = "statistics_task";

static StatisticsDataPtr statisticsBuffer;
static uint16_t statisticsDataSize;
static pthread_mutex_t statisticsDataLock = PTHREAD_MUTEX_INITIALIZER;

static const uint16_t maxDataCount = MAX_STATISTICS_COUNT;

void createStatisticsBuffer()
{
    pthread_mutex_lock(&statisticsDataLock);
    if (NULL == statisticsBuffer) {
        statisticsBuffer = (StatisticsDataPtr)heap_caps_malloc(sizeof(struct StatisticsData) * maxDataCount, MALLOC_CAP_SPIRAM);
        if (NULL == statisticsBuffer) {
            ESP_LOGW(TAG, "Not enough memory for the statistics data buffer!");
        }
    }
    pthread_mutex_unlock(&statisticsDataLock);
}

void removeStatisticsBuffer()
{
    pthread_mutex_lock(&statisticsDataLock);
    if (NULL != statisticsBuffer) {
        heap_caps_free(statisticsBuffer);
        statisticsBuffer = NULL;
        statisticsDataSize = 0;
    }
    pthread_mutex_unlock(&statisticsDataLock);
}

bool addStatisticData(StatisticsDataPtr data, uint16_t statsFrequency)
{
    bool result = false;

    if (NULL == data) {
        return result;
    }

    createStatisticsBuffer();

    pthread_mutex_lock(&statisticsDataLock);

    if (NULL != statisticsBuffer) {
        if (statisticsDataSize < maxDataCount) {
            statisticsBuffer[statisticsDataSize] = *data;
            statisticsDataSize++;
            result = true;
        } else {
            // Buffer is full. Determine indexToRemove using Triangle Area thinning logic.
            uint16_t indexToRemove = 0;
            const uint64_t currentSpan = data->timestamp - statisticsBuffer[0].timestamp;
            const uint64_t targetDuration = (uint64_t)maxDataCount * (uint64_t)statsFrequency * 1000;

            if (currentSpan >= targetDuration) {
                indexToRemove = 0;
            } else {
                uint16_t low = 1;
                uint16_t high = maxDataCount - 1;

                while (high - low > 1) {
                    uint64_t lowTime = statisticsBuffer[low].timestamp;
                    uint64_t highTime = statisticsBuffer[high].timestamp;
                    uint64_t midTime = (lowTime + highTime) / 2;

                    uint16_t split = low;
                    for (uint16_t i = low; i <= high; i++) {
                        uint64_t t = statisticsBuffer[i].timestamp;
                        if (t >= midTime) {
                            split = i;
                            break;
                        }
                    }

                    // Ensure progress
                    if (split == low) split++;
                    if (split > high) split = high;

                    uint16_t leftCount = split - low;
                    uint16_t rightCount = high - split + 1;

                    if (leftCount > rightCount) {
                        high = split - 1;
                    } else {
                        low = split;
                    }
                }
                indexToRemove = low;
            }

            // Shift and append (Standard linear array shift)
            if (indexToRemove < maxDataCount - 1) {
                memmove(&statisticsBuffer[indexToRemove], &statisticsBuffer[indexToRemove + 1], (maxDataCount - indexToRemove - 1) * sizeof(struct StatisticsData));
            }
            statisticsBuffer[maxDataCount - 1] = *data;
            result = true;
        }
    }

    pthread_mutex_unlock(&statisticsDataLock);

    return result;
}

bool getStatisticData(uint16_t index, StatisticsDataPtr dataOut)
{
    bool result = false;

    if ((NULL == dataOut) || (maxDataCount <= index)) {
        return result;
    }

    pthread_mutex_lock(&statisticsDataLock);

    if ((NULL != statisticsBuffer) && (index < statisticsDataSize)) {
        *dataOut = statisticsBuffer[index];
        result = true;
    }

    pthread_mutex_unlock(&statisticsDataLock);

    return result;
}

void statistics_task(void * pvParameters)
{
    ESP_LOGI(TAG, "Starting");

    GlobalState * GLOBAL_STATE = (GlobalState *) pvParameters;
    SystemModule * sys_module = &GLOBAL_STATE->SYSTEM_MODULE;
    PowerManagementModule * power_management = &GLOBAL_STATE->POWER_MANAGEMENT_MODULE;
    struct StatisticsData statsData = {};
    uint64_t last_health_ms = 0;
    efficiency_window efficiency = {0};

    TickType_t taskWakeTime = xTaskGetTickCount();

    while (1) {
        const uint64_t currentTime = esp_timer_get_time() / 1000;
        const uint16_t configStatsFrequency = nvs_config_get_u16(NVS_CONFIG_STATISTICS_FREQUENCY);

        if (0 != configStatsFrequency) {
            // Record every second (DEFAULT_POLL_RATE is 1000ms)
            if (currentTime >= statsData.timestamp + 1000) {
                int8_t wifiRSSI = -90;
                get_wifi_current_rssi(&wifiRSSI);

                statsData.timestamp = currentTime;
                statsData.hashrate = sys_module->current_hashrate;
                statsData.hashrate_1m = sys_module->hashrate_1m;
                statsData.hashrate_10m = sys_module->hashrate_10m;
                statsData.hashrate_1h = sys_module->hashrate_1h;
                statsData.errorPercentage = sys_module->error_percentage;
                statsData.chipTemperature = power_management->chip_temp_avg;
                statsData.chipTemperature2 = power_management->chip_temp2_avg;
                statsData.vrTemperature = power_management->vr_temp;
                statsData.power = power_management->power;
                statsData.voltage = power_management->voltage;
                statsData.current = power_management->current;
                statsData.coreVoltageActual = power_management->core_voltage;
                statsData.fanSpeed = power_management->fan_perc;
                statsData.fanRPM = power_management->fan_rpm;
                statsData.fan2RPM = power_management->fan2_rpm;
                statsData.wifiRSSI = wifiRSSI;
                statsData.freeHeap = esp_get_free_heap_size();
                statsData.responseTime = sys_module->response_time;

                addStatisticData(&statsData, configStatsFrequency);

            }
        } else {
            removeStatisticsBuffer();
        }

        // Aggregate existing live measurements without requiring chart history,
        // a host tool, heap allocation or any changes to tuning.
        if (GLOBAL_STATE->DEVICE_CONFIG.family.asic_count == 1 &&
            GLOBAL_STATE->DEVICE_CONFIG.family.asic.id == BM1370) {
            const bool active = GLOBAL_STATE->ASIC_initalized &&
                !GLOBAL_STATE->SELF_TEST_MODULE.is_active && !sys_module->mining_paused &&
                !sys_module->hardware_fault && !sys_module->overheat_mode &&
                !sys_module->pools_unavailable;
            float measured_board_watts = 0;
            const bool fresh_board_watts = Power_get_board_energy_sample(&measured_board_watts);
            const bool usable = active && fresh_board_watts && isfinite(sys_module->current_hashrate) && sys_module->current_hashrate > 0 &&
                isfinite(sys_module->error_percentage) && sys_module->error_percentage >= 0 &&
                sys_module->error_percentage < 100;
            efficiency_sample(&efficiency, currentTime, usable,
                sys_module->current_hashrate, sys_module->error_percentage,
                measured_board_watts, power_management->actual_frequency,
                nvs_config_get_u16(NVS_CONFIG_ASIC_VOLTAGE));
            if (currentTime - last_health_ms >= 120000) {
                double valid_ghs, board_j_per_th;
                const uint64_t elapsed = currentTime - last_health_ms;
                last_health_ms = currentTime;
                ESP_LOGI(TAG, "BM1370 sample active=%d usable=%d GH/s=%.2f HW_pct=%.3f "
                         "board_W=%.2f board_sample_fresh=%d ASIC_C=%.1f VR_C=%.1f PLL_MHz=%.2f mV=%d fan_rpm=%u",
                         active, usable, sys_module->current_hashrate, sys_module->error_percentage,
                         power_management->power, fresh_board_watts, power_management->chip_temp_avg, power_management->vr_temp,
                         power_management->actual_frequency, (int)power_management->core_voltage,
                         (unsigned)power_management->fan_rpm);
                if (efficiency_result(&efficiency, elapsed, &valid_ghs, &board_j_per_th)) {
                    ESP_LOGI(TAG, "BM1370 efficiency estimate valid_GH/s=%.2f board_J/TH=%.2f coverage_ms=%llu/%llu",
                        valid_ghs, board_j_per_th, (unsigned long long)efficiency.covered_ms,
                        (unsigned long long)elapsed);
                } else {
                    ESP_LOGI(TAG, "BM1370 efficiency estimate unavailable (insufficient matched samples)");
                }
                efficiency = (efficiency_window){0};
            }
        }

        vTaskDelayUntil(&taskWakeTime, DEFAULT_POLL_RATE / portTICK_PERIOD_MS); // taskWakeTime is automatically updated
    }
}
