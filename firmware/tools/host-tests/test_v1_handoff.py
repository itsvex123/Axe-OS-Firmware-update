"""Run the production SV1 receiver, JSON parser and transport guard on a scripted byte stream."""
from pathlib import Path
import os
import subprocess
import tempfile

root = Path(__file__).resolve().parents[2]
cjson = Path(os.getenv("VEX_CJSON_DIR", root / "managed_components/espressif__cjson/cJSON"))
api = (root / "components/stratum/stratum_api.c").read_text()
task = (root / "main/tasks/stratum_v1_task.c").read_text()
parser = api[api.index("void STRATUM_V1_reset_message"):api.index("static void stamp_tx")]
parser += api[api.index("bool STRATUM_V1_bind_notification"):api.index("static void debug_stratum_tx")]
v1 = task[task.index("#define MAX_RETRY_ATTEMPTS"):task.index("void stratum_v1_decode_notification")]
v1 += task[task.index("typedef struct {\n    esp_transport_handle_t transport;"):]
prefix = r'''
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <limits.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include "cJSON.h"
#include "stratum_api.h"
#include "stratum_reader.h"
#include "stratum_v1_transport.h"
#include "stratum_work_gate.h"
#include "work_queue.h"
#include "mining_target.h"

static const char *TAG;
#define ESP_LOGI(tag,...) ((void)(tag))
#define ESP_LOGD(tag,...) ((void)(tag))
#define ESP_LOGW(tag,...) ((void)(tag))
#define ESP_LOGE(tag,...) ((void)(tag))
#define ESP_OK 0
#define STRATUM_DEFAULT_VERSION_MASK 0x1fffe000
#define pdMS_TO_TICKS(x) (x)
#define pdTRUE 1
#define portMAX_DELAY UINT32_MAX
#define eSetValueWithOverwrite 0
#define taskENTER_CRITICAL(x) ((void)(x))
#define taskEXIT_CRITICAL(x) ((void)(x))
typedef struct {char *url,*cert,*user,*pass; uint16_t port,tls,difficulty; bool extranonce_subscribe;} PoolConfig;
typedef struct {
    stratum_v1_transport_guard_t v1_transport_guard;
    work_queue stratum_queue;
    int send_uid,stratum_mux;
    uint32_t version_mask;
    double pool_difficulty;
    bool new_set_mining_difficulty_msg,new_stratum_version_rolling_msg,ASIC_initalized;
    struct {unsigned primary_pool_index,secondary_pool_index,work_received;float response_time;
            char pool_connection_info[80]; bool is_using_fallback;PoolConfig pools[2];} SYSTEM_MODULE;
    struct {struct {struct {char *name;} asic;} family;} DEVICE_CONFIG;
} GlobalState;
typedef struct {GlobalState *state; void *coordinator;bool use_fallback;} stratum_probe_args_t;
typedef struct {char host_ip[64];int addr_family;} stratum_connection_info_t;

static const char *wire;
static unsigned reads,logins,closes,destroys,flushes,timings,opened;
static int64_t now=1000000;
static esp_transport_handle_t mock=(void *)22;

static bool exercise_window,quitting;
static unsigned pongs,qualifications,exits;
static bool share_sender_enqueue_control(uint32_t session,int id,bool version){assert(session && id>=0);(void)version;if(exercise_window){pongs++; now+=4000000;}return true;}
static bool wifi_is_connected(void) {return true;}
static bool protocol_coordinator_v1_should_shutdown(void) {return quitting;}
static void protocol_coordinator_notify_success(void) {assert(exercise_window);qualifications++;}
static void protocol_coordinator_notify_failure(void) {abort();}
static void protocol_coordinator_v1_exited(void) {assert(exercise_window);exits++;}
static void vTaskDelay(unsigned t) {(void)t;abort();}
static void vTaskDelete(void *p) {(void)p;}
static void xTaskNotify(void *p,uint32_t val,int mode) {(void)p;(void)val;(void)mode;abort();}
static int xTaskNotifyWait(int a,int b,uint32_t*c,uint32_t d) {(void)a;(void)b;(void)c;(void)d;abort();}
static void SYSTEM_clean_jobs_queue(GlobalState*g) {flushes++;queue_clear(&g->stratum_queue);}
static void SYSTEM_notify_accepted_share(GlobalState*g) {(void)g;abort();}
static void SYSTEM_notify_rejected_share(GlobalState*g,char*s) {(void)g;(void)s;abort();}
static void SYSTEM_notify_new_ntime(GlobalState*g,uint32_t nt) {(void)g;assert(nt);}
static void esp_transport_ssl_set_common_name(void *t,const char *name){assert(t&&name);}
static esp_transport_handle_t stratum_socket_connect_pool(const char *url,uint16_t port,int ms,
     esp_transport_handle_t(*create)(void*),void*ctx,int *family)
{ assert(url&&port&&ms==5000); if(family)*family=AF_INET6; opened++;return create(ctx); }
int esp_transport_close(void*t){assert(t);closes++;if(exercise_window)quitting=true;return 0;}
int esp_transport_destroy(void*t){assert(t);destroys++;return 0;}
int esp_transport_get_socket(void*t){assert(t);return -1;}
int64_t esp_timer_get_time(void){return now++;}
int esp_transport_read(void*t,char*dest,int length,int timeout)
{
    assert(t==mock&&timeout>0&&length>0);
    reads++;
    if (!*wire) {now+=(int64_t)timeout*1000;return 0;}
    size_t count=strlen(wire);
    if(count>(size_t)length)count=length;
    memcpy(dest,wire,count);wire+=count;return (int)count;
}
esp_transport_handle_t STRATUM_V1_transport_init(tls_mode m,char *cert)
{(void)m;(void)cert;return mock;}
bool STRATUM_V1_reset_submit_timings(void) {timings++;return true;}
void STRATUM_V1_free_submit_timings(void) {}
int STRATUM_V1_configure_version_rolling(void*t,int id){assert(t==mock&&id==1);return ++logins;}
int STRATUM_V1_subscribe(void*t,int id,const char *m){assert(t==mock&&id==2&&m);return ++logins;}
int STRATUM_V1_authorize(void*t,int id,const char*u,const char*p){assert(t==mock&&id==3&&u&&p);return ++logins;}
int STRATUM_V1_suggest_difficulty(void*t,int id,uint32_t d){assert(t==mock&&id==4&&d==32);return ++logins;}
int STRATUM_V1_extranonce_subscribe(void*t,int id){assert(t==mock&&id==5);return ++logins;}
int STRATUM_V1_pong(void*t,int id){assert(t==mock&&id==9);return 1;}
int STRATUM_V1_send_version(void*t,int id){assert(t==mock&&id==9);return 1;}
float STRATUM_V1_get_response_time_ms(int id,int64_t r){(void)id;(void)r;return -1;}
static size_t hex2bin(const char *in,uint8_t *out,size_t n)
{for(size_t i=0;i<n;i++){char b[]={in[2*i],in[2*i+1],0};out[i]=strtoul(b,NULL,16);}return n;}
'''
cases = r'''
#define CONFIG "{\"id\":1,\"result\":{\"version-rolling\":true,\"version-rolling.mask\":\"1fffe000\"}}\n"
#define SUB "{\"id\":2,\"result\":[[],\"aabb\",4]}\n"
#define YES "{\"id\":3,\"result\":true}\n"
#define NO "{\"id\":3,\"result\":false}\n"
#define DIFF "{\"id\":null,\"method\":\"mining.set_difficulty\",\"params\":[64]}\n"
#define JOB "{\"id\":null,\"method\":\"mining.notify\",\"params\":[\"001\",\"0000000000000000000000000000000000000000000000000000000000000001\",\"aa\",\"bb\",[],\"20002000\",\"1d00ffff\",\"69000000\",true]}\n"
#define MASK "{\"id\":null,\"method\":\"mining.set_version_mask\",\"params\":[\"00004000\"]}\n"
#define EN "{\"id\":null,\"method\":\"mining.set_extranonce\",\"params\":[\"beef\",4]}\n"

#define PING "{\"id\":9,\"method\":\"mining.ping\",\"params\":[]}\n"
#define PINGS PING PING PING PING PING PING PING PING PING PING PING PING

int main(void)
{
    GlobalState state={0};
    state.DEVICE_CONFIG.family.asic.name="BM1370";
    const PoolConfig *pool=&state.SYSTEM_MODULE.pools[0];
    state.SYSTEM_MODULE.pools[0]=(PoolConfig){.url="local.test",.user="worker",.pass="x",.port=3333,.difficulty=32,.extranonce_subscribe=true};
    esp_transport_handle_t live=NULL;
    stratum_v1_transport_guard_init(&state.v1_transport_guard,&live);
    queue_init(&state.stratum_queue);state.stratum_queue.free_fn=work_item_free;
    stratum_v1_session_t s={0};

    wire=CONFIG SUB DIFF JOB NO;
    assert(!v1_prepare(&state,pool,&s)&&!live&&!flushes&&!timings);
    v1_session_close(&state,&s);
    wire=CONFIG SUB YES;
    assert(!v1_prepare(&state,pool,&s)&&!live&&!state.SYSTEM_MODULE.work_received);
    v1_session_close(&state,&s);
    wire=CONFIG SUB YES JOB EN JOB;
    assert(v1_prepare(&state,pool,&s)&&!live&&s.pending);
    v1_session_close(&state,&s); // coordinator cancellation owns the socket once
    assert(closes==3&&destroys==3);

    logins=reads=opened=0;
    wire=CONFIG SUB DIFF JOB YES MASK EN JOB;
    assert(v1_prepare(&state,pool,&s)&&!live&&s.reader.used>0);
    assert(logins==5&&reads==1&&opened==1);
    assert(v1_attach(&state,&s)&&live==mock&&state.send_uid==16&&timings==1);
    assert(v1_publish_pending(&state,&s));
    work_item *item=queue_dequeue_timeout(&state.stratum_queue,0);
    mining_notify *first=item->data;
    assert(first->pool_difficulty==64&&first->version_rolling&&
           first->work_version_mask==0x1fffe000&&!strcmp(first->extranonce_snapshot,"aabb"));
    uint32_t generation=first->connection_generation;
    work_item_free(item);
    assert(v1_read_message(&state,&s,0)&&state.version_mask==0x4000&&s.generation==generation);
    assert(v1_read_message(&state,&s,0)&&s.generation!=generation);
    assert(v1_read_message(&state,&s,0)&&v1_publish_pending(&state,&s));
    item=queue_dequeue_timeout(&state.stratum_queue,0);
    mining_notify *next=item->data;
    assert(next->work_version_mask==0x4000&&!strcmp(next->extranonce_snapshot,"beef"));
    work_item_free(item);
    assert(live==mock&&opened==1&&logins==5&&reads==1);
    v1_session_close(&state,&s);
    assert(!live&&closes==4&&destroys==4);
    state.ASIC_initalized=true;
    exercise_window=true;
    for(unsigned invalid=0; invalid<=1; invalid++) {
        quitting=false;pongs=qualifications=exits=0;
        wire=invalid ? CONFIG SUB YES JOB EN PINGS : CONFIG SUB YES JOB PINGS;
        v1_run(&state,pool,NULL);
        assert(!live&&qualifications==1&&exits==1);
        assert(pongs==(invalid?8:12));
    }
    puts("PASS V1: 4s control messages preserve valid work; after extranonce invalidation they cannot extend the 30s replacement deadline");
    puts("PASS V1 JSON stream: rejected and no-work probes, cancellation, same socket/TLS owner and buffered jobs, live mask and extranonce changes");
}
'''

with tempfile.TemporaryDirectory() as d:
    test = Path(d) / "handoff.c"
    test.write_text(prefix + parser + v1 + cases)
    for opt in ("-O0", "-O2"):
        exe = str(Path(d) / "handoff")
        subprocess.run(["gcc", opt, "-std=gnu11", "-Wall", "-Wextra", "-Werror",
                        "-fsanitize=address,undefined", "-pthread",
                        "-Itools/host-tests/stubs", "-Icomponents/stratum/include", "-Imain",
                        "-I" + str(cjson), str(test), str(cjson / "cJSON.c"),
                        "components/stratum/stratum_reader.c", "components/stratum/stratum_v1_transport.c",
                        "components/stratum/mining_target.c", "main/work_queue.c", "-lm", "-o", exe],
                       cwd=root, check=True)
        subprocess.run([exe], check=True, env={**os.environ, "ASAN_OPTIONS": "detect_leaks=0"})
