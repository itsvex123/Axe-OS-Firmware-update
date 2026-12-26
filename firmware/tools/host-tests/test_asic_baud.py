"""Compile actual ASIC fast-UART command wrappers with injected write results."""
from pathlib import Path
import subprocess,tempfile,os
root=Path(__file__).resolve().parents[2]
def function(text, signature):
 start=text.index(signature); end=text.index('\n}',start)+2
 return text[start:end]
parts=[]
for m in ('1366','1368','1370','1397'):
 source=(root/f'components/asic/bm{m}.c').read_text()
 if m=='1366': parts.append(function(source,'static bool _send_simple('))
 parts.append(function(source,f'int BM{m}_set_max_baud('))
pre=r"""
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>
#include <stdio.h>
#define ESP_LOGI(...) ((void)0)
#define ESP_LOGE(...) ((void)0)
#define BM1366_SERIALTX_DEBUG false
#define BM1368_SERIALTX_DEBUG false
#define BM1370_SERIALTX_DEBUG false
#define BM1397_SERIALTX_DEBUG false
#define FAST_UART_CONFIGURATION 0x28
#define MISC_CONTROL 0x18
#define TYPE_CMD 0
#define GROUP_ALL 0
#define CMD_WRITE 0
static int bytes,calls;
static int SERIAL_send(uint8_t *buf,int n,bool d){(void)d;assert(n==11&&buf[0]==0x55&&buf[1]==0xaa);calls++;return bytes;}
#define SEND(n) static bool _send_BM##n(uint8_t head,uint8_t*buf,uint8_t len,bool d){(void)head;(void)d;assert(len==6&&buf[0]==0);calls++;return bytes==11;}
SEND(1368) SEND(1370) SEND(1397)
"""
main=r"""
int main(void){
 int (*fns[])(void)={BM1366_set_max_baud,BM1368_set_max_baud,BM1370_set_max_baud,BM1397_set_max_baud};
 for(unsigned i=0;i<sizeof fns/sizeof fns[0];i++){
   for(bytes=-1;bytes<=11;bytes++){calls=0;assert(fns[i]()==(bytes==11?(i==3?3125000:1000000):0));assert(calls==1);}
 }
 puts("PASS ASIC fast-UART commands: 52 injected writes across four chip variants, reject every short or failed frame");
}
"""
with tempfile.TemporaryDirectory() as d:
 p=Path(d);(p/'test.c').write_text(pre+'\n'.join(parts)+main)
 subprocess.run(['gcc',os.environ.get('HOST_TEST_OPT','-O0'),'-std=gnu11','-Wall','-Wextra','-Werror','-fsanitize=address,undefined',str(p/'test.c'),'-o',str(p/'test')],check=True)
 subprocess.run([str(p/'test')],check=True,env={**os.environ,'ASAN_OPTIONS':'detect_leaks=0'})
