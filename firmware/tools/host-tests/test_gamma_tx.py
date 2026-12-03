"""Compile the production BM1370 packet writer and slot-handling code with a failing UART."""
from pathlib import Path
import os, subprocess, tempfile
r=Path(__file__).resolve().parents[2]
s=(r/'components/asic/bm1370.c').read_text()
writer=s[s.index('static bool _send_BM1370(',s.index('/// @brief')):s.index('static void _send_chain_inactive')]
job=s[s.index('static uint8_t id = 0;'):s.index('task_result * BM1370_process_work')]
hdr=(r/'components/asic/include/bm1370.h').read_text()
packed=hdr[hdr.index('typedef struct __attribute__'):hdr.index('uint8_t BM1370_init')]
prefix=r'''
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>
#include <stdlib.h>
#include <stdio.h>
#include <pthread.h>
#include "crc.h"
#define ESP_LOGE(...) ((void)0)
#define BM1370_DEBUG_JOBS 0
#define BM1370_DEBUG_WORK false
#define TYPE_JOB 0x20
#define GROUP_SINGLE 0
#define CMD_WRITE 1
typedef enum {JOB_PACKET,CMD_PACKET}packet_type_t;
typedef struct {uint8_t merkle_root[32],prev_block_hash[32];uint32_t starting_nonce,target,ntime,version;}bm_job;
typedef struct{struct {bm_job *active_jobs[128];}ASIC_TASK_MODULE;int valid_jobs[128];pthread_mutex_t valid_jobs_lock;}GlobalState;
static int return_bytes, last_len, frees;
static int SERIAL_send(uint8_t *p,int len,bool debug){
    assert(!debug && p[0]==0x55 && p[1]==0xaa);last_len=len;
    if(p[2]&TYPE_JOB){uint16_t crc=crc16_false(p+2,len-4);assert(p[len-2]==crc/256&&p[len-1]==crc%256);}
    return return_bytes;
}
static void free_bm_job(bm_job*j){free(j);frees++;}
'''
cases=r'''
int main(void){
 GlobalState g={.valid_jobs_lock=PTHREAD_MUTEX_INITIALIZER};
 for(int i=0;i<80;i++){
     bm_job*j=calloc(1,sizeof(*j));assert(j);return_bytes=i%4==0?-1:i%4==1?0:i%4==2?17:(int)sizeof(BM1370_job)+6;
     bool ok=BM1370_send_work(&g,j);assert(ok==(i%4==3));
     assert(last_len==sizeof(BM1370_job)+6&&g.valid_jobs[id]==ok&&g.ASIC_TASK_MODULE.active_jobs[id]==j);
 }
 for(int i=0;i<128;i++)if(g.ASIC_TASK_MODULE.active_jobs[i])free_bm_job(g.ASIC_TASK_MODULE.active_jobs[i]);
 assert(frees==80);puts("PASS Gamma TX: complete/short/zero/negative writes, packet CRC, slot validity and ownership across 80 sends");
}
'''
with tempfile.TemporaryDirectory() as d:
 p=Path(d);(p/'test.c').write_text(prefix+packed+writer+job+cases)
 subprocess.run(['gcc',os.environ.get('HOST_TEST_OPT','-O0'),'-std=gnu11','-Wall','-Wextra','-Werror','-fsanitize=address,undefined','-pthread','-Icomponents/asic/include',str(p/'test.c'),'components/asic/crc.c','-o',str(p/'test')],cwd=r,check=True)
 subprocess.run([str(p/'test')],check=True)
