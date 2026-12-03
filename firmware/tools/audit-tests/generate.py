from pathlib import Path
import re
root=Path(__file__).resolve().parents[2];out=Path(__file__).resolve().parent
def function(s,name):
 m=re.search(r'^\w[^\n]*\b'+re.escape(name)+r'\([^;]*?\)\s*\{',s,re.M);assert m,name
 start=m.start();i=s.index('{',start)+1;level=1
 while level:
  if s[i]=='{':level+=1
  if s[i]=='}':level-=1
  i+=1
 return '\n'.join(line.rstrip() for line in s[start:i].splitlines())
# All extracted function bodies below come verbatim from the candidate.
s=(root/'components/asic/bm1370.c').read_text();old=(out/'reference_decoder.c').read_text();old=old.replace(function(old,'BM1370_process_work'),function(s,'BM1370_process_work'));(out/'decoder.c').write_text(old)
s=(root/'main/thermal/EMC2101.c').read_text()
prefix='''#include <stdint.h>
#include <stdio.h>
#include <assert.h>
typedef int esp_err_t;
#define ESP_OK 0
#define ESP_LOGE(...) ((void)0)
#define ESP_LOGW(...) ((void)0)
#define EMC2101_TACH_LSB 0
#define EMC2101_TACH_MSB 1
static int emc2101_dev_handle,fail_read;static unsigned period;
static int i2c_bitaxe_register_read(int h,int reg,uint8_t*out,int n){(void)h;(void)n;if(fail_read==reg+1)return -1;*out=reg?period>>8:period&255;return 0;}
'''
(out/'tach.c').write_text(prefix+function(s,'EMC2101_get_fan_speed')+'''int main(void){for(period=0;period<65536;period++){unsigned expected=period?(uint16_t)(5400000/period):0;if(expected==82)expected=0;assert(EMC2101_get_fan_speed()==expected);}for(fail_read=1;fail_read<3;fail_read++)assert(!EMC2101_get_fan_speed());puts("PASS all 65536 tach periods and both read failures");}''')
s=(root/'main/tasks/fan_controller_task.c').read_text()
prefix='''#include <stdio.h>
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
'''
(out/'fan.c').write_text(prefix+function(s,'update_fan_speed')+'''int main(void){GlobalState g={0};update_fan_speed(&g,0,"Manual");assert(calls==1&&fan_command_valid);update_fan_speed(&g,50,"Auto");assert(calls==2&&applied==.5f);fail=1;update_fan_speed(&g,100,"Fault");assert(calls==3&&g.POWER_MANAGEMENT_MODULE.fan_perc==50&&!fan_command_valid&&g.SYSTEM_MODULE.hardware_fault);update_fan_speed(&g,100,"Fault");assert(calls==4);fail=0;update_fan_speed(&g,100,"Fault");assert(calls==5&&applied==1&&fan_command_valid);update_fan_speed(&g,100,"Fault");assert(calls==5);update_fan_speed(&g,-10,"Manual");assert(applied==0);update_fan_speed(&g,NAN,"Auto");assert(applied==1);g.POWER_MANAGEMENT_MODULE.fan_perc=NAN;update_fan_speed(&g,60,"Auto");assert(applied==.6f);for(int i=0;i<10000;i++){fail=i%3==0;update_fan_speed(&g,(float)(i%101),"Auto");assert(fan_command_valid==!fail);}puts("PASS fan initial command, failed command retry, cache commit, clamps/NaN, 10000 transitions");}''')
s=(root/'main/tasks/power_management_task.c').read_text()
prefix='''#include <stdio.h>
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
'''
prefix += "\n#include <math.h>\n#define MD_FAULT 11\n\n"
body='\n'.join(function(s,n) for n in ['power_latch_fault','mining_stop','mining_start'])
(out/'power_transition.c').write_text(prefix+body+'''int main(void){GlobalState g={0};detected=1;assert(mining_start(&g)==1&&g.ASIC_initalized&&!g.SYSTEM_MODULE.hardware_fault);assert(g.POWER_MANAGEMENT_MODULE.frequency_value==650);fail_on=1;assert(!mining_start(&g));assert(init_count==1&&off_count==1&&!g.ASIC_initalized&&g.SYSTEM_MODULE.hardware_fault);assert(strstr(g.SYSTEM_MODULE.hardware_fault_msg,"restore"));memset(&g,0,sizeof(g));fail_on=0;detected=0;assert(!mining_start(&g));assert(init_count==2&&off_count==2&&reset_count==2&&g.SYSTEM_MODULE.hardware_fault);assert(strstr(g.SYSTEM_MODULE.hardware_fault_msg,"restart"));memset(&g,0,sizeof(g));fail_off=1;g.ASIC_initalized=true;mining_stop(&g);assert(g.SYSTEM_MODULE.hardware_fault&&!g.ASIC_initalized&&reset_count==3&&g.POWER_MANAGEMENT_MODULE.expected_hashrate==0);puts("PASS power restore failure blocks init, failed init powers off, failed off command latches fault and holds reset");}''')
# Parser with real cJSON and explicit failure injection only in production-owned allocations.
s=(root/'components/stratum/stratum_api.c').read_text();u=(root/'components/stratum/utils.c').read_text()
prefix='''#include <assert.h>
#include <stdlib.h>
#include <stdint.h>
#include <string.h>
#include <stdio.h>
#include <math.h>
#include "stratum_api.h"
#include "cJSON.h"
#define ESP_LOGE(...) ((void)0)
#define ESP_LOGW(...) ((void)0)
#define ESP_LOGI(...) ((void)0)
#define ESP_LOGD(...) ((void)0)
static int fail_at,calls,live;
static void *fmalloc(size_t n){if(++calls==fail_at)return NULL;void*p=malloc(n);if(p)live++;return p;}
static void *fcalloc(size_t n,size_t z){void*p=fmalloc(n*z);if(p)memset(p,0,n*z);return p;}
static char *fstrdup(const char*s){size_t n=strlen(s)+1;char*p=fmalloc(n);if(p)memcpy(p,s,n);return p;}
static void ffree(void*p){if(p){live--;free(p);}}
#define malloc fmalloc
#define calloc fcalloc
#define strdup fstrdup
#define free ffree
'''
hexdata=u[u.index('static const uint8_t hex_val_table'):u.index('size_t bin2hex')]
body='\n'.join(function(s,n) for n in ['STRATUM_V1_free_mining_notify','valid_hex_field','parse_mining_notify','parse_extranonce_fields','parse_set_difficulty','parse_set_extranonce','parse_subscribe_result'])
(out/'parser.c').write_text(prefix+hexdata+function(u,'hex2bin')+'\n'+body+'\n'+(out/'parser_main.inc').read_text())
s=(root/'main/http_server/http_server.c').read_text();(out/'ota.c').write_text((out/'ota_stubs.inc').read_text()+function(s,'POST_OTA_update')+(out/'ota_main.inc').read_text())
