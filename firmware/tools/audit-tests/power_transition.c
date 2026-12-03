#include <stdio.h>
#include <stdbool.h>
#include <stdint.h>
#include <assert.h>
#include <string.h>
#define ESP_OK 0
#define ESP_LOGI(...) ((void)0)
#define ESP_LOGE(...) ((void)0)
#define portTICK_PERIOD_MS 1
#define UART_NUM_1 1
#define NVS_CONFIG_ASIC_VOLTAGE 1
#define ASIC_INIT_RECOVERY 1
typedef struct {struct{float frequency_value,expected_hashrate;}POWER_MANAGEMENT_MODULE;struct{bool hardware_fault;char hardware_fault_msg[128];}SYSTEM_MODULE;bool ASIC_initalized;}GlobalState;
static int fail_on,fail_off,init_count,reset_count,off_count,detected;static float requested;
static void SYSTEM_checkpoint_mining_stats(GlobalState*g){assert(!g->ASIC_initalized);}
static void ASIC_set_frequency(GlobalState*g){(void)g;}static void ASIC_set_nonce_space(GlobalState*g){(void)g;}
static int VCORE_set_voltage(GlobalState*g,float v){(void)g;requested=v;if(v==0){off_count++;return fail_off?-1:0;}return fail_on?-1:0;}
static void asic_hold_reset_low(void){reset_count++;}static void vTaskDelay(int n){(void)n;}static void uart_flush(int n){(void)n;}
static uint16_t nvs_config_get_u16(int n){(void)n;return 1150;}

static void POWER_MANAGEMENT_init_frequency(GlobalState*g){g->POWER_MANAGEMENT_MODULE.frequency_value=650;}
static uint8_t asic_initialize(GlobalState*g,int mode,int delay){(void)mode;(void)delay;init_count++;g->ASIC_initalized=detected>0;return detected;}

#include <math.h>
#define MD_FAULT 11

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

    // Wind frequency down to 50 MHz before cutting power. This also updates
    // the transition tracker so the ramp starts from 50 MHz on next start,
    // rather than the stale pre-reset frequency.
    GLOBAL_STATE->POWER_MANAGEMENT_MODULE.frequency_value = 50;
    GLOBAL_STATE->POWER_MANAGEMENT_MODULE.expected_hashrate = 0;

    ASIC_set_frequency(GLOBAL_STATE);
    ASIC_set_nonce_space(GLOBAL_STATE);

    // Cut ASIC power and hold in reset
    if (VCORE_set_voltage(GLOBAL_STATE, 0.0f) != ESP_OK) {
        power_latch_fault(GLOBAL_STATE, "ASIC power-off command failed");
    }
    asic_hold_reset_low();

    // Mark uninitialized immediately so tasks stop issuing UART commands
    GLOBAL_STATE->ASIC_initalized = false;

    // Give tasks time to complete any in-progress UART operation
    vTaskDelay(500 / portTICK_PERIOD_MS);

    // Flush any stale data from the UART buffers
    uart_flush(UART_NUM_1);
    vTaskDelay(100 / portTICK_PERIOD_MS);

    SYSTEM_checkpoint_mining_stats(GLOBAL_STATE);
    ESP_LOGI(TAG, "Mining stopped");
}
static uint8_t mining_start(GlobalState * GLOBAL_STATE)
{
    ESP_LOGI(TAG, "Starting mining");

    // Restore voltage from NVS
    uint16_t voltage = nvs_config_get_u16(NVS_CONFIG_ASIC_VOLTAGE);
    if (VCORE_set_voltage(GLOBAL_STATE, (double) voltage / 1000.0) != ESP_OK) {
        power_latch_fault(GLOBAL_STATE, "ASIC voltage restore failed");
        mining_stop(GLOBAL_STATE); return 0;
    }

    // Wait for voltage to stabilize before touching the ASIC
    vTaskDelay(500 / portTICK_PERIOD_MS);

    // Clear any accumulated UART garbage before init
    uart_flush(UART_NUM_1);
    vTaskDelay(100 / portTICK_PERIOD_MS);

    POWER_MANAGEMENT_init_frequency(GLOBAL_STATE);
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
}int main(void){GlobalState g={0};detected=1;assert(mining_start(&g)==1&&g.ASIC_initalized&&!g.SYSTEM_MODULE.hardware_fault);assert(g.POWER_MANAGEMENT_MODULE.frequency_value==650);fail_on=1;assert(!mining_start(&g));assert(init_count==1&&off_count==1&&!g.ASIC_initalized&&g.SYSTEM_MODULE.hardware_fault);assert(strstr(g.SYSTEM_MODULE.hardware_fault_msg,"restore"));memset(&g,0,sizeof(g));fail_on=0;detected=0;assert(!mining_start(&g));assert(init_count==2&&off_count==2&&reset_count==2&&g.SYSTEM_MODULE.hardware_fault);assert(strstr(g.SYSTEM_MODULE.hardware_fault_msg,"restart"));memset(&g,0,sizeof(g));fail_off=1;g.ASIC_initalized=true;mining_stop(&g);assert(g.SYSTEM_MODULE.hardware_fault&&!g.ASIC_initalized&&reset_count==3&&g.POWER_MANAGEMENT_MODULE.expected_hashrate==0);puts("PASS power restore failure blocks init, failed init powers off, failed off command latches fault and holds reset");}