"""Exercise cold/recovery ASIC retry baseline with injected partial PLL programming."""
from pathlib import Path
import os, subprocess, tempfile
root=Path(__file__).resolve().parents[2]
source=(root/'main/power/asic_init.c').read_text()
source='\n'.join(x for x in source.splitlines() if not x.startswith('#include') and 'static const char *TAG' not in x)
pre=r'''
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdatomic.h>
#include <string.h>
#include <stddef.h>
#define ESP_LOGI(...) ((void)0)
#define ESP_LOGW(...) ((void)0)
#define ESP_LOGE(...) ((void)0)
#define ESP_OK 0
#define UART_FREQ 115200
#define pdMS_TO_TICKS(x) (x)
typedef enum {ASIC_INIT_COLD_BOOT,ASIC_INIT_RECOVERY} asic_init_mode_t;
typedef struct {bool ASIC_initalized;struct{float actual_frequency;} POWER_MANAGEMENT_MODULE; struct{const char*asic_status;}SYSTEM_MODULE; struct{struct{struct{int init_retry_attempts;const char*name;}asic;}family;}DEVICE_CONFIG; atomic_uint asic_init_generation;} GlobalState;
static int attempts, resets, fail;
static int asic_reset(int low,int release){(void)low;(void)release;resets++;return 0;}
static bool SERIAL_is_initialized(void){return true;}
static int SERIAL_init(void){return 0;}
static int SERIAL_set_baud(int baud){(void)baud;return 0;}
static void SERIAL_clear_buffer(void){}
static void vTaskDelay(int delay){(void)delay;}
static void clear_asic_chain_error(void){}
static const char *get_asic_chain_error(void){return NULL;}
static uint8_t ASIC_init(GlobalState*g){assert(g->POWER_MANAGEMENT_MODULE.actual_frequency==50.0f);attempts++;g->POWER_MANAGEMENT_MODULE.actual_frequency=attempts==1?400.0f:625.0f;return attempts==1||fail?0:1;}
static int ASIC_set_max_baud(GlobalState*g){(void)g;return 1000000;}
static void hashrate_monitor_reset_measurements(GlobalState*g){(void)g;}
'''
main=r'''
int main(void){for(fail=0;fail<=1;fail++){GlobalState g={0};attempts=resets=0;g.POWER_MANAGEMENT_MODULE.actual_frequency=666.667f;g.DEVICE_CONFIG.family.asic.init_retry_attempts=2;assert(asic_initialize(&g,ASIC_INIT_RECOVERY,0)==(fail?0:1));assert(attempts==2&&resets==2&&g.ASIC_initalized==!fail);}puts("PASS ASIC retry resets frequency tracker on each hardware reset after partial ramp, including failed final retry");}
'''
with tempfile.TemporaryDirectory() as d:
 p=Path(d);(p/'test.c').write_text(pre+source+main)
 for opt in ['-O0','-O2']:
  subprocess.run(['gcc',opt,'-g','-std=gnu11','-Wall','-Wextra','-Werror','-Wno-unused-variable','-fsanitize=address,undefined','-no-pie',str(p/'test.c'),'-o',str(p/'test')],check=True)
  subprocess.run([str(p/'test')],check=True,env={**os.environ,'ASAN_OPTIONS':'detect_leaks=0'})
