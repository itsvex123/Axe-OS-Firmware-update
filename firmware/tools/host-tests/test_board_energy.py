"""Exercise the actual checked TPS and power snapshot functions, with stub bus/time."""
from pathlib import Path
import os, subprocess, tempfile

r = Path(__file__).resolve().parents[2]
source = (r / 'main/power/TPS546.c').read_text()
tps = source[source.index('static bool TPS546_read_iout('):source.index('esp_err_t TPS546_check_phase_currents(')]
power = '\n'.join(l for l in (r/'main/power/power.c').read_text().splitlines() if not l.startswith('#include'))
prefix = r'''
#include <stdint.h>
#include <stdbool.h>
#include <pthread.h>
#include <math.h>
#include <stdio.h>
#include <assert.h>
#define ESP_OK 0
#define ESP_LOGE(tag, ...) ((void)(tag))
enum {PMBUS_READ_IOUT, PMBUS_READ_VOUT};
static float last_iout, last_vout;
static int faults, reads;
static int64_t now_us, read_delay;
static const char *TAG="test";
static int64_t esp_timer_get_time(void) {return now_us;}
static int smb_read_word(int reg, uint16_t *value) {
  reads++;now_us += read_delay;
  if (faults & (1 << reg)) return -1;
  *value=reg==PMBUS_READ_IOUT?10:120;return 0;
}
static float slinear11_2_float(uint16_t v){return (float)v;}
static int decode_ulinear16(uint16_t v,float *out){if(faults&4)return -1;*out=v/100.f;return 0;}
typedef struct {struct {bool TPS546,INA260;struct {float power_offset;} family;} DEVICE_CONFIG;} GlobalState;
static float INA260_read_current(void){return 7;}
static float INA260_read_power(void){return 1000;}
static float INA260_read_voltage(void){return 5000;}
static float TPS546_get_vin(void){return 5;}
static float TPS546_get_temperature(void){return 50;}
'''
main = r'''
int main(void) {
  GlobalState g={.DEVICE_CONFIG={.TPS546=true,.family={.power_offset=2}}};float watts=0,display=0,current=0;
  now_us=100000;assert(!Power_get_board_energy_sample(&watts));
  Power_get_output(&g,&display,&current);
  assert(reads==2&&fabsf(display-14)<.001&&current==10000);
  assert(Power_get_board_energy_sample(&watts)&&fabsf(watts-14)<.001);
  now_us+=1000000;assert(Power_get_board_energy_sample(&watts));
  now_us++;assert(!Power_get_board_energy_sample(&watts));
  for(faults=1;faults<=7;faults++){
    reads=0;Power_get_output(&g,&display,&current);
    assert(reads==2&&fabsf(display-14)<.001&&current==10000);
    assert(!Power_get_board_energy_sample(&watts));
  }
  faults=0;read_delay=130000;Power_get_output(&g,&display,&current);
  assert(!Power_get_board_energy_sample(&watts));
  read_delay=100;Power_get_output(&g,&display,&current);assert(Power_get_board_energy_sample(&watts));
  now_us--;assert(!Power_get_board_energy_sample(&watts));now_us++;
  g.DEVICE_CONFIG.INA260=true;Power_get_output(&g,&display,&current);
  assert(display==1&&current==7&&!Power_get_board_energy_sample(&watts));
  puts("PASS: board estimate requires two fresh reads; cached display preserved, fail/slow/expired/reversed samples excluded.");
}
'''
with tempfile.TemporaryDirectory() as d:
    p = Path(d)
    (p/'test.c').write_text(prefix + tps + power + main)
    for opt in ['-O0','-O2']:
        subprocess.run(['gcc',opt,'-Wall','-Wextra','-Werror','-fsanitize=address,undefined','-fno-pie','-no-pie','-pthread',str(p/'test.c'),'-lm','-o',str(p/'test')], check=True)
        subprocess.run([str(p/'test')], env={**os.environ, 'ASAN_OPTIONS':'detect_leaks=0'}, check=True)
