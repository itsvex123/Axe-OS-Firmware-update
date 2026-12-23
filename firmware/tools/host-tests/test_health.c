#include "mining_health.h"
#include <assert.h>
#include <math.h>
#include <stdio.h>

static mining_health_sample sample;
static mining_health_state state;
static mining_health_status tick(unsigned sec) {
    sample.total_time_us=(uint64_t)sec*1000000;
    for (unsigned i=0;i<4;i++) sample.domain_time_us[i]=(uint64_t)sec*1000000;
    return mining_health_update(&state,&sample,(uint64_t)sec*1000000);
}
int main(void) {
    sample.eligible=true; sample.expected_ghs=1200; sample.total_ghs=1200;
    for (unsigned i=0;i<4;i++) sample.domain_ghs[i]=300;
    assert(tick(1)==HEALTH_WARMUP);
    assert(tick(60)==HEALTH_WARMUP);
    assert(tick(61)==HEALTH_OK);
    sample.total_ghs=900; sample.domain_ghs[1]=0;
    assert(tick(62)==HEALTH_OK);
    assert(tick(121)==HEALTH_OK);
    assert(tick(122)==HEALTH_SILENT_DOMAIN);
    sample.domain_ghs[1]=300; sample.total_ghs=1200;
    assert(tick(123)==HEALTH_OK);
    sample.total_ghs=900; sample.domain_ghs[2]=0;
    assert(tick(124)==HEALTH_OK);
    sample.domain_time_us[2]=1000000;
    assert(mining_health_update(&state,&sample,125000000)==HEALTH_STALE);
    assert(tick(126)==HEALTH_OK); // stale measurement reset persistence
    assert(tick(185)==HEALTH_OK);
    assert(tick(186)==HEALTH_SILENT_DOMAIN);
    sample.eligible=false; assert(tick(187)==HEALTH_WARMUP);
    sample.eligible=true; assert(tick(188)==HEALTH_WARMUP);
    assert(tick(248)==HEALTH_OK);
    assert(tick(308)==HEALTH_SILENT_DOMAIN);
    // A rotating zero is not persistent failure of one domain.
    sample.domain_ghs[2]=300; sample.domain_ghs[3]=0;
    assert(tick(309)==HEALTH_OK);
    sample.domain_ghs[3]=NAN; assert(tick(310)==HEALTH_STALE);
    sample.domain_ghs[3]=300;
    sample.total_ghs=0; for(unsigned i=0;i<4;i++)sample.domain_ghs[i]=0;
    assert(tick(311)==HEALTH_OK);
    assert(tick(371)==HEALTH_NO_HASHING); // distinct from isolated domain failure
    sample.expected_ghs=NAN; assert(tick(372)==HEALTH_WARMUP);
    sample.expected_ghs=1200; sample.total_ghs=900;
    for(unsigned i=0;i<4;i++)sample.domain_ghs[i]=300;
    sample.domain_ghs[0]=0;
    assert(tick(373)==HEALTH_WARMUP);
    assert(tick(433)==HEALTH_OK);
    assert(tick(1)==HEALTH_WARMUP); // monotonic-clock rollback fails closed
    sample.total_ghs=970;
    for(unsigned i=0;i<4;i++)sample.domain_ghs[i]=300;
    sample.domain_ghs[0]=70;
    assert(tick(2)==HEALTH_WARMUP);
    assert(tick(62)==HEALTH_OK);
    assert(tick(122)==HEALTH_WEAK_DOMAIN);
    sample.total_time_us=110000000;
    assert(mining_health_update(&state,&sample,123000000)==HEALTH_STALE);
    sample.total_ghs=9000;assert(tick(123)==HEALTH_STALE);
    sample.total_ghs=970;sample.domain_ghs[0]=300; // total mismatch
    assert(tick(124)==HEALTH_STALE);
    puts("PASS: health warmup, persistence, stale/invalid telemetry, pause, recovery, rotating domains, clock rollback");
}
