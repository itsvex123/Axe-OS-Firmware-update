#pragma once
#include "hashrate_monitor_task.h"
#include <stdlib.h>
typedef unsigned TickType_t;
#define portTICK_PERIOD_MS 1
TickType_t xTaskGetTickCount(void);
void vTaskDelay(unsigned t);
void vTaskDelayUntil(TickType_t *last,unsigned period);
void vTaskDelete(void *task);
typedef struct {
 float current_hashrate,error_percentage,hashrate_1m,hashrate_10m,hashrate_1h;
 bool mining_paused,hardware_fault,pools_unavailable,overheat_mode;
} SystemModule;
typedef struct GlobalState {
 HashrateMonitorModule HASHRATE_MONITOR_MODULE;
 SystemModule SYSTEM_MODULE;
 struct {struct {int asic_count;struct {int id,hash_domains;}asic;}family;} DEVICE_CONFIG;
 struct {bool is_active;} SELF_TEST_MODULE;
 struct {float actual_frequency,frequency_value,expected_hashrate;} POWER_MANAGEMENT_MODULE;
 bool ASIC_initalized;
} GlobalState;
