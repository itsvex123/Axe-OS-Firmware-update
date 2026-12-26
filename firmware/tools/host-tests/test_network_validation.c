#include "dns_packet.h"
#include "http_validation.h"
#include <assert.h>
#include <stdio.h>
static uint32_t address(const char *n, void *ctx) {(void)n;(void)ctx;return 0x0104a8c0;}
int main(void) {
    uint8_t request[256] = {1,2,1,0,0,2};
    uint8_t q[]={1,'a',0,0,1,0,1,1,'b',0,0,1,0,1};
    memcpy(request+12,q,sizeof(q));
    uint8_t reply[256];
    int len=captive_dns_reply(request,26,reply,sizeof reply,address,NULL);
    assert(len==58 && dns_read16(reply+6)==2);
    assert(dns_read16(reply+26)==0xc00c && dns_read16(reply+42)==0xc013);
    for(int i=0;i<26;i++) assert(captive_dns_reply(request,i,reply,sizeof reply,address,NULL)<0);
    request[12]=0xc0;assert(captive_dns_reply(request,26,reply,sizeof reply,address,NULL)<0);
    request[12]=1; request[23]=28; /* second query AAAA */
    assert(captive_dns_reply(request,26,reply,sizeof reply,address,NULL)==42);
    assert(dns_read16(reply+6)==1);
    request[23]=1;
    assert(captive_dns_reply(request,26,reply,42,address,NULL)==42 && dns_read16(reply+6)==1 && (reply[2]&2));
    assert(http_pool_index("/api/system/pools/0",5)==0);
    assert(http_pool_index("/api/system/pools/4",5)==4);
    const char *bad[]={"/api/system/pools/","/api/system/pools/foo","/api/system/pools/-1","/api/system/pools/5","/api/system/pools/99999999999","/api/system/pools/1abc","/api/system/pools/+1"};
    for(size_t i=0;i<sizeof bad/sizeof*bad;i++) assert(http_pool_index(bad[i],5)<0);
    assert(http_private_ipv4(0x0a000001)&&http_private_ipv4(0xac100001)&&http_private_ipv4(0xc0a80001));
    assert(!http_private_ipv4(0xac200001)&&!http_private_ipv4(0x08080808));
    assert(http_asic_frequency_valid(50.0)&&http_asic_frequency_valid(625.0)&&
           http_asic_frequency_valid(666.6667)&&http_asic_frequency_valid(800.0));
    assert(!http_asic_frequency_valid(49.99)&&!http_asic_frequency_valid(800.01)&&
           !http_asic_frequency_valid(NAN)&&!http_asic_frequency_valid(INFINITY));
    assert(http_asic_voltage_valid(700)&&http_asic_voltage_valid(1150)&&
           http_asic_voltage_valid(1200)&&http_asic_voltage_valid(1600));
    assert(!http_asic_voltage_valid(699.99)&&!http_asic_voltage_valid(1600.01)&&
           !http_asic_voltage_valid(1150.1)&&!http_asic_voltage_valid(NAN)&&
           !http_asic_voltage_valid(INFINITY));
    /* Deterministic varied packets; sanitizer checks parser bounds. */
    uint32_t seed=12345;
    for(unsigned i=0;i<50000;i++){
        for(size_t j=0;j<sizeof request;j++){seed=seed*1664525+1013904223;request[j]=seed>>24;}
        captive_dns_reply(request,seed%257,reply,sizeof reply,address,NULL);
    }
    puts("PASS bounded captive DNS multi-question/truncated/compressed/AAAA/capacity and 50000 varied packets; HTTP index and private IPv4 validation");
}
