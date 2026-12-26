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
#define NVS_CONFIG_ASIC_FREQUENCY 2
#define ASIC_MIN_FREQUENCY_MHZ 50.0f
#define ASIC_INIT_RECOVERY 1
typedef struct {struct{float frequency_value,expected_hashrate,actual_frequency;}POWER_MANAGEMENT_MODULE;struct{bool hardware_fault,overheat_mode;char hardware_fault_msg[128];}SYSTEM_MODULE;bool ASIC_initalized;struct{struct{struct{int small_core_count;}asic;int asic_count;}family;}DEVICE_CONFIG;}GlobalState;
static int fail_on,fail_off,fail_clock,fail_reset,clock_count,init_count,reset_count,off_count,detected;static float requested;
static void SYSTEM_checkpoint_mining_stats(GlobalState*g){assert(!g->ASIC_initalized);}
static bool ASIC_set_frequency(GlobalState*g){assert(!g->ASIC_initalized);clock_count++;return !fail_clock;}
static int VCORE_set_voltage(GlobalState*g,float v){(void)g;requested=v;if(v==0){off_count++;return fail_off?-1:0;}return fail_on?-1:0;}
static int asic_hold_reset_low(void){reset_count++;return fail_reset?-1:ESP_OK;}static void vTaskDelay(int n){(void)n;}static void uart_flush(int n){(void)n;}
static uint16_t nvs_config_get_u16(int n){(void)n;return 1150;}

static float nvs_config_get_float(int n){(void)n;return 650;}
static void suffixString(uint64_t val,char *buf,size_t cap,int digits){(void)val;(void)digits;if(cap)buf[0]=0;}
static void initialize_frequency_at(GlobalState *state,float frequency);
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
static void initialize_frequency_at(GlobalState * GLOBAL_STATE, float frequency)
{

    GLOBAL_STATE->POWER_MANAGEMENT_MODULE.frequency_value = frequency;
    GLOBAL_STATE->POWER_MANAGEMENT_MODULE.actual_frequency = 50.0;
    GLOBAL_STATE->POWER_MANAGEMENT_MODULE.expected_hashrate = expected_hashrate(GLOBAL_STATE);

    char expected_hashrate_str[16] = {0};
    suffixString(GLOBAL_STATE->POWER_MANAGEMENT_MODULE.expected_hashrate * 1e9, expected_hashrate_str, sizeof(expected_hashrate_str), 0);
    ESP_LOGI(TAG, "ASIC Frequency: %g MHz, Expected hashrate: %sH/s", frequency, expected_hashrate_str);
}int main(void){GlobalState g={0};detected=1;assert(mining_start_at(&g,1150,NAN)==0&&g.SYSTEM_MODULE.hardware_fault&&!init_count&&!off_count);memset(&g,0,sizeof(g));assert(mining_start(&g)==1&&g.ASIC_initalized&&!g.SYSTEM_MODULE.hardware_fault);assert(g.POWER_MANAGEMENT_MODULE.frequency_value==650);fail_on=1;assert(!mining_start(&g));assert(init_count==1&&off_count==1&&!g.ASIC_initalized&&g.SYSTEM_MODULE.hardware_fault);assert(strstr(g.SYSTEM_MODULE.hardware_fault_msg,"restore"));memset(&g,0,sizeof(g));fail_on=0;detected=0;assert(!mining_start(&g));assert(init_count==2&&off_count==2&&reset_count==2&&g.SYSTEM_MODULE.hardware_fault);assert(strstr(g.SYSTEM_MODULE.hardware_fault_msg,"restart"));memset(&g,0,sizeof(g));fail_off=1;g.ASIC_initalized=true;mining_stop(&g);assert(g.SYSTEM_MODULE.hardware_fault&&!g.ASIC_initalized&&reset_count==3&&g.POWER_MANAGEMENT_MODULE.expected_hashrate==0);fail_off=0;memset(&g,0,sizeof(g));g.ASIC_initalized=true;g.SYSTEM_MODULE.overheat_mode=true;int prior_clocks=clock_count;mining_stop(&g);assert(clock_count==prior_clocks&&!g.ASIC_initalized&&off_count==4&&reset_count==4);memset(&g,0,sizeof(g));fail_reset=1;g.ASIC_initalized=true;mining_stop(&g);assert(g.SYSTEM_MODULE.hardware_fault&&!g.ASIC_initalized&&off_count==5&&reset_count==5);memset(&g,0,sizeof(g));fail_reset=0;fail_clock=1;g.ASIC_initalized=true;mining_stop(&g);assert(g.SYSTEM_MODULE.hardware_fault&&!g.ASIC_initalized&&off_count==6&&reset_count==6);puts("PASS invalid settings, failed voltage/init/off/reset/clock and overheat bypass of clock ramp");}