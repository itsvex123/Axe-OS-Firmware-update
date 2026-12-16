#include <assert.h>
#include <stdbool.h>
#include <inttypes.h>
#include <stdio.h>
#include "fresh_work.h"
static int64_t clock_us, fast_retry_after;
static bool online;
static int resets, delays;
#define esp_timer_get_time() clock_us
#define wifi_is_connected() online
#define stratum_v2_reset_connection(x) resets++
#define stratum_v2_close_connection(x) delays++
static void fail(bool queued, int deadline, int retry_attempts) {
 struct {bool has_queued_work;} c={queued}, *conn=&c;
 struct {int deadline_us;} work_gate={deadline};
                // Repeated failures and unqualified peers keep normal backoff.
                const int64_t failed_at = esp_timer_get_time();
                if (conn->has_queued_work && !work_gate.deadline_us &&
                    retry_attempts == 1 && failed_at >= fast_retry_after && wifi_is_connected()) {
                    fast_retry_after = failed_at + INT64_C(60000000);
                    stratum_v2_reset_connection(GLOBAL_STATE);
                } else {
                    stratum_v2_close_connection(GLOBAL_STATE);
                }

}
#define ESP_LOGI(tag,...) printf(__VA_ARGS__)
int main(void){
 online=true; clock_us=100;
 fail(true,0,1); assert(resets==1);
 clock_us+=59999999; fail(true,0,1); assert(delays==1);
 clock_us++; fail(false,0,1); fail(true,1,1); fail(true,0,2);
 online=false; fail(true,0,1); assert(delays==5 && resets==1);
 online=true; fail(true,0,1); assert(resets==2);
 fresh_work_stats ack_stats[2]={0};
 for(int i=0;i<127;i++){
 int count=i%2?11:1;
 int64_t acknowledged_stamp=123, now=123+(count>1?1500000:40000);
                            // One observation per ACK, timed against its last sequence.
                            fresh_work_stats *a = &ack_stats[count > 1];
                            fresh_work_record(a, acknowledged_stamp, now);
                            if (a->count == 64) {
                                ESP_LOGI(TAG, "SV2 ACK %s n=64 p50<=%" PRIu64 "us p99<=%" PRIu64 "us max=%" PRIu64 "us",
                                         count > 1 ? "batch" : "single",
                                         fresh_work_percentile_upper_us(a, 50),
                                         fresh_work_percentile_upper_us(a, 99), a->max_us);
                                *a = (fresh_work_stats){0};
                            }

 }
 assert(!ack_stats[0].count && ack_stats[1].count==63 && ack_stats[1].max_us==1500000);
 return 0;
}
