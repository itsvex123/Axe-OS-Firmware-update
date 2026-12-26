"""Extract actual serial init/baud implementations and fault-inject UART calls."""
from pathlib import Path
import subprocess, tempfile, os
root=Path(__file__).resolve().parents[2]
source=(root/'components/asic/serial.c').read_text()
init=source[source.index('esp_err_t SERIAL_init(void)'):source.index('bool SERIAL_is_initialized')]
baud=source[source.index('esp_err_t SERIAL_set_baud(int baud)'):source.index('int SERIAL_send')]
pre=r"""
#include <stdbool.h>
#include <assert.h>
#include <stddef.h>
#include <stdio.h>
typedef int esp_err_t;
typedef struct {int baud_rate,data_bits,parity,stop_bits,flow_ctrl,rx_flow_ctrl_thresh;} uart_config_t;
#define ESP_OK 0
#define UART_FREQ 115200
#define UART_DATA_8_BITS 0
#define UART_PARITY_DISABLE 0
#define UART_STOP_BITS_1 0
#define UART_HW_FLOWCTRL_DISABLE 0
#define UART_NUM_1 1
#define ECHO_TEST_TXD 17
#define ECHO_TEST_RXD 18
#define UART_PIN_NO_CHANGE -1
#define BUF_SIZE 1024
#define ESP_LOGI(...) ((void)0)
#define pdMS_TO_TICKS(x) (x)
static int fail,calls;
static int step(void){return ++calls==fail?-99:0;}
static int uart_param_config(int a,uart_config_t*c){assert(a==1&&c->baud_rate==UART_FREQ);return step();}
static int uart_set_pin(int a,int b,int c,int d,int e){(void)a;(void)b;(void)c;(void)d;(void)e;return step();}
static int uart_driver_install(int a,int b,int c,int d,void*e,int f){(void)a;(void)b;(void)c;(void)d;(void)e;(void)f;return step();}
static int uart_wait_tx_done(int a,int ms){assert(a==1&&ms==1000);return step();}
static int uart_set_baudrate(int a,int baud){assert(a==1&&baud==UART_FREQ);return step();}
"""
main=r"""
int main(void){
 for(fail=0;fail<=3;fail++){calls=0;assert(SERIAL_init()==(fail?-99:0));assert(calls==(fail?fail:3));}
 for(fail=0;fail<=2;fail++){calls=0;assert(SERIAL_set_baud(UART_FREQ)==(fail?-99:0));assert(calls==(fail?fail:2));}
 puts("PASS UART init/baud: all config, pin, install, drain and baud failures propagate and stop subsequent calls");
}
"""
with tempfile.TemporaryDirectory() as d:
 p=Path(d);(p/'test.c').write_text(pre+init+baud+main)
 subprocess.run(['gcc',os.environ.get('HOST_TEST_OPT','-O0'),'-std=gnu11','-Wall','-Wextra','-Werror','-fsanitize=address,undefined',str(p/'test.c'),'-o',str(p/'test')],check=True)
 subprocess.run([str(p/'test')],check=True,env={**os.environ,'ASAN_OPTIONS':'detect_leaks=0'})
