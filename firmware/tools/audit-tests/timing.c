#include <assert.h>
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
static RequestTiming* get_request_timing(int request_id) {
    if (request_id < 0 || request_timings == NULL) return NULL;
    int index = request_id % MAX_REQUEST_IDS;
    return &request_timings[index];
}
float STRATUM_V1_get_response_time_ms(int request_id, int64_t receive_time_us)
{
    float response_time = -1.0f;
    pthread_mutex_lock(&timing_lock);
    RequestTiming *timing = get_request_timing(request_id);
    if (timing && timing->tracking && timing->request_id == request_id) {
        if (receive_time_us >= timing->timestamp_us) {
            response_time = (receive_time_us - timing->timestamp_us) / 1000.0f;
        }
        timing->tracking = false;
    }
    pthread_mutex_unlock(&timing_lock);
    return response_time;
}
static void stamp_tx(int request_id, uint64_t timestamp_us)
{
    pthread_mutex_lock(&timing_lock);
    RequestTiming *timing = get_request_timing(request_id);
    if (timing) {
        timing->timestamp_us = timestamp_us;
        timing->request_id = request_id;
        timing->tracking = true;
    }
    pthread_mutex_unlock(&timing_lock);
}
static void cancel_tx(int request_id)
{
    pthread_mutex_lock(&timing_lock);
    RequestTiming *timing = get_request_timing(request_id);
    if (timing && timing->request_id == request_id) timing->tracking = false;
    pthread_mutex_unlock(&timing_lock);
}
int STRATUM_V1_submit_formatted(esp_transport_handle_t transport, int send_uid, const char *submit_msg, uint64_t *out_sent_time_us)
{
    if (out_sent_time_us) *out_sent_time_us = 0;
    stamp_tx(send_uid, esp_timer_get_time());
    int ret = stratum_write_line(transport, submit_msg, TRANSPORT_TIMEOUT_MS);
    if (out_sent_time_us && ret > 0) *out_sent_time_us = esp_timer_get_time();
    debug_stratum_tx(submit_msg);
    if (ret <= 0) cancel_tx(send_uid);
    return ret;
}
int STRATUM_V1_submit_share(esp_transport_handle_t transport, int send_uid, const char * username, const char * job_id,
                            const char * extranonce_2, const uint32_t ntime,
                            const uint32_t nonce, const uint32_t version_bits, uint64_t *out_sent_time_us)
{
    char submit_msg[BUFFER_SIZE];
    char time_hex[9], nonce_hex[9], version_hex[9];
    if (out_sent_time_us) *out_sent_time_us = 0;
    snprintf(time_hex, sizeof(time_hex), "%08" PRIx32, ntime);
    snprintf(nonce_hex, sizeof(nonce_hex), "%08" PRIx32, nonce);
    snprintf(version_hex, sizeof(version_hex), "%08" PRIx32, version_bits);
    const char *params[] = {username, job_id, extranonce_2, time_hex, nonce_hex, version_hex};
    if (!stratum_format_request(submit_msg, sizeof(submit_msg), send_uid, "mining.submit", params, 6)) {
        errno = EMSGSIZE; return -1;
    }

    return STRATUM_V1_submit_formatted(transport, send_uid, submit_msg, out_sent_time_us);
}
int STRATUM_V1_authorize(esp_transport_handle_t transport, int send_uid, const char * username, const char * pass)
{
    char authorize_msg[BUFFER_SIZE];
    const char *params[] = {username, pass};
    if (!stratum_format_request(authorize_msg, sizeof(authorize_msg), send_uid, "mining.authorize", params, 2)) {
        errno = EMSGSIZE; return -1;
    }
    // Credentials must not enter the dashboard/debug log.

    return stratum_write_line(transport, authorize_msg, TRANSPORT_TIMEOUT_MS);
}static void *stress(void *arg){int id=(int)(intptr_t)arg;for(int i=0;i<100000;i++){stamp_tx(id,1000);assert(STRATUM_V1_get_response_time_ms(id,1200)>.19f);assert(STRATUM_V1_get_response_time_ms(id,1300)<0);}return NULL;}
int main(void){uint64_t sent=99;immediate_reply=7;assert(STRATUM_V1_submit_share((void*)1,7,"wallet","job","0100",0x12345678,0x12,1,&sent)>0);assert(inline_latency==.1f&&sent==1200);assert(STRATUM_V1_get_response_time_ms(7,1300)<0);assert(strstr(wire,"\"12345678\",\"00000012\",\"00000001\""));
 immediate_reply=0;fail_write=1;sent=99;assert(STRATUM_V1_submit_share((void*)1,8,"u","j","",0,0,0,&sent)<0&&sent==0);assert(STRATUM_V1_get_response_time_ms(8,2000)<0);
 stamp_tx(1,100);stamp_tx(1025,200);assert(STRATUM_V1_get_response_time_ms(1,250)<0);assert(STRATUM_V1_get_response_time_ms(1025,400)==.2f);stamp_tx(4,1000);assert(STRATUM_V1_get_response_time_ms(4,900)<0);assert(STRATUM_V1_get_response_time_ms(-1,0)<0);
 char big[1200];memset(big,'x',1199);big[1199]=0;int old=writes;sent=99;assert(STRATUM_V1_submit_share((void*)1,9,big,"j","",0,0,0,&sent)<0&&sent==0&&writes==old);
 fail_write=0;int prior_debug=debug_calls;assert(STRATUM_V1_authorize((void*)1,10,"u\"","p\\")>0&&debug_calls==prior_debug);
 pthread_t a,b;pthread_create(&a,NULL,stress,(void*)20);pthread_create(&b,NULL,stress,(void*)21);pthread_join(a,NULL);pthread_join(b,NULL);
 puts("PASS immediate reply before write returns, failed writes, modulo collisions, duplicate replies, oversized frames, private authorization, 200000 threaded tracking cycles");}
