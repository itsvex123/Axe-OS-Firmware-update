#include "sensor_health.h"
#include "esp_timer.h"
#include <stdio.h>
#include "frequency_limits.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "global_state.h"
#include "nvs_config.h"
#include "vcore.h"
#include "thermal.h"
#include "power.h"
#include "asic.h"
#include "utils.h"
#include "asic_init.h"
#include "asic_reset.h"
#include "driver/uart.h"

#define POLL_RATE 100
#define MAX_TEMP 90.0
#define THROTTLE_TEMP 75.0
#define SAFE_TEMP 45.0

#define VOLTAGE_START_THROTTLE 4900
#define VOLTAGE_MIN_THROTTLE 3500
#define VOLTAGE_RANGE (VOLTAGE_START_THROTTLE - VOLTAGE_MIN_THROTTLE)

#define TPS546_THROTTLE_TEMP 105.0
#define TPS546_MAX_TEMP 145.0

#define ASIC_REDUCTION 100.0

static const char * TAG = "power_management";

static void power_latch_fault(GlobalState *state, const char *message)
{
    if (!state->SYSTEM_MODULE.hardware_fault) {
        snprintf(state->SYSTEM_MODULE.hardware_fault_msg, sizeof(state->SYSTEM_MODULE.hardware_fault_msg), "%s", message);
        ESP_LOGE(TAG, "%s", message);
    }
    state->SYSTEM_MODULE.hardware_fault = true;
}

static void mining_stop(GlobalState * GLOBAL_STATE)
{
    ESP_LOGI(TAG, "Stopping mining");

    // Stop job dispatch before touching the clock or cutting power.
    GLOBAL_STATE->ASIC_initalized = false;
    GLOBAL_STATE->POWER_MANAGEMENT_MODULE.frequency_value = 50;
    GLOBAL_STATE->POWER_MANAGEMENT_MODULE.expected_hashrate = 0;

    // A fault or overheat is an emergency: do not spend several seconds
    // ramping a potentially unsafe clock before disabling the ASIC.
    if (!GLOBAL_STATE->SYSTEM_MODULE.hardware_fault &&
        !GLOBAL_STATE->SYSTEM_MODULE.overheat_mode &&
        !ASIC_set_frequency(GLOBAL_STATE)) {
        power_latch_fault(GLOBAL_STATE, "ASIC shutdown frequency transition failed");
    }

    // Assert reset even if the regulator fails, and attempt power-off even
    // if asserting reset fails. Neither operation constitutes PLL readback.
    if (asic_hold_reset_low() != ESP_OK) {
        power_latch_fault(GLOBAL_STATE, "ASIC reset assertion failed");
    }
    if (VCORE_set_voltage(GLOBAL_STATE, 0.0f) != ESP_OK) {
        power_latch_fault(GLOBAL_STATE, "ASIC power-off command failed");
    }

    // Give tasks time to complete any in-progress UART operation
    vTaskDelay(500 / portTICK_PERIOD_MS);

    // Flush any stale data from the UART buffers
    uart_flush(UART_NUM_1);
    vTaskDelay(100 / portTICK_PERIOD_MS);

    SYSTEM_checkpoint_mining_stats(GLOBAL_STATE);
    ESP_LOGI(TAG, "Mining stopped");
}

static void initialize_frequency_at(GlobalState *state, float frequency);

