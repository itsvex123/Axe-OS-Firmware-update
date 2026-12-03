#include <stdio.h>
#include <assert.h>
#include <math.h>
#include <stdbool.h>
#include <string.h>
#define EPSILON 0.0001f
#define ESP_OK 0
#define ESP_LOGI(...) ((void)0)
#define ESP_LOGE(...) ((void)0)
typedef struct {struct{float fan_perc;}POWER_MANAGEMENT_MODULE;struct{bool hardware_fault;char hardware_fault_msg[128];}SYSTEM_MODULE;int DEVICE_CONFIG;}GlobalState;
static const char *prev_context="";static bool fan_command_valid=false;
static int fail,calls;static float applied;
static int Thermal_set_fan_percent(int*d,float p){(void)d;calls++;if(fail)return -1;applied=p;return 0;}
static void update_fan_speed(GlobalState * GLOBAL_STATE, float target_perc, const char * context)
{
    if (!isfinite(target_perc)) target_perc = 100.0f;
    if (target_perc > 100.0f) target_perc = 100.0f;
    if (target_perc < 0.0f) target_perc = 0.0f;

    bool target_changed = !fan_command_valid || !isfinite(GLOBAL_STATE->POWER_MANAGEMENT_MODULE.fan_perc) || fabs(GLOBAL_STATE->POWER_MANAGEMENT_MODULE.fan_perc - target_perc) > EPSILON;
    if (strcmp(context, prev_context) != 0) {
        prev_context = context;
        ESP_LOGI(TAG, "Set to %s mode, fan speed: %.1f%%", context, target_perc);
    } else {
        if (target_changed && strcmp(context, "Auto") != 0) {
            ESP_LOGI(TAG, "%s mode, fan speed: %.1f%%", context, target_perc);
        }
    }
    if (target_changed) {
        if (Thermal_set_fan_percent(&GLOBAL_STATE->DEVICE_CONFIG, target_perc / 100.0f) != ESP_OK) {
            ESP_LOGE(TAG, "FATAL: Fan Control Failed (%s). Flagging hardware fault.", context);
            fan_command_valid = false;
            GLOBAL_STATE->SYSTEM_MODULE.hardware_fault = true;
            snprintf(GLOBAL_STATE->SYSTEM_MODULE.hardware_fault_msg, sizeof(GLOBAL_STATE->SYSTEM_MODULE.hardware_fault_msg), "Fan Control Failed (%s)", context);
        } else {
            GLOBAL_STATE->POWER_MANAGEMENT_MODULE.fan_perc = target_perc;
            fan_command_valid = true;
        }
    }
}int main(void){GlobalState g={0};update_fan_speed(&g,0,"Manual");assert(calls==1&&fan_command_valid);update_fan_speed(&g,50,"Auto");assert(calls==2&&applied==.5f);fail=1;update_fan_speed(&g,100,"Fault");assert(calls==3&&g.POWER_MANAGEMENT_MODULE.fan_perc==50&&!fan_command_valid&&g.SYSTEM_MODULE.hardware_fault);update_fan_speed(&g,100,"Fault");assert(calls==4);fail=0;update_fan_speed(&g,100,"Fault");assert(calls==5&&applied==1&&fan_command_valid);update_fan_speed(&g,100,"Fault");assert(calls==5);update_fan_speed(&g,-10,"Manual");assert(applied==0);update_fan_speed(&g,NAN,"Auto");assert(applied==1);g.POWER_MANAGEMENT_MODULE.fan_perc=NAN;update_fan_speed(&g,60,"Auto");assert(applied==.6f);for(int i=0;i<10000;i++){fail=i%3==0;update_fan_speed(&g,(float)(i%101),"Auto");assert(fan_command_valid==!fail);}puts("PASS fan initial command, failed command retry, cache commit, clamps/NaN, 10000 transitions");}
