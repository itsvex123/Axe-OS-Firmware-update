from pathlib import Path
import os,subprocess,tempfile
r=Path(__file__).resolve().parents[2];s=(r/'main/power/TPS546.c').read_text();body=s[s.index('esp_err_t TPS546_set_vout('):s.index('\nvoid TPS546_show_voltage_settings')]
prefix=r'''
#include <math.h>
#include <stdint.h>
#include <assert.h>
#include <stdio.h>
#define ESP_OK 0
#define ESP_FAIL -1
#define ESP_LOGE(...) ((void)0)
#define ESP_LOGI(...) ((void)0)
#define ESP_RETURN_ON_ERROR(e,...) do{int err=(e);if(err)return err;}while(0)
#define OPERATION_ON 128
#define OPERATION_OFF 0
#define TPS546_POWER_GOOD_GRACE_MS 1000
#define pdMS_TO_TICKS(n) (n)
enum{PMBUS_OPERATION,PMBUS_VOUT_COMMAND};typedef int esp_err_t;
static struct{float TPS546_INIT_VOUT_MIN,TPS546_INIT_VOUT_MAX;}tps546_config={1,2};
static unsigned tps546_power_good_grace_until;static int fault,calls;static uint16_t command;static uint8_t operation;
static unsigned xTaskGetTickCount(void){return 10;}
static uint16_t float_2_ulinear16(float f){assert(isfinite(f));return(uint16_t)(f*512);}
static int smb_write_byte(int r,uint8_t v){assert(r==PMBUS_OPERATION);calls++;operation=v;return fault==1?-1:0;}
static int smb_read_byte(int r,uint8_t*v){assert(r==PMBUS_OPERATION);calls++;*v=fault==3?operation^128:operation;return fault==2?-1:0;}
static int smb_write_word(int r,uint16_t v){assert(r==PMBUS_VOUT_COMMAND);calls++;command=v;return fault==4?-1:0;}
static int smb_read_word(int r,uint16_t*v){assert(r==PMBUS_VOUT_COMMAND);calls++;*v=fault==6?command^1:command;return fault==5?-1:0;}
static int TPS546_write_vout_limit_ratios(float v){(void)v;calls++;return fault==7?-1:0;}
'''
main=r'''
int main(void){for(unsigned mv=1000;mv<=1400;mv+=5){fault=0;calls=0;assert(!TPS546_set_vout(mv/1000.0f));assert(command==float_2_ulinear16(mv/1000.0f));assert(operation==OPERATION_ON&&calls==5);}float invalid[]={NAN,INFINITY,-INFINITY,-1,.9f,2.1f};for(unsigned i=0;i<sizeof invalid/sizeof*invalid;i++){calls=0;assert(TPS546_set_vout(invalid[i])<0&&calls==0);}for(fault=1;fault<=7;fault++)assert(TPS546_set_vout(1.2f)<0);for(fault=1;fault<=3;fault++)assert(TPS546_set_vout(0)<0);fault=0;assert(!TPS546_set_vout(0)&&!operation&&!tps546_power_good_grace_until);puts("PASS actual TPS546 setter: 81 command values, invalid inputs, 7 enable failures, 3 disable failures and read-back verification");}
'''
with tempfile.TemporaryDirectory() as d:
 p=Path(d);(p/'test.c').write_text(prefix+body+main)
 for opt in ['-O0','-O2']:
  subprocess.run(['gcc',opt,'-Wall','-Wextra','-Werror','-fsanitize=address,undefined',str(p/'test.c'),'-lm','-o',str(p/'test')],check=True)
  subprocess.run([str(p/'test')],env={**os.environ,'ASAN_OPTIONS':'detect_leaks=0'},check=True)
