from pathlib import Path
import runpy
r=Path(__file__).resolve().parents[2];t=Path(__file__).resolve().parent
f=runpy.run_path(str(t/'generate.py'))['function']
s=(r/'components/stratum/stratum_api.c').read_text()
prefix='''#include <assert.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <errno.h>
#include <inttypes.h>
#include <pthread.h>
#include <math.h>
#include "stratum_api.h"
#include "stratum_format.h"
#include "mining_target.h"
#include "work_queue.h"
#define BUFFER_SIZE 1024
#define TRANSPORT_TIMEOUT_MS 5000
static RequestTiming table[MAX_REQUEST_IDS], *request_timings=table;
static pthread_mutex_t timing_lock=PTHREAD_MUTEX_INITIALIZER;
static int writes, fail_write, immediate_reply, debug_calls;
static int64_t clock_us=1000;
static float inline_latency;
static char wire[1024];
static int64_t esp_timer_get_time(void){return clock_us;}
static void debug_stratum_tx(const char *s){(void)s;debug_calls++;}
int stratum_write_line(esp_transport_handle_t t,const char *s,int timeout){(void)t;assert(timeout==5000);writes++;strcpy(wire,s);if(immediate_reply)inline_latency=STRATUM_V1_get_response_time_ms(immediate_reply,clock_us+100);clock_us+=200;return fail_write?-1:(int)strlen(s);}
'''
body='\n'.join(f(s,n) for n in ['get_request_timing','STRATUM_V1_get_response_time_ms','stamp_tx','cancel_tx','STRATUM_V1_submit_formatted','STRATUM_V1_submit_share','STRATUM_V1_authorize'])
main='''static void *stress(void *arg){int id=(int)(intptr_t)arg;for(int i=0;i<100000;i++){stamp_tx(id,1000);assert(STRATUM_V1_get_response_time_ms(id,1200)>.19f);assert(STRATUM_V1_get_response_time_ms(id,1300)<0);}return NULL;}
int main(void){uint64_t sent=99;immediate_reply=7;assert(STRATUM_V1_submit_share((void*)1,7,"wallet","job","0100",0x12345678,0x12,1,&sent)>0);assert(inline_latency==.1f&&sent==1200);assert(STRATUM_V1_get_response_time_ms(7,1300)<0);assert(strstr(wire,"\\\"12345678\\\",\\\"00000012\\\",\\\"00000001\\\""));
 immediate_reply=0;fail_write=1;sent=99;assert(STRATUM_V1_submit_share((void*)1,8,"u","j","",0,0,0,&sent)<0&&sent==0);assert(STRATUM_V1_get_response_time_ms(8,2000)<0);
 stamp_tx(1,100);stamp_tx(1025,200);assert(STRATUM_V1_get_response_time_ms(1,250)<0);assert(STRATUM_V1_get_response_time_ms(1025,400)==.2f);stamp_tx(4,1000);assert(STRATUM_V1_get_response_time_ms(4,900)<0);assert(STRATUM_V1_get_response_time_ms(-1,0)<0);
 char big[1200];memset(big,'x',1199);big[1199]=0;int old=writes;sent=99;assert(STRATUM_V1_submit_share((void*)1,9,big,"j","",0,0,0,&sent)<0&&sent==0&&writes==old);
 fail_write=0;int prior_debug=debug_calls;assert(STRATUM_V1_authorize((void*)1,10,"u\\\"","p\\\\")>0&&debug_calls==prior_debug);
 pthread_t a,b;pthread_create(&a,NULL,stress,(void*)20);pthread_create(&b,NULL,stress,(void*)21);pthread_join(a,NULL);pthread_join(b,NULL);
 puts("PASS immediate reply before write returns, failed writes, modulo collisions, duplicate replies, oversized frames, private authorization, 200000 threaded tracking cycles");}
'''
(t/'timing.c').write_text(prefix+body+main)
(t/'binding.c').write_text('''#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include "stratum_api.h"
static int alloc_fail;
static char *copy_string(const char*s){if(alloc_fail)return NULL;size_t n=strlen(s)+1;char*p=malloc(n);memcpy(p,s,n);return p;}
#define strdup copy_string
'''+f(s,'STRATUM_V1_bind_notification')+'''int main(void){mining_notify n={0};char*x=strdup("abcd");assert(STRATUM_V1_bind_notification(&n,x,4,256,0x1fffe000));memset(x,0,4);free(x);assert(!strcmp(n.extranonce_snapshot,"abcd")&&n.pool_difficulty==256&&n.work_version_mask==0x1fffe000);alloc_fail=1;assert(!STRATUM_V1_bind_notification(&n,"ee",8,512,0));assert(!strcmp(n.extranonce_snapshot,"abcd")&&n.extranonce_2_len==4);alloc_fail=0;assert(!STRATUM_V1_bind_notification(&n,NULL,4,1,0));assert(!STRATUM_V1_bind_notification(&n,"",-1,1,0));assert(!STRATUM_V1_bind_notification(&n,"",33,1,0));assert(!STRATUM_V1_bind_notification(&n,"",4,NAN,0));assert(!STRATUM_V1_bind_notification(&n,"",4,0,0));for(int i=0;i<100000;i++)assert(STRATUM_V1_bind_notification(&n,"01",i%33,i+1,i));free(n.extranonce_snapshot);puts("PASS immutable extranonce/difficulty/mask ownership, transactional allocation failure, invalid widths/difficulties, 100000 replacement cycles");}''')
# Keep the exact baseline constructor as an independent differential reference.
old=(t/'reference_mining_v33.c').read_text()
(t/'legacy_constructor.c').write_text('#include <string.h>\n#include "mining.h"\n#include "stratum_api.h"\n#include "utils.h"\n'+f(old,'construct_bm_job').replace('construct_bm_job(','legacy_construct_bm_job(',1))
s=(r/'main/tasks/create_jobs_task.c').read_text()
prefix='''#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "mining.h"
#include "mining_target.h"
#include "work_queue.h"
#include "stratum_api.h"
#include "stratum_v1_transport.h"
#include "utils.h"
#define ESP_LOGE(...) ((void)0)
#define ESP_LOGW(...) ((void)0)
#define ESP_LOGD(...) ((void)0)
#define MAX_EXTRANONCE2_LEN 32
#define MAX_EXTRANONCE2_STR 65
#define BM1370 1
int crypto_call,crypto_fail,crypto_live;
typedef struct { bool ASIC_initalized; struct{bool is_active;}SELF_TEST_MODULE; struct {struct {struct{int id;}asic;}family;}DEVICE_CONFIG;stratum_v1_transport_guard_t v1_transport_guard;} GlobalState;
static int allocations,fail_allocation,sends;static bm_job *sent;
static void*job_malloc(size_t n){return ++allocations==fail_allocation?NULL:malloc(n);}
static char*job_strdup(const char*s){char*p=job_malloc(strlen(s)+1);if(p)strcpy(p,s);return p;}
static bool ASIC_send_work(GlobalState*g,bm_job*j){(void)g;sends++;sent=j;return true;}
int esp_transport_close(esp_transport_handle_t t){(void)t;return 0;}
int esp_transport_destroy(esp_transport_handle_t t){(void)t;return 0;}
int esp_transport_get_socket(esp_transport_handle_t t){(void)t;return -1;}
#define malloc job_malloc
#define strdup job_strdup
'''
body='\n'.join(f(s,n) for n in ['v1_work_matches','generate_work'])
main='''int main(void){GlobalState g={0};esp_transport_handle_t transport=NULL;stratum_v1_transport_guard_init(&g.v1_transport_guard,&transport);stratum_v1_transport_guard_lock(&g.v1_transport_guard);stratum_v1_transport_guard_publish_locked(&g.v1_transport_guard,(void*)1);uint32_t epoch=g.v1_transport_guard.generation;stratum_v1_transport_guard_unlock(&g.v1_transport_guard);mining_notify n={.extranonce_snapshot="ab",.extranonce_2_len=4,.pool_difficulty=512,.work_version_mask=0x1fffe000,.job_id="job1",.prev_block_hash="0000000000000000000000000000000000000000000000000000000000000000",.coinbase_1="01",.coinbase_2="cd",.version=0x20000000,.target=0x1d00ffff,.ntime=123};uint8_t target[32];assert(mining_target_from_difficulty(n.pool_difficulty,target));
 g.DEVICE_CONFIG.family.asic.id=BM1370;generate_work(&g,&n,0,epoch,target);assert(!crypto_call&&!allocations&&!sends);
 g.ASIC_initalized=true;generate_work(&g,&n,0,epoch,target);assert(sends==1&&sent&&sent->num_midstates==0&&sent->pool_diff==512&&sent->version_mask==n.work_version_mask&&sent->v1_connection_generation==epoch);uint8_t h[32],ordered[32];assert(calculate_coinbase_tx_hash("01","cd","ab","00000000",h));reverse_32bit_words(h,ordered);assert(!memcmp(sent->merkle_root,ordered,32));free_bm_job(sent);sent=NULL;
 for(int fail=1;fail<=3;fail++){allocations=0;fail_allocation=fail;generate_work(&g,&n,1,epoch,target);assert(sends==1);}fail_allocation=0;
 crypto_call=0;crypto_fail=1;generate_work(&g,&n,1,epoch,target);assert(sends==1&&!crypto_live);crypto_fail=0;
 stratum_v1_transport_guard_lock(&g.v1_transport_guard);stratum_v1_transport_guard_advance_work_locked(&g.v1_transport_guard);stratum_v1_transport_guard_unlock(&g.v1_transport_guard);generate_work(&g,&n,1,epoch,target);assert(sends==1);
 g.SELF_TEST_MODULE.is_active=true;generate_work(&g,&n,1,0,target);assert(sends==2&&sent);free_bm_job(sent);g.DEVICE_CONFIG.family.asic.id=2;generate_work(&g,&n,2,0,target);assert(sends==3&&sent->num_midstates==4);free_bm_job(sent);stratum_v1_transport_guard_retire(&g.v1_transport_guard);pthread_mutex_destroy(&g.v1_transport_guard.lock);
 puts("PASS actual V1 work generator: no hashing/allocation while paused, BM1370 header output, frozen pool parameters, all three allocation failures, crypto failure, stale epoch rejection, offline self-test and legacy midstate path");}
'''
(t/'job_generation.c').write_text(prefix+body+main)
