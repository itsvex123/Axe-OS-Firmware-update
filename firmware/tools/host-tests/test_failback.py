"""Compile the actual SV2 bootstrap/receive path against scripted pool replies."""
from pathlib import Path
import os
import subprocess
import tempfile

root = Path(__file__).resolve().parents[2]
source = (root / "main/tasks/stratum_v2_task.c").read_text()
start = source.index("#define MAX_RETRY_ATTEMPTS")
# Keep the firmware task except for the unrelated web dashboard decoder.
body = source[start:source.index("// Decode coinbase from extended job")] + source[
    source.index("// At most eight slots"):
]
prefix = r'''
#include <assert.h>
#include <inttypes.h>
#include "tasks/fresh_work.h"
#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include "work_queue.h"
#include "mining_target.h"
#include "stratum_work_gate.h"
#include "stratum_write.h"
#include "sv2_protocol.h"
#define BM1397 1
#define STRATUM_DEFAULT_VERSION_MASK 0x1fffe000u
#define DIFF_STRING_SIZE 10
#define MALLOC_CAP_SPIRAM 1
#define ESP_OK 0
#define ESP_ERR_TIMEOUT 1
#define ESP_ERR_INVALID_STATE 2
#define pdMS_TO_TICKS(x) (x)
#define portTICK_PERIOD_MS 1
#define pdTRUE 1
#define portMAX_DELAY 65535
#define eSetValueWithOverwrite 0
typedef int esp_err_t;
typedef void *TaskHandle_t, *esp_transport_handle_t;
typedef struct { unsigned send, recv; bool authenticated; } sv2_noise_ctx_t;
typedef struct { char *url, *user, *sv2_authority_pubkey; uint16_t port, sv2_channel_type; bool sv2_require_auth; } PoolConfig;
typedef struct { esp_transport_handle_t transport; uint32_t generation; bool locked; } guard_t;
typedef struct {
    sv2_conn_t *sv2_conn; sv2_noise_ctx_t *sv2_noise_ctx; guard_t v2_transport_guard;
    work_queue stratum_queue; uint32_t version_mask; double pool_difficulty;
    uint64_t network_nonce_diff; char network_diff_string[DIFF_STRING_SIZE];
    bool new_stratum_version_rolling_msg, new_set_mining_difficulty_msg, reset_extranonce2;
    struct { struct { struct { int id; const char *name; } asic; } family; } DEVICE_CONFIG;
    struct {
        PoolConfig pools[2]; bool is_using_fallback;
        uint16_t primary_pool_index, secondary_pool_index, shares_pending, response_share_batch;
        unsigned work_received; uint64_t shares_accepted; float response_time; char pool_connection_info[255];
    } SYSTEM_MODULE;
} GlobalState;
typedef struct { GlobalState *state; TaskHandle_t coordinator; bool use_fallback; } stratum_v2_probe_args_t;
typedef struct { char host_ip[48]; } stratum_connection_info_t;
typedef struct { uint16_t flags; uint8_t type, len; uint8_t buf[96]; } Frame;
static Frame frames[24];
static size_t frame_count, frame_pos;
static unsigned opens, closes, destroys, noise_frees, handshake_count, queue_clears, published;
static unsigned success, fail, exited, notified, activated, clock_starts, accepted, rejected;
static bool stop, live_wifi, clock_ready, handshake_ok, key_ok, notify_to_adopt, exhaust_sets_stop;
static int64_t ticks, time_per_frame, last_deadline;
static void (*receive_hook)(void);
static esp_transport_handle_t last_transport;
static sv2_noise_ctx_t *last_noise;
static unsigned final_credit_logs, final_credit_batches;
static uint64_t final_credit_sum;
static void quiet_log(const char *tag, const char *fmt, ...) {
    (void)tag;
    if (strncmp(fmt,"SV2 credited difficulty final",29)==0) {
        va_list ap;va_start(ap,fmt);
        (void)va_arg(ap,uint32_t);
        final_credit_batches=va_arg(ap,uint32_t);
        final_credit_sum=va_arg(ap,uint64_t);
        assert(!va_arg(ap,int));
        va_end(ap);
        ++final_credit_logs;
    }
}
#define ESP_LOGI quiet_log
#define ESP_LOGD quiet_log
#define ESP_LOGW quiet_log
#define ESP_LOGE quiet_log
static void *heap_caps_malloc(size_t n, int caps) {(void)caps;return malloc(n);}
static bool protocol_coordinator_v2_should_shutdown(void) {return stop;}
static bool wifi_is_connected(void) {return live_wifi;}
static uint64_t sv2_clock_now(void) {return clock_ready?1800000000:0;}
static int sv2_clock_start(void) {clock_starts++;return ESP_OK;}
static int64_t esp_timer_get_time(void) {return ticks;}
static void vTaskDelay(unsigned ms) {ticks+=ms*1000;}
static void vTaskDelete(void *t) {assert(!t);}
static void xTaskNotify(TaskHandle_t t, uint32_t decision, int action)
{ assert(t==(void*)9 && action==0);notified++;activated=decision; }
static int xTaskNotifyWait(uint32_t a, uint32_t b, uint32_t *decision, unsigned timeout)
{ assert(!a&&!b&&timeout==portMAX_DELAY);*decision=notify_to_adopt;return pdTRUE; }
static bool b58tobin(void *out, size_t *size, const char *s, size_t len)
{
    assert(s&&len==0&&*size==64); if (!key_ok) return false;
    memset(out,0,64);((uint8_t*)out)[26]=1;((uint8_t*)out)[28]=13;*size=38;return true;
}
static bool double_sha256_bin_checked(const void *b, size_t n, uint8_t *result)
{ assert(b&&n==34);memset(result,0,32);return true; }

static esp_transport_handle_t esp_transport_tcp_init(void)
{ opens++;last_transport=malloc(1);return last_transport;}
static esp_transport_handle_t stratum_socket_connect_pool(const char *url,uint16_t port,int ms,
     esp_transport_handle_t(*create)(void*),void*ctx,int *family)
{ assert(url&&port&&ms==5000); if(family)*family=AF_INET6; return create(ctx); }
int esp_transport_get_socket(esp_transport_handle_t t) { assert(t);return -1;}
int esp_transport_close(esp_transport_handle_t t) {assert(t);closes++;return 0;}
int esp_transport_destroy(esp_transport_handle_t t) {assert(t);destroys++;free(t);return 0;}
static sv2_noise_ctx_t *sv2_noise_create(void)
{last_noise=calloc(1,sizeof(*last_noise));return last_noise;}
static void sv2_noise_destroy(sv2_noise_ctx_t *n) {noise_frees++;free(n);}
static int sv2_noise_handshake(sv2_noise_ctx_t *n,esp_transport_handle_t t,const uint8_t *key)
{
    assert(n==last_noise&&t==last_transport);
    assert(!key||key[0]==13);n->authenticated=key!=NULL;handshake_count++;
    return handshake_ok?0:-1;
}
static int sv2_noise_send(sv2_noise_ctx_t *n,esp_transport_handle_t t,const uint8_t *frame,int len)
{
    assert(n==last_noise&&t==last_transport&&len>6);
    if (!n->send) assert(frame[2]==SV2_MSG_SETUP_CONNECTION);
    if (n->send==1) assert(frame[2]==SV2_MSG_OPEN_STANDARD_MINING_CHANNEL||
                          frame[2]==SV2_MSG_OPEN_EXTENDED_MINING_CHANNEL);
    n->send++;
    return 0;
}
static int sv2_noise_send_timed(sv2_noise_ctx_t *n,esp_transport_handle_t t,const uint8_t *frame,int len,int64_t *start)
{
    *start=esp_timer_get_time();
    return sv2_noise_send(n,t,frame,len);
}
static int sv2_noise_recv(sv2_noise_ctx_t *n,esp_transport_handle_t t,uint8_t *hdr,
                          uint8_t *buf,int cap,int *len,int64_t deadline)
{
    assert(n==last_noise&&t==last_transport&&cap==8192);
    if(receive_hook){ void(*fn)(void)=receive_hook;receive_hook=NULL;fn();}
    last_deadline=deadline;
    if (frame_pos==frame_count) {
        ticks=deadline?deadline:ticks+100;
        if (exhaust_sets_stop) stop=true;
        return -1;
    }
    ticks+=time_per_frame;
    if (deadline&&ticks>deadline) {if(exhaust_sets_stop)stop=true;return -1;}
    Frame *f=&frames[frame_pos++];
    sv2_encode_frame_header(hdr,f->flags,f->type,f->len);
    memcpy(buf,f->buf,f->len);*len=f->len;n->recv++;
    return 0;
}
static void stratum_v1_transport_guard_lock(guard_t*g) {assert(!g->locked);g->locked=true;}
static void stratum_v1_transport_guard_unlock(guard_t*g) {assert(g->locked);g->locked=false;}
static bool stratum_v1_transport_guard_matches_locked(guard_t*g,uint32_t generation)
{assert(g->locked);return g->transport&&g->generation==generation;}
static uint32_t stratum_v1_transport_guard_generation_locked(guard_t*g) {assert(g->locked);return g->generation;}
static uint32_t stratum_v1_transport_guard_advance_work_locked(guard_t*g) {assert(g->locked);return ++g->generation;}
static esp_transport_handle_t stratum_v1_transport_guard_acquire(guard_t*g,uint32_t generation)
{return g->generation==generation?g->transport:NULL;}
static void stratum_v1_transport_guard_interrupt(guard_t*g) {(void)g;}
static void stratum_v1_transport_guard_release(guard_t*g) {(void)g;}
static void stratum_v1_transport_guard_publish_locked(guard_t*g,esp_transport_handle_t t)
{assert(g->locked&&!g->transport);g->transport=t;g->generation++;published++;}
static void stratum_v1_transport_guard_retire(guard_t*g)
{if(g->transport){esp_transport_close(g->transport);esp_transport_destroy(g->transport);g->transport=NULL;}}
static void SYSTEM_clean_jobs_queue(GlobalState *g) {queue_clears++;queue_clear(&g->stratum_queue);}
static void SYSTEM_notify_new_ntime(GlobalState *g,uint32_t n) {(void)g;assert(n);}

static void SYSTEM_notify_rejected_share(GlobalState *g,const char *reason) {(void)g;assert(reason);rejected++;}
static void protocol_coordinator_notify_success(void) {success++;}
static void protocol_coordinator_notify_failure(void) {fail++;}
static void protocol_coordinator_v2_exited(void) {exited++;}
static double hash_to_pdiff(const uint8_t *target) {assert(target);return 123;}
static double networkDifficulty(uint32_t nbits) {assert(nbits);return 456;}
static void suffixString(uint64_t value,char*out,size_t size,int width)
{ assert(value&&out&&size&&!width); }
'''
cases = r'''
static void u32(uint8_t *p,uint32_t value)
{for (unsigned i=0;i<4;i++) p[i]=value>>(8*i);}
static Frame *frame(uint8_t type,uint16_t flags,uint8_t len)
{assert(frame_count<24);Frame*f=&frames[frame_count++];*f=(Frame){.type=type,.flags=flags,.len=len};return f;}
static void setup(bool ext,uint32_t id,unsigned en2)
{
    frame(SV2_MSG_SETUP_CONNECTION_SUCCESS,0,6)->buf[0]=2;
    Frame*f=frame(ext?SV2_MSG_OPEN_EXTENDED_MINING_CHANNEL_SUCCESS:SV2_MSG_OPEN_STANDARD_MINING_CHANNEL_SUCCESS,0,ext?48:45);
    u32(f->buf,id);u32(f->buf+4,11);f->buf[39]=1;
    if (ext) {f->buf[40]=en2;f->buf[42]=1;f->buf[43]=0xa5;u32(f->buf+44,12);}
    else u32(f->buf+41,12);
}
static void future(bool ext,uint32_t id,uint32_t channel)
{
    Frame*f=frame(ext?SV2_MSG_NEW_EXTENDED_MINING_JOB:SV2_MSG_NEW_MINING_JOB,SV2_CHANNEL_MSG_FLAG,ext?27:45);
    u32(f->buf,channel);u32(f->buf+4,id);u32(f->buf+9,0x20000000);
    if(ext){f->buf[13]=1;f->buf[15]=4;f->buf[17]=1;f->buf[21]=4;}
    else f->buf[13]=0xab;
}
static void activate_job(uint32_t ch,uint32_t job,uint32_t nbits)
{
    Frame*f=frame(SV2_MSG_SET_NEW_PREV_HASH,SV2_CHANNEL_MSG_FLAG,48);
    u32(f->buf,ch);u32(f->buf+4,job);f->buf[8]=0xde;
    u32(f->buf+40,1700000000);u32(f->buf+44,nbits);
}
static void init(GlobalState *g,bool ext)
{
    g->SYSTEM_MODULE.pools[0]=(PoolConfig){.url="primary.test",.port=3336,.user="miner",
        .sv2_channel_type=ext?SV2_CHANNEL_EXTENDED:SV2_CHANNEL_STANDARD,
        .sv2_authority_pubkey="configured",.sv2_require_auth=true};
    g->SYSTEM_MODULE.secondary_pool_index=1;
    g->SYSTEM_MODULE.is_using_fallback=true;
    g->v2_transport_guard.generation=90;
    queue_init(&g->stratum_queue);g->stratum_queue.free_fn=work_item_free;
    frame_count=frame_pos=opens=closes=destroys=noise_frees=handshake_count=published=queue_clears=0;
    success=fail=exited=clock_starts=notified=activated=accepted=rejected=0;
    stop=exhaust_sets_stop=notify_to_adopt=false;live_wifi=clock_ready=key_ok=handshake_ok=true;
    ticks=1;time_per_frame=100;last_deadline=0;receive_hook=NULL;
    final_credit_logs=final_credit_batches=0;final_credit_sum=0;
}
static void teardown(GlobalState *g)
{
    assert(opens==closes&&closes==destroys&&handshake_count==noise_frees);
    queue_clear(&g->stratum_queue);
    pthread_cond_destroy(&g->stratum_queue.not_empty);pthread_cond_destroy(&g->stratum_queue.not_full);
    pthread_mutex_destroy(&g->stratum_queue.lock);
}
static GlobalState *active_fixture;
static void seed_submits(void)
{
    GlobalState*g=active_fixture;assert(g->sv2_conn);
    // Job transition after polling but before reserving a sequence.
    uint32_t stale=g->v2_transport_guard.generation;
    esp_transport_handle_t lease=stratum_v1_transport_guard_acquire(&g->v2_transport_guard,stale);
    assert(lease);
    ++g->v2_transport_guard.generation;
    uint64_t sent=1;
    assert(stratum_v2_submit_leased(g,lease,stale,false,42,123,1700000000,0x20000000,NULL,0,&sent)==STRATUM_WRITE_DISCARDED && sent==0);
    assert(g->sv2_conn->sequence_number==0);
    for(unsigned i=0;i<11;i++)assert(stratum_v2_submit_leased(g,stratum_v1_transport_guard_acquire(&g->v2_transport_guard,g->v2_transport_guard.generation),g->v2_transport_guard.generation,
        false,42,i,1700000000,0x20000000,NULL,0,&sent)==0 && sent>0);
}
static void ack(unsigned seq,unsigned count,unsigned flags)
{
    Frame*f=frame(SV2_MSG_SUBMIT_SHARES_SUCCESS,flags,20);
    u32(f->buf,11);u32(f->buf+4,seq);u32(f->buf+8,count);u32(f->buf+12,count*140);
}
int main(void)
{
    int64_t next_fast=0;
    assert(!stratum_fast_retry(false,1,true,100,&next_fast));
    assert(!stratum_fast_retry(true,2,true,100,&next_fast));
    assert(!stratum_fast_retry(true,1,false,100,&next_fast));
    assert(stratum_fast_retry(true,1,true,100,&next_fast));
    assert(next_fast==60000100);
    assert(!stratum_fast_retry(true,1,true,60000099,&next_fast));
    assert(stratum_fast_retry(true,1,true,60000100,&next_fast));
    assert(!stratum_fast_retry(true,1,true,INT64_MAX,&next_fast));
    uint8_t credit_frame[21]={0};
    u32(credit_frame,11);u32(credit_frame+4,9);u32(credit_frame+8,10);
    for (unsigned i=0;i<8;i++) credit_frame[12+i]=(uint8_t)(i+1);
    uint32_t ch=0,seq=0,cnt=0;uint64_t credit=0;
    assert(sv2_parse_submit_shares_success_full(credit_frame,20,&ch,&seq,&cnt,&credit)==0);
    assert(ch==11 && seq==9 && cnt==10 && credit==UINT64_C(0x0807060504030201));
    assert(sv2_parse_submit_shares_success_full(credit_frame,19,&ch,&seq,&cnt,&credit)<0);
    assert(sv2_parse_submit_shares_success_full(credit_frame,21,&ch,&seq,&cnt,&credit)<0);
    sv2_conn_t tally={0};
    sv2_credit_batch(&tally,UINT64_MAX-2);sv2_credit_batch(&tally,5);
    assert(tally.credited_difficulty==UINT64_MAX && tally.credited_overflow && tally.credited_batches==2);
    ack_window w={0};
    for(unsigned i=0;i<128;i++) w.sample[(i*37)%128]=1000000+i*8000;
    assert(ack_rank(&w,64)==1504000 && ack_rank(&w,127)==2008000);
    w.sample[(127*37)%128]=UINT32_MAX;
    assert(ack_rank(&w,128)==UINT32_MAX);
    stratum_v2_submit_ids[0]=1024;
    stratum_v2_submit_time_us[0]=100;
    assert(!completed_at(1024));
    tx_elapsed[0]=21;
    assert(!completed_at(0) && completed_at(1024)==120);
    stratum_v2_error_seen[0]=true;
    assert(!completed_at(1024));
    for (unsigned i=0;i<4;i++) {
        stratum_v2_submit_ids[i]=i;
        stratum_v2_submit_time_us[i]=100+i;
        tx_elapsed[i]=11;
        stratum_v2_error_seen[i]=i==0 || i==2;
    }
    assert(oldest_success(0,3,2)==111 && !oldest_success(0,3,3));
    assert(!oldest_success(1,1025,2));
    for (unsigned ext=0;ext<2;ext++){
        GlobalState g={0};init(&g,ext);setup(ext,1,4);
        for(unsigned id=42;id<42+8*8;id+=8)future(ext,id,11);
        activate_job(12,42,0x1d00ffff);
        stratum_v2_prepared_t*p=stratum_v2_prepare(&g,false);assert(p&&p->work);
        assert(active_job_id_seen(p->conn,42));
        activate_job(12,42,0x1d00ffff); // replay cannot invalidate the working chip
        if(!ext){
            ack(9,10,SV2_CHANNEL_MSG_FLAG);ack(8,1,SV2_CHANNEL_MSG_FLAG);ack(9,10,SV2_CHANNEL_MSG_FLAG);
            ack(10,99,SV2_CHANNEL_MSG_FLAG);ack(10,1,0);
            for(unsigned i=0;i<2;i++){Frame*f=frame(SV2_MSG_SUBMIT_SHARES_ERROR,SV2_CHANNEL_MSG_FLAG,10);
                u32(f->buf,11);u32(f->buf+4,10);f->buf[8]=1;f->buf[9]='x';}
            active_fixture=&g;receive_hook=seed_submits;
        }
        activate_job(12,999,0x1d00ffff); // missing future job; control traffic alone is not recovery
        frame(99,0,0);
        exhaust_sets_stop=true;stratum_v2_run(&g,p);
        assert(last_deadline>0 && queue_clears==2 && g.SYSTEM_MODULE.work_received==1);
        if(!ext) {
            assert(g.SYSTEM_MODULE.shares_accepted==10 && rejected==1 && g.SYSTEM_MODULE.response_share_batch==10);
            assert(final_credit_logs==1 && final_credit_batches==1 && final_credit_sum==1400);
        } else assert(!final_credit_logs);
        teardown(&g);
    }
    for(unsigned invalid=0;invalid<2;invalid++) {
        GlobalState g={0};init(&g,false);setup(false,1,4);
        future(false,42,11);activate_job(12,42,0x1d00ffff);
        stratum_v2_prepared_t*p=stratum_v2_prepare(&g,false);assert(p&&p->work);
        if (invalid) activate_job(12,999,0x1d00ffff);
        for(unsigned i=0;i<12;i++)frame(99,0,0);
        time_per_frame=5000000;exhaust_sets_stop=true;
        stratum_v2_run(&g,p);
        assert(g.SYSTEM_MODULE.work_received==1);
        if(invalid)assert(last_deadline && frame_pos<frame_count);
        else assert(!last_deadline && frame_pos==frame_count);
        teardown(&g);
    }
    puts("PASS SV2: control traffic with valid work is allowed; control traffic after an unusable new tip expires at the original deadline");
    for(unsigned cfg=0;cfg<3;cfg++){
        bool permanent=false;char why[96];uint8_t buf[64]={0};
        const char *code=cfg==0?"invalid-user-identity":cfg==1?"server-busy":"invalid-user-identity";
        u32(buf,cfg==2?7:1);buf[4]=strlen(code);memcpy(buf+5,code,buf[4]);
        const char *r=channel_refusal(true,1,buf,5+buf[4],&permanent,why);
        assert(r&&permanent==(cfg==0));if(cfg!=2)assert(strstr(r,code));
    }
    puts("PASS SV2: all eight colliding future IDs, duplicate and unknown activations, passive deadline, batched/replayed/error ACKs, explicit versus transient refusals");
    for (unsigned mode=0;mode<12;mode++) {
        bool ext=mode==1||mode==8||mode==11;
        GlobalState g={0};init(&g,ext);
        if(mode==2) key_ok=false;
        if(mode==3) clock_ready=false;
        if(mode==4) handshake_ok=false;
        if(mode==6) time_per_frame=9000000;
        if(mode==9) live_wifi=false;
        setup(ext,mode==7?99:1,mode==8?1:4);
        future(ext,42,mode==5?55:11);
        if(mode==10) {Frame*f=frame(SV2_MSG_CLOSE_CHANNEL,SV2_CHANNEL_MSG_FLAG,5);u32(f->buf,11);}
        if(mode!=11) activate_job(12,42,mode==6?0:0x1d00ffff);
        stratum_v2_prepared_t *p=stratum_v2_prepare(&g,false);
        assert(!g.sv2_conn&&!g.sv2_noise_ctx&&!g.stratum_queue.count&&!queue_clears&&!published&&!success);
        assert(!g.pool_difficulty&&!g.network_nonce_diff&&!g.SYSTEM_MODULE.work_received);
        assert(g.v2_transport_guard.generation==90&&g.SYSTEM_MODULE.is_using_fallback);
        if (mode<2) {
            assert(p&&p->transport==last_transport&&p->noise==last_noise&&p->noise->authenticated);
            assert(p->work->kind==(ext?WORK_V2_EXTENDED:WORK_V2_STANDARD)&&p->conn->channel_id==11);
            assert(p->conn->prev_hash[0]==0xde&&p->conn->has_prev_hash);
            if(ext){
                sv2_ext_job_t*job=p->work->data;
                assert(job->context.extranonce_size==4&&job->context.extranonce_prefix[0]==0xa5);
            }
            assert(p->noise->send==2&&p->noise->recv==4);
            g.SYSTEM_MODULE.is_using_fallback=false;
            exhaust_sets_stop=true;
            stratum_v2_run(&g,p);
            assert(published==1&&success==1&&exited==1&&!fail&&opens==1&&handshake_count==1);
            assert(g.v2_transport_guard.generation==91&&g.SYSTEM_MODULE.work_received==1);
        } else {
            assert(!p);
            if(mode==3) assert(clock_starts==1&&!opens);
            if(mode==2||mode==9) assert(!opens);
            assert(!g.SYSTEM_MODULE.work_received);
        }
        teardown(&g);
    }

    for (unsigned adopt=0; adopt<2; adopt++) {
        GlobalState g={0};init(&g,false);
        setup(false,1,4);future(false,6,11);activate_job(11,6,0x1d00ffff);
        const stratum_v2_probe_args_t args={.state=&g,.coordinator=(void*)9};
        notify_to_adopt=adopt;exhaust_sets_stop=true;g.SYSTEM_MODULE.is_using_fallback=false;
        stratum_v2_probe_task((void*)&args);
        assert(notified==1&&activated==1&&published==adopt&&success==adopt&&handshake_count==1);
        teardown(&g);
    }
    puts("PASS production SV2 failback: authenticated Standard/Extended, same transport/Noise handoff, wrong channel/ID, timeout, close, rejection, cancellation");
}
'''
with tempfile.TemporaryDirectory() as tmp:
    path = Path(tmp) / "test.c"
    path.write_text(prefix + body + cases)
    for opt in ["-O0", "-O2"]:
        out = str(Path(tmp) / "failback")
        subprocess.run([
            "gcc", opt, "-std=gnu11", "-Wall", "-Wextra", "-Werror", "-g",
            "-fsanitize=address,undefined", "-pthread",
            "-Icomponents/stratum/include", "-Icomponents/stratum_v2/include",
            "-Itools/host-tests/stubs", "-Imain", str(path),
            "components/stratum_v2/sv2_protocol.c", "components/stratum/mining_target.c",
            "main/work_queue.c", "-lm", "-o", out
        ], check=True, cwd=root)
        subprocess.run([out], check=True, env={**os.environ, "ASAN_OPTIONS": "detect_leaks=0"})