static uint8_t mining_start_at(GlobalState * GLOBAL_STATE, uint16_t voltage, float frequency)
{
    ESP_LOGI(TAG, "Starting mining");

    // Use the exact validated recovery pair, not a later asynchronous cache read.
    if (!isfinite(frequency) || frequency < ASIC_MIN_FREQUENCY_MHZ || frequency > 800.0f || voltage < 700 || voltage > 1600) {
        power_latch_fault(GLOBAL_STATE, "Invalid saved ASIC settings");
        return 0;
    }
    if (VCORE_set_voltage(GLOBAL_STATE, (double) voltage / 1000.0) != ESP_OK) {
        power_latch_fault(GLOBAL_STATE, "ASIC voltage restore failed");
        mining_stop(GLOBAL_STATE); return 0;
    }

    // Wait for voltage to stabilize before touching the ASIC
    vTaskDelay(500 / portTICK_PERIOD_MS);

    // Clear any accumulated UART garbage before init
    uart_flush(UART_NUM_1);
    vTaskDelay(100 / portTICK_PERIOD_MS);

    initialize_frequency_at(GLOBAL_STATE, frequency);
    // Stabilization delay of 2000ms prevents race conditions where tasks are
    // just starting to use the ASIC while power management tries to change frequency
    uint8_t chip_count = asic_initialize(GLOBAL_STATE, ASIC_INIT_RECOVERY, 2000);

    if (chip_count > 0) {
        ESP_LOGI(TAG, "Mining started successfully (%d chip(s))", chip_count);
    } else {
        ESP_LOGE(TAG, "Mining start failed - ASIC not detected");
        power_latch_fault(GLOBAL_STATE, "ASIC restart failed");
        mining_stop(GLOBAL_STATE);
    }

    return chip_count;
}

static uint8_t mining_start(GlobalState *state)
{
    return mining_start_at(state, nvs_config_get_u16(NVS_CONFIG_ASIC_VOLTAGE),
                           nvs_config_get_float(NVS_CONFIG_ASIC_FREQUENCY));
}

static float expected_hashrate(GlobalState * GLOBAL_STATE)
{
    return GLOBAL_STATE->POWER_MANAGEMENT_MODULE.frequency_value * GLOBAL_STATE->DEVICE_CONFIG.family.asic.small_core_count * GLOBAL_STATE->DEVICE_CONFIG.family.asic_count / 1000.0;
}

static bool apply_requested_frequency(GlobalState *state, float frequency)
{
    ESP_LOGI(TAG, "New ASIC frequency requested: %g MHz", frequency);
    state->POWER_MANAGEMENT_MODULE.frequency_value = frequency;
    state->POWER_MANAGEMENT_MODULE.expected_hashrate = expected_hashrate(state);
    if (!ASIC_set_frequency(state)) {
        power_latch_fault(state, "ASIC frequency change failed");
        return false;
    }
    ASIC_set_nonce_space(state);
    return true;
}

static void initialize_frequency_at(GlobalState * GLOBAL_STATE, float frequency)
{

    GLOBAL_STATE->POWER_MANAGEMENT_MODULE.frequency_value = frequency;
    GLOBAL_STATE->POWER_MANAGEMENT_MODULE.actual_frequency = 50.0;
    GLOBAL_STATE->POWER_MANAGEMENT_MODULE.expected_hashrate = expected_hashrate(GLOBAL_STATE);
    
    char expected_hashrate_str[16] = {0};
    suffixString(GLOBAL_STATE->POWER_MANAGEMENT_MODULE.expected_hashrate * 1e9, expected_hashrate_str, sizeof(expected_hashrate_str), 0);
    ESP_LOGI(TAG, "ASIC Frequency: %g MHz, Expected hashrate: %sH/s", frequency, expected_hashrate_str);
}

void POWER_MANAGEMENT_init_frequency(GlobalState *state)
{
    initialize_frequency_at(state, nvs_config_get_float(NVS_CONFIG_ASIC_FREQUENCY));
}

