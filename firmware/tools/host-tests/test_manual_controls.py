from pathlib import Path
import os, subprocess, tempfile
r=Path(__file__).resolve().parents[2]
s=(r/'main/tasks/power_management_task.c').read_text()
s='\n'.join(x for x in s.splitlines() if not x.startswith('#include')).replace('static const char * TAG = "power_management";','')
prefix=r'''
#include <stdio.h>
#include <stdbool.h>
#include <stdint.h>
#include <assert.h>
#include <string.h>
#include <math.h>
#include "sensor_health.h"
#include "frequency_limits.h"
#include "power_management_task.h"
#define ESP_OK 0
#define ESP_LOGI(...) ((void)0)
#define ESP_LOGW(...) ((void)0)
#define ESP_LOGE(...) ((void)0)
#define portTICK_PERIOD_MS 1
#define pdMS_TO_TICKS(x) (x)
#define UART_NUM_1 1
#define ASIC_INIT_RECOVERY 1
enum {NVS_CONFIG_ASIC_VOLTAGE,NVS_CONFIG_ASIC_FREQUENCY,NVS_CONFIG_AUTO_FAN_SPEED,NVS_CONFIG_MANUAL_FAN_SPEED,NVS_CONFIG_OVERHEAT_MODE};
typedef int esp_err_t;
typedef struct {bool hardware_fault,power_fault,mining_paused,pools_unavailable,overheat_mode;char hardware_fault_msg[128];} SystemModule;
struct GlobalState {PowerManagementModule POWER_MANAGEMENT_MODULE;SystemModule SYSTEM_MODULE;
struct {bool is_finished,is_active;} SELF_TEST_MODULE;
struct {bool EMC2101,EMC2103,TMP1075,TPS546,emc_internal_temp;struct {struct {float small_core_count,default_frequency_mhz;uint16_t default_voltage_mv;} asic;int asic_count;} family;} DEVICE_CONFIG;bool ASIC_initalized;};
static GlobalState *test_state;
static int tick,mode,events,cooling_reads,drain_calls;static char order[64];static float freq;static uint16_t mv;static bool overheat;
static uint16_t nvs_config_get_u16(int n){return n==NVS_CONFIG_ASIC_VOLTAGE?mv:100;}
static float nvs_config_get_float(int n){(void)n;return freq;}
static bool nvs_config_get_bool(int n){return n==NVS_CONFIG_OVERHEAT_MODE?overheat:false;}
static bool nvs_config_save_recovery_settings(uint16_t v,float f){if(mode==8)return false;mv=v;freq=f;return true;}
static bool nvs_config_save_overheat_mode(bool v){assert(test_state->SYSTEM_MODULE.overheat_mode);if(mode==9&&v)return false;if(mode==10&&!v)return false;overheat=v;return true;}
static bool ASIC_set_frequency(GlobalState*g){order[events++]='F';if(mode==11&&tick==2)return false;g->POWER_MANAGEMENT_MODULE.actual_frequency=g->POWER_MANAGEMENT_MODULE.frequency_value;return true;}
static void ASIC_set_nonce_space(GlobalState*g){(void)g;}
static void SYSTEM_checkpoint_mining_stats(GlobalState*g){assert(!g->ASIC_initalized);}
static int VCORE_set_voltage(GlobalState*g,double v){if(mode==11&&tick==2)assert(v==0&& !g->ASIC_initalized);if(mode==12&&tick==3)assert(v==0&&!g->ASIC_initalized);order[events++]='V';return mode==1&&tick==2&&v>0?-1:0;}
static int VCORE_check_fault(GlobalState*g){(void)g;return ESP_OK;}
static float VCORE_get_minimum_mv(GlobalState*g){(void)g;return 1000;}
static float VCORE_get_voltage_mv(GlobalState*g){(void)g;return mv;}
static int asic_hold_reset_low(void){assert(!test_state->ASIC_initalized);return ESP_OK;}
static void vTaskDelay(int n){(void)n;}
static void vTaskDelete(void*p){(void)p;}
static void uart_flush(int n){(void)n;}
static int uart_wait_tx_done(int n,int t){assert(n==UART_NUM_1&&t==1000);drain_calls++;return mode==12?-1:ESP_OK;}
static uint8_t asic_initialize(GlobalState*g,int m,int d){(void)m;(void)d;g->ASIC_initalized=true;g->POWER_MANAGEMENT_MODULE.actual_frequency=g->POWER_MANAGEMENT_MODULE.frequency_value;return 1;}
static void suffixString(double n,char*b,size_t z,int d){(void)n;(void)d;snprintf(b,z,"test");}
static int64_t esp_timer_get_time(void){return (int64_t)tick*100000;}
static void Power_get_output(GlobalState*g,float*p,float*c){(void)g;*p=20;*c=4;}
static float Power_get_vreg_temp(GlobalState*g){
 if(!g->ASIC_initalized&&tick==2&&mode>=3){
   ++cooling_reads;
   if(mode==3)return -1; // Repeated regulator communication failure while cooling
   if(mode==4&&cooling_reads==5)return 100; // Warm fifth sample breaks cooldown streak
   if(mode==5&&cooling_reads==3)return -1; // Single invalid sample breaks streak
 }
 return 65;
}
static float Thermal_get_chip_temp(GlobalState*g){if(mode==6&&!g->ASIC_initalized)return 42;return mode==7&&tick==2?16384:mode>=2&&mode<=10&&tick==2?80:tick==2?55.8f:60;}
static float Thermal_get_chip_temp2(GlobalState*g){if(mode==6&&!g->ASIC_initalized)return cooling_reads==5?50:42;return -1;}
static float Power_get_input_voltage(GlobalState*g){
 ++tick;if(tick==2){freq=mode==11?500:625;mv=mode==11?1100:1200;events=0;}
 if(mode==12&&tick==3){freq=500;mv=1100;events=0;}
 if(mode==12&&tick==4)assert(!g->ASIC_initalized&&g->SYSTEM_MODULE.hardware_fault&&drain_calls==1&&events==2&&order[0]=='F'&&order[1]=='V');
 if(mode==0){
  if(tick==3){assert(g->POWER_MANAGEMENT_MODULE.frequency_value==625);assert(events==2&&order[0]=='V'&&order[1]=='F');freq=650;mv=1225;events=0;}
  if(tick==4){assert(g->POWER_MANAGEMENT_MODULE.frequency_value==650);assert(events==2&&order[0]=='V'&&order[1]=='F');freq=525;mv=1150;events=0;}
  if(tick==5){assert(g->POWER_MANAGEMENT_MODULE.frequency_value==525);assert(events==2&&order[0]=='F'&&order[1]=='V');g->SYSTEM_MODULE.mining_paused=true;}
  if(tick==6){assert(!g->ASIC_initalized);g->SYSTEM_MODULE.mining_paused=false;freq=675;mv=1250;}
  if(tick==7){assert(g->ASIC_initalized&&g->POWER_MANAGEMENT_MODULE.frequency_value==675);freq=650;mv=1200;events=0;}
  if(tick==8){assert(g->POWER_MANAGEMENT_MODULE.frequency_value==650);assert(events==2&&order[0]=='F'&&order[1]=='V');}
 }else if(tick==3){if(mode==1)assert(g->SYSTEM_MODULE.hardware_fault&&!g->ASIC_initalized);if(mode>=2&&mode<=6)assert(events>=1&&order[0]=='V');if(mode==2)assert(g->ASIC_initalized&&freq==525&&mv==1100&&!overheat&&!g->SYSTEM_MODULE.overheat_mode);
 if(mode==3)assert(!g->ASIC_initalized&&g->SYSTEM_MODULE.hardware_fault&&freq==625&&mv==1200&&overheat&&cooling_reads==2);
 if(mode==4)assert(g->ASIC_initalized&&freq==525&&mv==1100&&!overheat&&cooling_reads==11);
 if(mode==5)assert(g->ASIC_initalized&&freq==525&&mv==1100&&!overheat&&cooling_reads==9);
 if(mode==6)assert(g->ASIC_initalized&&freq==525&&mv==1100&&!overheat&&cooling_reads==11);
 if(mode==7)assert(g->ASIC_initalized&&freq==625&&mv==1200&&!overheat&&!g->SYSTEM_MODULE.hardware_fault);
 if(mode==8)assert(!g->ASIC_initalized&&freq==625&&mv==1200&&overheat&&g->SYSTEM_MODULE.hardware_fault);
 if(mode==9)assert(!g->ASIC_initalized&&!overheat&&g->SYSTEM_MODULE.hardware_fault&&g->SYSTEM_MODULE.overheat_mode);
 if(mode==10)assert(!g->ASIC_initalized&&overheat&&g->SYSTEM_MODULE.hardware_fault&&g->SYSTEM_MODULE.overheat_mode);if(mode==11)assert(!g->ASIC_initalized&&g->SYSTEM_MODULE.hardware_fault&&events==2&&order[0]=='F'&&order[1]=='V');}
 if(tick==8)g->SELF_TEST_MODULE.is_finished=true;return 5200;
}
'''
main=r'''
int main(void){for(mode=0;mode<13;mode++){GlobalState g={0};test_state=&g;tick=events=cooling_reads=drain_calls=0;freq=525;mv=1150;overheat=false;g.ASIC_initalized=true;g.DEVICE_CONFIG.TPS546=true;if(mode==6){g.DEVICE_CONFIG.EMC2101=true;g.DEVICE_CONFIG.emc_internal_temp=true;}g.DEVICE_CONFIG.family.asic.small_core_count=2040;g.DEVICE_CONFIG.family.asic_count=1;POWER_MANAGEMENT_task(&g);assert(tick==8);if(mode==0)assert(!g.SYSTEM_MODULE.hardware_fault&&g.POWER_MANAGEMENT_MODULE.frequency_value==650);}puts("PASS actual power task: manual 525/625/650/675 MHz, 1150/1200/1225/1250 mV, no 55C cap, ordered changes, pause/resume, voltage failure, original overheat recovery, fail-closed missing temperature, consecutive cool samples, failed recovery persistence keeps ASIC off, immediate runtime overheat guard before storage, failed overheat flag persistence keeps ASIC off, thermal shutdown skips ramp and failed ramp or UART drain prevents lower-voltage operation");}
'''
with tempfile.TemporaryDirectory() as d:
 p=Path(d);(p/'test.c').write_text(prefix+s+main)
 for opt in ['-O0','-O2']:
  subprocess.run(['gcc',opt,'-std=gnu11','-Wall','-Wextra','-Werror','-Wno-misleading-indentation','-fsanitize=address,undefined','-no-pie','-I'+str(r/'main/tasks'),'-I'+str(r/'main/power'),str(p/'test.c'),'-lm','-o',str(p/'test')],check=True)
  subprocess.run([str(p/'test')],env={**os.environ,'ASAN_OPTIONS':'detect_leaks=0'},check=True)

fan_source=(r/"main/tasks/fan_controller_task.c").read_text()
assert "if (GLOBAL_STATE->SYSTEM_MODULE.overheat_mode || nvs_config_get_bool(NVS_CONFIG_OVERHEAT_MODE))" in fan_source
print("PASS fan high guard checks immediate runtime flag before persisted NVS flag")
