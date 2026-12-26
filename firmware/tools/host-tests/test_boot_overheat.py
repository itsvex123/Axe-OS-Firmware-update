"""Exercise production boot thermal hold and verify its existing UI recovery route."""
from pathlib import Path
import os, subprocess, tempfile
root=Path(__file__).resolve().parents[2]
source=(root/'main/main.c').read_text()
start=source.index('static void boot_hold_interrupted_overheat(')
end=source.index('\n}',start)+2
body=source[start:end]
pre=r'''
#include <stdbool.h>
#include <assert.h>
#include <stdio.h>
#include <string.h>
#define ESP_OK 0
#define ESP_LOGE(...) ((void)0)
typedef struct{struct{bool overheat_mode,hardware_fault;char hardware_fault_msg[64];}SYSTEM_MODULE;struct{bool is_active;}SELF_TEST_MODULE;}GlobalState;
static int reset_calls,off_calls;static bool regulator_initialized,reset_fail,off_fail;
static int asic_hold_reset_low(void){reset_calls++;return reset_fail?-1:0;}
static bool VCORE_is_initialized(void){return regulator_initialized;}
static int VCORE_set_voltage(GlobalState*g,float v){assert(v==0&&g->SYSTEM_MODULE.hardware_fault&&g->SYSTEM_MODULE.overheat_mode);off_calls++;return off_fail?-1:0;}
'''
main=r'''
int main(void){
 for(unsigned i=0;i<16;i++){GlobalState g={0};reset_calls=off_calls=0;g.SYSTEM_MODULE.overheat_mode=i&1;regulator_initialized=i&2;reset_fail=i&4;off_fail=i&8;boot_hold_interrupted_overheat(&g);assert(g.SYSTEM_MODULE.overheat_mode==(bool)(i&1));assert(g.SYSTEM_MODULE.hardware_fault==(bool)(i&1));assert(reset_calls==(bool)(i&1));assert(off_calls==((bool)(i&1)&&regulator_initialized));if(i&1)assert(strstr(g.SYSTEM_MODULE.hardware_fault_msg,"restart"));}
 puts("PASS interrupted overheat boot: 16 normal/flagged, regulator/reset/off failure cases; persisted flag not cleared");
}
'''
with tempfile.TemporaryDirectory() as d:
 p=Path(d);(p/'test.c').write_text(pre+body+main)
 for opt in ['-O0','-O2']:
  subprocess.run(['gcc',opt,'-g','-std=gnu11','-Wall','-Wextra','-Werror','-fsanitize=address,undefined','-no-pie',str(p/'test.c'),'-o',str(p/'test')],check=True)
  subprocess.run([str(p/'test')],check=True,env={**os.environ,'ASAN_OPTIONS':'detect_leaks=0'})
assert source.index('boot_hold_interrupted_overheat(&GLOBAL_STATE);') < source.index('xTaskCreate(FAN_CONTROLLER_task')
assert 'if (system_init_ret == ESP_OK && !GLOBAL_STATE.SYSTEM_MODULE.hardware_fault)' in source
fan=(root/'main/tasks/fan_controller_task.c').read_text()
assert 'if (GLOBAL_STATE->SYSTEM_MODULE.overheat_mode || nvs_config_get_bool(NVS_CONFIG_OVERHEAT_MODE))' in fan
assert 'update_fan_speed(GLOBAL_STATE, 100.0f, "Overheat");' in fan
ui=(root/'main/http_server/axe-os/src/app/components/edit/edit.component.ts').read_text()
assert 'this.form.patchValue({ overheat_mode: 0 });' in ui and 'this.systemService.restart(this.uri)' in ui
print("PASS source ordering: hold before protection tasks, fault prevents ASIC startup, high-fan guard and existing Settings override/restart route retained")
