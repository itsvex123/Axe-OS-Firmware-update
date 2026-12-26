from pathlib import Path
import subprocess, os, tempfile
root=Path(__file__).resolve().parents[2]
s=(root/'main/tasks/create_jobs_task.c').read_text();start=s.index('void create_jobs_task(');begin=s.index('{',start);depth=1;end=begin+1
while depth:
 depth += (s[end]=='{')-(s[end]=='}');end+=1
body=s[start:end]
prefix=r'''
#include <stdint.h>
#include <stdbool.h>
#include <stdatomic.h>
#include <stdlib.h>
#include <assert.h>
#include <setjmp.h>
#include <stdio.h>
#include <string.h>
#include "work_queue.h"
#include "fresh_work.h"
#include "sv2_protocol.h"
#define ESP_LOGI(...) ((void)0)
typedef struct {unsigned extranonce_2_len;uint32_t work_version_mask,connection_generation;char *extranonce_snapshot;double pool_difficulty;} mining_notify;
typedef struct {work_queue stratum_queue;bool ASIC_initalized,new_stratum_version_rolling_msg; atomic_uint_least32_t asic_init_generation;} GlobalState;
static jmp_buf done;static int ticks,sends,decodes,attempts,mode,target_conversions,mask_writes,fresh_requests;static GlobalState *active_state;static work_item item,item2;static mining_notify notify,notify2;static sv2_job_t job;static sv2_ext_job_t ext,ext2;static uint64_t last_en2;
static uint32_t last_mask;
static int expected_timeout;
static void work_item_free_stub(void*p){(void)p;}
#define work_item_free work_item_free_stub
static void *queue_stub(work_queue*q,int timeout,unsigned*skipped){(void)q;assert(timeout==expected_timeout);*skipped=0;
 if(ticks++==(mode>=5?6:4))longjmp(done,1);
 if((mode==10||mode==11) && ticks==4) atomic_store(&active_state->asic_init_generation, 1);
 return ticks==1?&item:(mode>=5&&mode<10&&ticks==3?&item2:NULL);}
#define queue_dequeue_newest_timeout queue_stub
static bool work_matches(GlobalState*g,work_item*i){(void)g;(void)i;return mode!=3;}
static int ASIC_get_asic_job_frequency_ms(GlobalState*g){(void)g;return expected_timeout=10;}
static int ASIC_get_asic_job_frequency_for_mask_ms(GlobalState*g,uint32_t mask){(void)g;assert(mask==last_mask);return expected_timeout=20+(mask!=0);}
static uint32_t v1_current_work_mask(GlobalState*g,mining_notify*n){(void)g;(void)n;return ticks<2?0x2000:0x6000;}
static bool ASIC_set_version_mask(GlobalState*g,uint32_t m){(void)g;last_mask=m;mask_writes++;return mode!=12||mask_writes!=1;}
static bool share_sender_request_fresh_standard(GlobalState*g,uint32_t generation){(void)g;(void)generation;return ++fresh_requests==2;}
static bool generate_work(GlobalState*g,mining_notify*n,uint64_t e,uint32_t c,const uint8_t t[32]){(void)g;(void)c;assert(t[0]==42 && n->work_version_mask==last_mask && last_mask==(ticks<2?0x2000:0x6000));
 if(mode==5 && sends){assert(e>last_en2);}last_en2=e;attempts++;sends++;return true;}
static bool generate_work_sv2_ext(GlobalState*g,sv2_ext_job_t*j,double d,uint64_t e){(void)g;assert(d==7);if(mode==8&&sends)assert(e>last_en2);if(mode==9&&j==&ext2&&sends==2)assert(e==0);last_en2=e;attempts++;sends++;return true;}
static bool generate_work_sv2(GlobalState*g,sv2_job_t*j,double d){(void)g;(void)j;(void)d;attempts++;if(attempts==1)return false;sends++;return true;}
static double hash_to_pdiff(const uint8_t*t){(void)t;target_conversions++;return 7;}
static bool mining_target_from_difficulty(double d,uint8_t t[32]){assert(d==8);target_conversions++;t[0]=42;return true;}
static int64_t esp_timer_get_time(void){assert(sends>0);return 10000;}
static void stratum_v1_decode_notification(GlobalState*g,void*n){(void)g;(void)n;assert(sends>0);decodes++;}
static void stratum_v2_decode_coinbase(GlobalState*g,void*j){(void)g;(void)j;assert(sends>0);decodes++;}
static bool mining_extranonce_advance(uint64_t*e,unsigned width){assert(width==2||width==8);if(mode>=6&&mode<8)return false;(*e)++;return true;}
'''
main=r'''
int main(void){
 for(mode=0;mode<13;mode++){
  ticks=sends=decodes=attempts=target_conversions=expected_timeout=0;last_en2=0;mask_writes=fresh_requests=0;GlobalState g={.ASIC_initalized=mode!=4};active_state=&g;notify.extranonce_2_len=mode>=5?8:2;
  notify.extranonce_snapshot="abcd";notify.pool_difficulty=8;notify2=notify;if(mode==7)notify2.extranonce_snapshot="beef";job.context.extranonce_size=2;
  ext.context.extranonce_size=2;ext.context.generation=42;ext.ntime=9;
  ext2=ext;ext2.job_id=99;ext2.context.target[0]=3;if(mode==9)ext2.ntime++;
  item=(work_item){.kind=(mode==1||(mode>=8&&mode<10))?WORK_V2_EXTENDED:(mode==2||mode==11)?WORK_V2_STANDARD:WORK_V1,.data=(mode==1||(mode>=8&&mode<10))?(void*)&ext:(mode==2||mode==11)?(void*)&job:(void*)&notify,.received_us=1};
  item2=(work_item){.kind=mode>=8?WORK_V2_EXTENDED:WORK_V1,.data=mode>=8?(void*)&ext2:(void*)&notify2,.received_us=1};
  if(!setjmp(done))create_jobs_task(&g);
  if(mode<2)assert(sends==4&&decodes==1&&target_conversions==1);
  else if(mode==2)assert(attempts==2&&sends==1&&decodes==0&&target_conversions==1);
  else if(mode==5)assert(sends==6&&decodes==2&&last_en2==5);
  else if(mode==6)assert(sends==1&&decodes==1);
  else if(mode==7)assert(sends==2&&decodes==2);
  else if(mode>=8&&mode<10)assert(sends==6&&decodes==2&&target_conversions==2&&last_en2==(mode==8?5:3));
  else if(mode==10)assert(sends==6&&last_en2==5&&mask_writes==3);
  else if(mode==11)assert(sends==1&&fresh_requests==2);
  else if(mode==12)assert(sends==5&&mask_writes==2);
  else assert(sends==0&&decodes==0);
 }
 puts("PASS dispatch: standard one-shot, stale/paused work, cached targets, applied-mask cadence, V1/V2 cursors, ASIC regeneration and failed mask-write gating");
}
'''
with tempfile.TemporaryDirectory() as d:
 p=Path(d);(p/'test.c').write_text(prefix+body+main)
 for opt in ['-O0','-O2']:
  subprocess.run(['gcc',opt,'-std=gnu11','-Wall','-Wextra','-Werror','-fsanitize=address,undefined','-I'+str(root/'main'),'-I'+str(root/'main/tasks'),'-I'+str(root/'components/stratum_v2/include'),'-I'+str(root/'components/stratum/include'),str(root/'components/stratum_v2/sv2_protocol.c'),str(p/'test.c'),'-o',str(p/'test')],check=True)
  subprocess.run([str(p/'test')],env={**os.environ,'ASAN_OPTIONS':'detect_leaks=0'},check=True)
