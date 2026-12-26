// Ported unchanged test logic from qa/audit10-timing-stress commit 81f5a02cacb8a05e59849944201b030438d0ec28.
#include "gamma_schedule.h"
#include "stratum_work_gate.h"
#include "sensor_health.h"
#include <assert.h>
#include <stdio.h>
int main(void){
for(int f=300;f<=900;f+=5){
 unsigned last=0;
 for(int n=0;n<=16;n++){
 unsigned ms=gamma601_job_timeout_ms(f,((1u<<n)-1)<<13,300000);
 assert(ms>=last && ms>=1 && ms<=300000);last=ms;
 }
 for(unsigned i=0;i<65536;i++){
 unsigned ms=gamma601_job_timeout_ms(f,i<<13,200);
 assert(ms>=1&&ms<=200);
 }
}
for(int i=0;i<100000;i++){
 int64_t t=100000000000LL+i;
 int64_t next=0;
 assert(stratum_fast_retry(1,1,1,t,&next));
 assert(!stratum_fast_retry(1,1,1,t+59999999,&next));
 assert(!stratum_fast_retry(1,2,1,t+60000000,&next));
 assert(!stratum_fast_retry(1,1,0,t+60000000,&next));
 assert(stratum_fast_retry(1,1,1,t+60000000,&next));
 sensor_health h={0}; assert(!sensor_health_update(&h,1,0,t));
 assert(!sensor_health_update(&h,1,0,t+1999999));
 assert(sensor_health_update(&h,1,0,t+2000000));
 assert(!sensor_health_update(&h,1,1,t+2000001));
 assert(!thermal_cooling_sample_safe(1,NAN,1,30,80,60));
 assert(!thermal_cooling_sample_safe(1,50,1,INFINITY,80,60));
}
puts("PASS 7929856 masks/clocks and 100000 retry + sensor sequences");
}