void POWER_MANAGEMENT_task(void * pvParameters)
{
    ESP_LOGI(TAG, "Starting");

    GlobalState * GLOBAL_STATE = (GlobalState *) pvParameters;

    PowerManagementModule * power_management = &GLOBAL_STATE->POWER_MANAGEMENT_MODULE;
    SystemModule * sys_module = &GLOBAL_STATE->SYSTEM_MODULE;

    POWER_MANAGEMENT_init_frequency(GLOBAL_STATE);
    
    float last_asic_frequency = power_management->frequency_value;

    vTaskDelay(500 / portTICK_PERIOD_MS);
    uint16_t last_core_voltage = 0.0;

    uint16_t last_known_asic_voltage = 0;
    float last_known_asic_frequency = 0.0;
    bool is_paused = false;
    sensor_health sensors = {0}, status_reads = {0};

    while (1) {
        if (GLOBAL_STATE->SELF_TEST_MODULE.is_finished) {
            ESP_LOGI(TAG, "Stopped");
            vTaskDelete(NULL);
            return;
        }

        power_management->voltage = Power_get_input_voltage(GLOBAL_STATE);
        Power_get_output(GLOBAL_STATE, &power_management->power, &power_management->current);
        power_management->core_voltage = VCORE_get_voltage_mv(GLOBAL_STATE);

        power_management->chip_temp_avg = Thermal_get_chip_temp(GLOBAL_STATE);
        power_management->chip_temp2_avg = Thermal_get_chip_temp2(GLOBAL_STATE);

        power_management->vr_temp = Power_get_vreg_temp(GLOBAL_STATE);
        bool active = GLOBAL_STATE->ASIC_initalized && !is_paused;
        bool valid = sensor_temperature_valid(power_management->chip_temp_avg) &&
            (!(GLOBAL_STATE->DEVICE_CONFIG.EMC2103 || GLOBAL_STATE->DEVICE_CONFIG.TMP1075) || sensor_temperature_valid(power_management->chip_temp2_avg)) &&
            (!GLOBAL_STATE->DEVICE_CONFIG.TPS546 || sensor_temperature_valid(power_management->vr_temp));
        int64_t now = esp_timer_get_time();
        if (sensor_health_update(&sensors, active, valid, now)) power_latch_fault(GLOBAL_STATE, "Temperature sensor unavailable");
        esp_err_t status = active ? VCORE_check_fault(GLOBAL_STATE) : ESP_OK;
        if (sensor_health_update(&status_reads, active, status == ESP_OK, now)) power_latch_fault(GLOBAL_STATE, "Voltage regulator status unavailable");
        if (active && sys_module->power_fault) power_latch_fault(GLOBAL_STATE, "Voltage regulator reported a fault");
        // User pause, hardware fault, or all pools unreachable
        bool wants_stop = sys_module->mining_paused || sys_module->hardware_fault || sys_module->pools_unavailable;
        if (wants_stop && !is_paused) {
            mining_stop(GLOBAL_STATE);
            is_paused = true;
        } else if (!wants_stop && is_paused) {
            is_paused = mining_start(GLOBAL_STATE) == 0;
            last_asic_frequency = power_management->frequency_value;
            // Restart takes seconds: refresh sensors before making decisions.
            continue;
        }

        // If we've paused or have a hardware fault, skip doing anything else
        if (is_paused || sys_module->hardware_fault) {
            vTaskDelay(POLL_RATE / portTICK_PERIOD_MS);
            continue;
        }

        // Only valid samples justify writing reduced recovery settings to NVS.
        // Missing/corrupt readings are handled by the fault latch above.
        bool asic_overheat =
            (sensor_temperature_valid(power_management->chip_temp_avg) && power_management->chip_temp_avg > THROTTLE_TEMP)
            || (sensor_temperature_valid(power_management->chip_temp2_avg) && power_management->chip_temp2_avg > THROTTLE_TEMP);
        bool vr_overheat = sensor_temperature_valid(power_management->vr_temp) &&
                           power_management->vr_temp > TPS546_THROTTLE_TEMP;

        if ((vr_overheat || asic_overheat) && (power_management->frequency_value > 50 || power_management->voltage > 1000)) {
            if (power_management->chip_temp2_avg > 0) {
                ESP_LOGE(TAG, "OVERHEAT! VR: %fC ASIC1: %fC ASIC2: %fC", power_management->vr_temp, power_management->chip_temp_avg, power_management->chip_temp2_avg);
            } else {
                ESP_LOGE(TAG, "OVERHEAT! VR: %fC ASIC: %fC", power_management->vr_temp, power_management->chip_temp_avg);
            }

            last_known_asic_voltage = nvs_config_get_u16(NVS_CONFIG_ASIC_VOLTAGE);
            last_known_asic_frequency = nvs_config_get_float(NVS_CONFIG_ASIC_FREQUENCY);
            ESP_LOGW(TAG, "Entering safe mode due to overheat condition. System operation halted.");
            // Fan controller override is independent of the configured profile.
            // Do not overwrite the user's auto/manual preference.
            sys_module->overheat_mode = true; // Immediate fan safety override before NVS can block.
            mining_stop(GLOBAL_STATE);
            if (!nvs_config_save_overheat_mode(true)) {
                power_latch_fault(GLOBAL_STATE, "Could not persist thermal recovery state");
                is_paused = true;
                continue;
            }
            
            // Note: ASIC temperature readings are invalid when ASIC is powered down (returns -1)
            // For 600-series boards that use ASIC thermal diode, we rely on VR temp and fixed cooling time
            // For boards with EMC internal temp sensor, readings remain valid
            bool asic_temp_valid = GLOBAL_STATE->DEVICE_CONFIG.emc_internal_temp &&
                                   GLOBAL_STATE->DEVICE_CONFIG.EMC2101;
            unsigned cooling_cycles = 0, invalid_cycles = 0;
            const unsigned MIN_COOLING_CYCLES = 6; // Six consecutive 5-second cool samples
            const bool vr_required = GLOBAL_STATE->DEVICE_CONFIG.TPS546;

            while (cooling_cycles < MIN_COOLING_CYCLES && !sys_module->hardware_fault) {
                vTaskDelay(5000 / portTICK_PERIOD_MS);
                power_management->vr_temp = Power_get_vreg_temp(GLOBAL_STATE);
                if (asic_temp_valid) {
                    power_management->chip_temp_avg = Thermal_get_chip_temp(GLOBAL_STATE);
                    power_management->chip_temp2_avg = Thermal_get_chip_temp2(GLOBAL_STATE);
                }
                bool sample_valid = thermal_cooling_sample_valid(vr_required, power_management->vr_temp,
                                                                  asic_temp_valid, power_management->chip_temp_avg);
                if (!sample_valid) {
                    if (++invalid_cycles >= 2) power_latch_fault(GLOBAL_STATE, "Cooling temperature sensor unavailable");
                } else {
                    invalid_cycles = 0;
                }
                bool cool = thermal_cooling_sample_safe(vr_required, power_management->vr_temp,
                                                         asic_temp_valid, power_management->chip_temp_avg,
                                                         TPS546_THROTTLE_TEMP - 10, SAFE_TEMP);
                // Preserve the secondary-temperature interlock if that channel
                // is independently available with the ASIC powered off.
                if (asic_temp_valid && sensor_temperature_valid(power_management->chip_temp2_avg) &&
                    power_management->chip_temp2_avg > SAFE_TEMP) cool = false;
                cooling_cycles = cool ? cooling_cycles + 1 : 0;
                ESP_LOGW(TAG, "Safe mode (cool samples %u/%u) - VR: %.1f°C", cooling_cycles,
                         MIN_COOLING_CYCLES, power_management->vr_temp);
            }
            if (sys_module->hardware_fault) {
                is_paused = true;
                continue;
            }
            ESP_LOGI(TAG, "Temperature normalized after %u cooling cycles. Reinitializing ASIC...", cooling_cycles);
            
            float reduced_asic_frequency;
            uint16_t reduced_voltage;
            float minimum_mv = VCORE_get_minimum_mv(GLOBAL_STATE);
            if (!asic_recovery_frequency(last_known_asic_frequency, ASIC_REDUCTION, &reduced_asic_frequency) ||
                !asic_recovery_voltage(last_known_asic_voltage, minimum_mv, &reduced_voltage)) {
                sys_module->hardware_fault = true;
                snprintf(sys_module->hardware_fault_msg, sizeof(sys_module->hardware_fault_msg),
                         "Unsafe thermal recovery settings; check cooling");
                is_paused = true;
                ESP_LOGE(TAG, "%s", sys_module->hardware_fault_msg);
                continue;
            }
            
            if (!nvs_config_save_recovery_settings(reduced_voltage, reduced_asic_frequency) ||
                nvs_config_get_u16(NVS_CONFIG_ASIC_VOLTAGE) != reduced_voltage ||
                nvs_config_get_float(NVS_CONFIG_ASIC_FREQUENCY) != reduced_asic_frequency) {
                power_latch_fault(GLOBAL_STATE, "Could not persist reduced thermal recovery settings");
                is_paused = true;
                continue;
            }
            
            ESP_LOGI(TAG, "Restoring at reduced settings: %umV (was %umV), %.0f MHz (was %.0f MHz)",
                     reduced_voltage, last_known_asic_voltage, reduced_asic_frequency, last_known_asic_frequency);

            if (sys_module->mining_paused || sys_module->hardware_fault || sys_module->pools_unavailable) {
                is_paused = true;
                continue;
            }
            uint8_t chip_count = mining_start_at(GLOBAL_STATE, reduced_voltage, reduced_asic_frequency);
            if (chip_count == 0) { is_paused = true; continue; }
            // Clearing the flag must also complete successfully.
            if (!nvs_config_save_overheat_mode(false)) {
                power_latch_fault(GLOBAL_STATE, "Could not clear thermal recovery state");
                mining_stop(GLOBAL_STATE);
                is_paused = true;
                continue;
            }
            sys_module->overheat_mode = false; // Only release after successful persistence.
            ESP_LOGI(TAG, "Resuming normal operation at %.0f MHz.", reduced_asic_frequency);
            last_asic_frequency = power_management->frequency_value;
            continue; // Re-read sensors after ASIC initialization.
        }

        uint16_t core_voltage = GLOBAL_STATE->SELF_TEST_MODULE.is_active
                                 ? GLOBAL_STATE->DEVICE_CONFIG.family.asic.default_voltage_mv
                                 : nvs_config_get_u16(NVS_CONFIG_ASIC_VOLTAGE);
        float asic_frequency = GLOBAL_STATE->SELF_TEST_MODULE.is_active
                                 ? GLOBAL_STATE-> DEVICE_CONFIG.family.asic.default_frequency_mhz
                                 : nvs_config_get_float(NVS_CONFIG_ASIC_FREQUENCY);

        if (!isfinite(asic_frequency) || asic_frequency < ASIC_MIN_FREQUENCY_MHZ ||
            asic_frequency > 800.0f || core_voltage < 700 || core_voltage > 1600) {
            power_latch_fault(GLOBAL_STATE, "Requested ASIC settings invalid");
            mining_stop(GLOBAL_STATE);
            is_paused = true;
            continue;
        }

        // When reducing both settings, reduce the clock before lowering voltage.
        // Increases still receive their requested voltage before the clock ramp.
        if (asic_frequency < last_asic_frequency) {
            if (!apply_requested_frequency(GLOBAL_STATE, asic_frequency)) {
                mining_stop(GLOBAL_STATE); is_paused = true; continue;
            }
            // A successful buffered UART write is not proof the final PLL
            // command reached the wire. Drain it before reducing VCORE.
            if (core_voltage < last_core_voltage &&
                uart_wait_tx_done(UART_NUM_1, pdMS_TO_TICKS(1000)) != ESP_OK) {
                power_latch_fault(GLOBAL_STATE, "ASIC frequency command drain failed");
                mining_stop(GLOBAL_STATE); is_paused = true; continue;
            }
            last_asic_frequency = asic_frequency;
        }

        if (core_voltage != last_core_voltage) {
            ESP_LOGI(TAG, "setting new vcore voltage to %umV", core_voltage);
            if (VCORE_set_voltage(GLOBAL_STATE, (double) core_voltage / 1000.0) != ESP_OK) {
                power_latch_fault(GLOBAL_STATE, "ASIC voltage change failed");
                mining_stop(GLOBAL_STATE); is_paused = true; continue;
            }
            last_core_voltage = core_voltage;
        }

        if (asic_frequency != last_asic_frequency) {
            if (!apply_requested_frequency(GLOBAL_STATE, asic_frequency)) {
                mining_stop(GLOBAL_STATE); is_paused = true; continue;
            }
            last_asic_frequency = asic_frequency;
        }

        // Check for changing of overheat mode
        bool new_overheat_mode = nvs_config_get_bool(NVS_CONFIG_OVERHEAT_MODE);
        
        if (new_overheat_mode != sys_module->overheat_mode) {
            sys_module->overheat_mode = new_overheat_mode;
            ESP_LOGI(TAG, "Overheat mode updated to: %d", sys_module->overheat_mode);
        }



        // looper:
        vTaskDelay(POLL_RATE / portTICK_PERIOD_MS);
    }
}
