#include <assert.h>
#include <setjmp.h>
#include <stdlib.h>
#include <stdio.h>
#include <string.h>
#include "share_sender.h"
#include "mining_target.h"
#include "global_state.h"
#include "work_queue.h"
#include "stratum_format.h"
#include "stratum_api.h"

#include "freertos/queue.h"

typedef struct mock_queue {unsigned cap,size,head,count;uint8_t *storage;} mock_queue;
static void (*run_sender)(void*);
static void *sender_arg;
static jmp_buf done;
static int sends, notified, order[64], bits[64], counts[64], relaxed, check_rollback;
static unsigned candidate_waits, error_logs;
static const char *last_error;
void test_log_error(const char *message) {error_logs++;last_error=message;}
static bool drain_on_wait;
static GlobalState state;
static bm_job job;
static task_result result;
static uint32_t active_generation=12;
static unsigned controls, v2_acquired, v2_released, v2_sent;
bool stratum_v1_transport_guard_seal_idle(stratum_v1_transport_guard_t*g){assert(g==&state.v1_transport_guard);return true;}
bool stratum_v1_transport_guard_interrupt_idle_work(stratum_v1_transport_guard_t*g,uint32_t generation){assert(g==&state.v2_transport_guard);return generation==active_generation;}
void *stratum_v1_transport_guard_acquire_session(stratum_v1_transport_guard_t*g,uint32_t s){(void)g;return s==12?(void*)1:NULL;}
void stratum_v1_transport_guard_interrupt(stratum_v1_transport_guard_t*g){(void)g;abort();}
int STRATUM_V1_control_reply(void*t,int id,bool version,bool(*priority)(void)){assert(t&&id==77&&version&&!priority());controls++;return 1;}
QueueHandle_t xQueueCreateStatic(unsigned count,unsigned size,uint8_t *storage,StaticQueue_t *control) {
 (void)control;mock_queue *q=calloc(1,sizeof *q);q->cap=count;q->size=size;q->storage=storage;return q;
}
BaseType_t xQueueSend(QueueHandle_t q,const void *item,TickType_t wait) {
 if(wait) {
  assert(wait==100 && q->cap==4 && q->count==q->cap);
  candidate_waits++;
  if(drain_on_wait) {drain_on_wait=false;if(!setjmp(done))run_sender(sender_arg);}
 }
 if(q->count==q->cap)return 0;
 memcpy(q->storage+((q->head+q->count)%q->cap)*q->size,item,q->size);q->count++;return pdTRUE;
}
BaseType_t xQueueReceive(QueueHandle_t q,void *item,TickType_t wait) {
 assert(wait==0);if(q->count==0)return 0;
 memcpy(item,q->storage+q->head*q->size,q->size);q->head=(q->head+1)%q->cap;q->count--;return pdTRUE;
}
unsigned uxQueueMessagesWaiting(QueueHandle_t q) {return q->count;}
void vTaskDelay(TickType_t ticks) {(void)ticks;abort();}
void vQueueDelete(QueueHandle_t q) {free(q);}
BaseType_t xTaskCreate(void (*fn)(void*),const char *name,unsigned stack,void *arg,unsigned priority,TaskHandle_t *handle) {
 (void)name;(void)stack;(void)priority;run_sender=fn;sender_arg=arg;*handle=(void *)0x1;return pdPASS;
}
void xTaskNotifyGive(TaskHandle_t handle) {assert(handle);notified++;}
uint32_t ulTaskNotifyTake(BaseType_t clear,TickType_t wait) {
 assert(clear);
 if(wait!=portMAX_DELAY){
  assert(wait==1 && relaxed==1);
  result.nonce=101; assert(share_sender_enqueue(&job,&result,true));
  relaxed++;
  return 1;
 }
 longjmp(done,1);
}
void *heap_caps_malloc(size_t size,int caps) {(void)caps;return malloc(size);}
bool esp_psram_is_initialized(void) {return true;}
void stratum_v1_transport_guard_lock(stratum_v1_transport_guard_t *g) {(void)g;}
void stratum_v1_transport_guard_unlock(stratum_v1_transport_guard_t *g) {(void)g;}
bool stratum_v1_transport_guard_matches_locked(stratum_v1_transport_guard_t *g,uint32_t generation) {(void)g;return generation==active_generation;}
void *stratum_v1_transport_guard_get_locked(stratum_v1_transport_guard_t *g) {(void)g;return (void *)0x1;}
esp_transport_handle_t stratum_v1_transport_guard_acquire(stratum_v1_transport_guard_t *g,uint32_t generation) {
 if(g==&state.v2_transport_guard && generation==active_generation) ++v2_acquired;
 return generation==active_generation?(void *)0x1:NULL;
}
void stratum_v1_transport_guard_release(stratum_v1_transport_guard_t *g) {if(g==&state.v2_transport_guard) ++v2_released;}
int64_t esp_timer_get_time(void) {return 10000000;}
int hex2bin(const char *hex,uint8_t *out,size_t len) {(void)hex;(void)out;return (int)len;}
int esp_transport_poll_write(void*t,int timeout) {
 assert(t&&timeout==0);
 if(relaxed==1) return 0;
 return 1;
}
void stratum_v1_transport_guard_interrupt_work(stratum_v1_transport_guard_t*g,uint32_t generation)
{(void)g;(void)generation;abort();}
int STRATUM_V1_submit_prepared(void *transport,int uid,bool opportunistic,
                               stratum_prepare_line_fn prepare,void *arg,uint64_t *sent) {
 (void)transport; (void)uid;
 if(check_rollback&&opportunistic) {
  check_rollback=0;
  result.nonce=102;assert(share_sender_enqueue(&job,&result,true));
 }
 const char *line=NULL;
 int ret=prepare(arg,&line);
 if(ret!=0)return ret;
 const char head[]="\"params\":[\"worker\",\"job\",\"0000000000000000\",\"00000000\",\"";
 const char *params=strstr(line,head);
 unsigned nonce, version; int used=0;
 assert(params&&sends<64);params+=strlen(head);
 assert(sscanf(params,"%8x%n",&nonce,&used)==1&&used==8&&params[8]=='"');
 order[sends]=nonce;
 counts[sends]=params[9]==','?6:5;
 if(counts[sends]==6) {
  assert(sscanf(params+9,",\"%8x\"%n",&version,&used)==1&&used==11);
  bits[sends]=version;params+=9+used;
 } else params+=9;
 assert(strcmp(params,"]}\n")==0);
 sends++;
 *sent=10000001;
 return 1;
}
int stratum_v2_submit_leased(GlobalState *state,esp_transport_handle_t transport,uint32_t generation,bool extended,uint32_t id,uint32_t nonce,uint32_t ntime,uint32_t version,const uint8_t *en2,uint8_t length,uint64_t *sent) {
 assert(transport==(void*)1 && generation==active_generation && id==42);
 assert(v2_acquired==v2_released+1 && nonce==300+v2_sent);
 (void)extended;(void)ntime;(void)version;(void)en2;(void)length;
 ++v2_sent;
 *sent=10000001;
 stratum_v1_transport_guard_release(&state->v2_transport_guard);
 return 0;
}
int main(void) {
 state.send_uid=16;
 state.v1_transport_guard.v1_submit_user="worker";
 state.v1_transport_guard.v1_version_rolling=true;
 atomic_store(&state.v1_transport_guard.v1_version_mask,0x1fffe000);
 job=(bm_job){.version=0x20002000,.version_mask=0x1fffe000,.work_kind=WORK_V1,.v1_version_rolling=true,.v1_connection_generation=12,.jobid="job",.extranonce2="0000000000000000"};
 result=(task_result){.rolled_version=0x20006000,.timestamp_us=9000000};
 assert(share_sender_start(&state));
 for(int i=0;i<16;i++){result.nonce=i;assert(share_sender_enqueue(&job,&result,false));}
 assert(!share_sender_enqueue(&job,&result,false));
 for(int i=0;i<4;i++){result.nonce=100+i;assert(share_sender_enqueue(&job,&result,true));}
 assert(!share_sender_enqueue(&job,&result,true));
 assert(sends==0 && notified==20 && candidate_waits==1);
 assert(error_logs==1 && strstr(last_error,"admission failed"));
 if(!setjmp(done))run_sender(sender_arg);
 assert(sends==20);
 for(int i=0;i<4;i++)assert(order[i]==100+i);
 for(int i=0;i<16;i++)assert(order[4+i]==i);

 // The new mask excludes a bit that remained unchanged from the job base.
 // Re-encode the queued result under the new mask; do not discard it.
 result.nonce=30; assert(share_sender_enqueue(&job,&result,false));
 atomic_store(&state.v1_transport_guard.v1_version_mask,0x4000);
 if(!setjmp(done))run_sender(sender_arg);
 assert(sends==21 && order[20]==30 && bits[20]==0x4000 && counts[20]==6);

 result.nonce=31; assert(share_sender_enqueue(&job,&result,false));
 atomic_store(&state.v1_transport_guard.v1_version_mask,0x2000);
 if(!setjmp(done))run_sender(sender_arg);
 assert(sends==21); // This header set a bit the new mask cannot represent.

 state.v1_transport_guard.v1_version_rolling=false;
 result.rolled_version=job.version;
 result.nonce=32; assert(share_sender_enqueue(&job,&result,false));
 if(!setjmp(done))run_sender(sender_arg);
 assert(sends==22&&order[21]==32&&counts[21]==5);
 state.v1_transport_guard.v1_version_rolling=true;
 atomic_store(&state.v1_transport_guard.v1_version_mask,0);
 result.nonce=33; assert(share_sender_enqueue(&job,&result,false));
 if(!setjmp(done))run_sender(sender_arg);
 assert(sends==23&&order[22]==33&&counts[22]==6&&!bits[22]);

 // Candidate arrives while an ordinary frame is waiting on a busy socket.
 result.nonce=34; assert(share_sender_enqueue(&job,&result,false));relaxed=1;
 if(!setjmp(done))run_sender(sender_arg);
 assert(sends==25&&order[23]==101&&order[24]==34);
 // Also check arrival inside the stream-writer reservation, after select().
 result.nonce=35;assert(share_sender_enqueue(&job,&result,false));check_rollback=1;
 if(!setjmp(done))run_sender(sender_arg);
 assert(sends==27&&order[25]==102&&order[26]==35);
 assert(share_sender_enqueue_control(12,77,true));assert(share_sender_enqueue_control(18,78,true));
 result.nonce=103;assert(share_sender_enqueue(&job,&result,true));
 assert(!share_sender_request_fresh_standard(&state,active_generation));
 assert(!share_sender_try_handoff(&state,false));
 if(!setjmp(done))run_sender(sender_arg);
 assert(controls==1&&order[27]==103);
 share_sender_classifying(true);assert(!share_sender_try_handoff(&state,false));share_sender_classifying(false);
 assert(!share_sender_request_fresh_standard(&state,active_generation-1));
 assert(share_sender_request_fresh_standard(&state,active_generation));
 assert(share_sender_try_handoff(&state,false));
 // With all normal slots full, feed the actual regtest genesis digest through the production comparator and sender.
 const uint8_t genesis[32]={0x6,0x22,0x6e,0x46,0x11,0x1a,0xb,0x59,0xca,0xaf,0x12,0x60,0x43,0xeb,0x5b,0xbf,0x28,0xc3,0x4f,0x3a,0x5e,0x33,0x2a,0x1f,0xc7,0xb2,0xb7,0x3c,0xf1,0x88,0x91,0xf};
 uint8_t target[32];assert(mining_target_from_compact(0x207fffff,target));
 for(int i=0;i<16;i++){result.nonce=200+i;assert(share_sender_enqueue(&job,&result,false));}
 result.nonce=2;assert(share_sender_enqueue(&job,&result,mining_hash_meets_target(genesis,target)));
 assert(!share_sender_try_handoff(&state,false));
 if(!setjmp(done))run_sender(sender_arg);
 assert(sends==45&&order[28]==2&&order[29]==200);
 // Simulate the consumer gaining CPU while the fifth candidate waits.
 // A second ordinary admission remains nonblocking even when exhausted.
 for(int i=0;i<4;i++){result.nonce=400+i;assert(share_sender_enqueue(&job,&result,true));}
 result.nonce=404;drain_on_wait=true;assert(share_sender_enqueue(&job,&result,true));
 assert(candidate_waits==2 && sends==49);
 if(!setjmp(done))run_sender(sender_arg);
 assert(sends==50);
 for(int i=0;i<5;i++)assert(order[45+i]==400+i);
 job.work_kind=WORK_V2_EXTENDED;job.jobid="42";job.v2_connection_generation=active_generation;
 result.nonce=301;assert(share_sender_enqueue(&job,&result,false));
 result.nonce=300;assert(share_sender_enqueue(&job,&result,true));
 if(!setjmp(done))run_sender(sender_arg);
 assert(v2_sent==2 && v2_acquired==2 && v2_released==2);
 // A retired generation may never be replayed on a successor connection.
 assert(share_sender_enqueue(&job,&result,true)); ++active_generation;
 if(!setjmp(done))run_sender(sender_arg);
 assert(v2_sent==2 && v2_acquired==2 && v2_released==2);
 assert(error_logs==2 && strstr(last_error,"original work generation retired"));
 // A complete stale ASIC snapshot may still yield a network-target hash.
 // Classify it, report the loss before admission, and do not send stale work.
 assert(mining_hash_meets_target(genesis,target));
 share_sender_note_retired_candidate();
 assert(error_logs==3 && strstr(last_error,"retired before admission"));
 assert(v2_sent==2 && v2_acquired==2 && v2_released==2);
 puts("PASS sender: priority under backpressure and before frame start, bounded queue, live BIP310 framing, no producer socket writes");
 return 0;
}
