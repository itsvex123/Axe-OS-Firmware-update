#include "global_state.h"
#include <assert.h>
#include <math.h>
#include <setjmp.h>
#include <stdio.h>
#include <string.h>
#include <stdint.h>
void hashrate_monitor_task(void *);
static jmp_buf done;
static unsigned polls,active_polls,total_polls,allocations,fail_at;
static bool stay_initialized, lose_replies;
static GlobalState g;
static uint64_t time_us;
TickType_t xTaskGetTickCount(void) {return 0;}
int64_t esp_timer_get_time(void) {return time_us;}
void vTaskDelay(unsigned t) {(void)t;}
void vTaskDelete(void *t) {(void)t;longjmp(done,2);}
void vTaskDelayUntil(TickType_t *last,unsigned period) {
 *last+=period;time_us+=(uint64_t)period*1000;polls++;
 if(polls==total_polls)longjmp(done,1);
 g.ASIC_initalized=stay_initialized || polls<active_polls;
}
void *heap_caps_malloc(size_t n,uint32_t caps) {(void)caps;allocations++;return allocations==fail_at?NULL:malloc(n);}
bool esp_psram_is_initialized(void) {return false;}
void SYSTEM_noinit_update(SystemModule *s) {(void)s;}
float hashCounterToGhs(uint64_t us,uint32_t c){return (float)c/us;}
void ASIC_read_registers(GlobalState *s) {
 if(lose_replies && polls>=active_polls)return;
 s->HASHRATE_MONITOR_MODULE.total_measurement[0].time_us=s->HASHRATE_MONITOR_MODULE.error_measurement[0].time_us=time_us;
 s->HASHRATE_MONITOR_MODULE.total_measurement[0].interval_us=s->HASHRATE_MONITOR_MODULE.error_measurement[0].interval_us=1000000;
 s->HASHRATE_MONITOR_MODULE.total_measurement[0].hashrate=polls<active_polls?1000:0;
 s->HASHRATE_MONITOR_MODULE.error_measurement[0].hashrate=polls<active_polls?10:0;
 for(unsigned i=0;i<4;i++){
 s->HASHRATE_MONITOR_MODULE.domain_measurements[0][i].hashrate=polls<active_polls?250:0;
 s->HASHRATE_MONITOR_MODULE.domain_measurements[0][i].time_us=time_us;
 }
}
static void run(unsigned active,unsigned total,bool initialized,unsigned fail) {
 memset(&g,0,sizeof(g));g.DEVICE_CONFIG.family.asic_count=1;g.DEVICE_CONFIG.family.asic.id=BM1370;g.DEVICE_CONFIG.family.asic.hash_domains=4;
 g.POWER_MANAGEMENT_MODULE.actual_frequency=g.POWER_MANAGEMENT_MODULE.frequency_value=525;g.POWER_MANAGEMENT_MODULE.expected_hashrate=1000;
 polls=allocations=0;time_us=1000000;active_polls=active;total_polls=total;stay_initialized=initialized;fail_at=fail;g.ASIC_initalized=true;
 int reason=setjmp(done);if(!reason)hashrate_monitor_task(&g);
 if(fail){assert(reason==2&&!g.HASHRATE_MONITOR_MODULE.is_initialized);return;}
 assert(reason==1&&polls==total);
 if(total==60)assert(fabsf(g.SYSTEM_MODULE.hashrate_1m-500)<0.01f);
 else assert(g.SYSTEM_MODULE.hashrate_1m==0&&g.SYSTEM_MODULE.hashrate_10m==0&&g.SYSTEM_MODULE.hashrate_1h==0);
 assert(g.SYSTEM_MODULE.current_hashrate==0&&g.SYSTEM_MODULE.error_percentage==0);
 free(g.HASHRATE_MONITOR_MODULE.total_measurement);free(g.HASHRATE_MONITOR_MODULE.domain_measurements[0]);free(g.HASHRATE_MONITOR_MODULE.domain_measurements);free(g.HASHRATE_MONITOR_MODULE.error_measurement);pthread_mutex_destroy(&g.HASHRATE_MONITOR_MODULE.lock);
}
static void test_stale(void) {
 memset(&g,0,sizeof(g));g.DEVICE_CONFIG.family.asic_count=1;g.DEVICE_CONFIG.family.asic.id=BM1370;g.DEVICE_CONFIG.family.asic.hash_domains=4;
 g.POWER_MANAGEMENT_MODULE.actual_frequency=g.POWER_MANAGEMENT_MODULE.frequency_value=525;g.POWER_MANAGEMENT_MODULE.expected_hashrate=1000;
 polls=allocations=0;time_us=1000000;active_polls=30;total_polls=60;stay_initialized=true;fail_at=0;g.ASIC_initalized=true;lose_replies=true;
 int reason=setjmp(done);if(!reason)hashrate_monitor_task(&g);
 assert(reason==1&&polls==60);
 // Last valid sample at poll 29; poll 30 and 31 are within grace period.
 assert(fabsf(g.SYSTEM_MODULE.hashrate_1m-(32000.f/60))<0.01f);
 assert(g.SYSTEM_MODULE.current_hashrate==0&&isnan(g.SYSTEM_MODULE.error_percentage));
 // A single-domain device accidentally receiving a higher-domain register
 // cannot overwrite adjacent telemetry. Keep one allocated measurement.
 g.DEVICE_CONFIG.family.asic.hash_domains=1;
 measurement_t only={0};
 measurement_t *original=g.HASHRATE_MONITOR_MODULE.domain_measurements[0];
 g.HASHRATE_MONITOR_MODULE.domain_measurements[0]=&only;
 hashrate_monitor_register_read(&g,REGISTER_DOMAIN_3_COUNT,0,100,3000000);
 assert(!only.time_us);
 g.HASHRATE_MONITOR_MODULE.domain_measurements[0]=original;
 free(g.HASHRATE_MONITOR_MODULE.total_measurement);free(original);free(g.HASHRATE_MONITOR_MODULE.domain_measurements);free(g.HASHRATE_MONITOR_MODULE.error_measurement);pthread_mutex_destroy(&g.HASHRATE_MONITOR_MODULE.lock);
 lose_replies=false;
}
int main(void){
 measurement_t t={0},e={0};
 update_hash_counter(&t,UINT32_MAX-399,1000000); update_hash_counter(&e,10,1000500);
 assert(!hashrate_counters_paired(&t,&e,1001000));
 update_hash_counter(&t,600,1999900);update_hash_counter(&e,20,2000100);
 assert(hashrate_counters_paired(&t,&e,2000200)&&t.hashrate>0&&e.hashrate>0);
 update_hash_counter(&t,999999,2000000);assert(t.value==600);
 update_hash_counter(&t,1600,3000000);assert(!hashrate_counters_paired(&t,&e,3000100));
 update_hash_counter(&e,40,4000000);update_hash_counter(&t,2600,4000200);
 assert(!hashrate_counters_paired(&t,&e,4000300));
 update_hash_counter(&t,3600,5000100);update_hash_counter(&e,50,5000100);
 assert(hashrate_counters_paired(&t,&e,5000300)&&!hashrate_counters_paired(&t,&e,8000000));
 test_stale();run(30,60,false,0);run(30,60,true,0);run(3600,7200,false,0);for(unsigned i=1;i<=4;i++)run(30,60,false,i);puts("PASS: real monitor task includes pause/zero periods, one-hour decay, stale telemetry exclusion, invalid domain bounds and all four allocation failures");}
