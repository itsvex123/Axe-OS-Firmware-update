#include "stratum_reader.h"
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
static size_t bytes_moved;
void *__real_memmove(void *,const void *,size_t);
void *__wrap_memmove(void *to,const void *from,size_t n) {bytes_moved+=n;return __real_memmove(to,from,n);}
static int64_t now;
static const char *input;
static size_t left;
static int chunk_size, quiet, error_code, trickle;
static unsigned calls, allocation_count, fail_allocation;
void *__real_malloc(size_t);
void *__real_realloc(void *,size_t);
void *__wrap_malloc(size_t n) { if(fail_allocation && ++allocation_count==fail_allocation)return NULL;return __real_malloc(n); }
void *__wrap_realloc(void *p,size_t n) { if(fail_allocation && ++allocation_count==fail_allocation)return NULL;return __real_realloc(p,n); }
int64_t esp_timer_get_time(void) { return now; }
int esp_transport_read(esp_transport_handle_t h,char *out,int cap,int timeout) {
    (void)h; calls++;
    assert(timeout>0 && timeout<=5000);
    if(error_code)return error_code;
    if(quiet>0){quiet--;now+=(int64_t)timeout*1000;return 0;}
    if(trickle) {out[0]='x';now+=(int64_t)timeout*1000;return 1;}
    if(!left){now+=(int64_t)timeout*1000;return 0;}
    size_t n=left;if(n>(size_t)cap)n=cap;if(chunk_size>0&&n>(size_t)chunk_size)n=chunk_size;
    memcpy(out,input,n);input+=n;left-=n;return n;
}
static void setup(const char *s,size_t n) {input=s;left=n;now=0;chunk_size=0;quiet=0;error_code=0;trickle=0;calls=0;}
static void expect(stratum_reader *r,const char *value) {char *s=stratum_reader_next(r,(void*)1);assert(s&&strcmp(s,value)==0);free(s);}
int main(void) {
 stratum_reader r={0};setup("first\nsecond\npartial",20);expect(&r,"first");unsigned old=calls;expect(&r,"second");assert(calls==old);
 assert(!stratum_reader_next(&r,(void*)1));assert(now==180000000&&r.data==NULL&&r.used==0);
 setup("fragmented\n",11);chunk_size=1;expect(&r,"fragmented");stratum_reader_reset(&r);
 setup("ok\n",3);quiet=3;expect(&r,"ok");assert(now==15000000);stratum_reader_reset(&r);
 setup(NULL,0);assert(!stratum_reader_next(&r,(void*)1));assert(calls==36&&now==180000000);
 setup(NULL,0);trickle=1;assert(!stratum_reader_next(&r,(void*)1));assert(calls==36&&r.data==NULL);
 setup("first\nsecond\n",13);char *startup_line=stratum_reader_next_until(&r,(void*)1,30000000);
 assert(startup_line&&strcmp(startup_line,"first")==0);free(startup_line);
 now=30000000;assert(!stratum_reader_next_until(&r,(void*)1,30000000));
 assert(calls==1&&!r.data); // Even buffered control lines cannot extend startup.
 setup(NULL,0);assert(!stratum_reader_next_until(&r,(void*)1,12345000));
 assert(calls==3&&now==12345000);
 setup("a\0b\n",4);assert(!stratum_reader_next(&r,(void*)1));assert(r.data==NULL);
 setup(NULL,0);error_code=-1;assert(!stratum_reader_next(&r,(void*)1));
 char *large=malloc(STRATUM_LINE_LIMIT+1);assert(large);memset(large,'x',STRATUM_LINE_LIMIT+1);
 setup(large,STRATUM_LINE_LIMIT+1);assert(!stratum_reader_next(&r,(void*)1));assert(left==1&&r.data==NULL);
 large[STRATUM_LINE_LIMIT-1]='\n';setup(large,STRATUM_LINE_LIMIT);char *line=stratum_reader_next(&r,(void*)1);assert(line&&strlen(line)==STRATUM_LINE_LIMIT-1);free(line);free(large);stratum_reader_reset(&r);
 // Exactly 1 KiB of SV1 replies in one network read, including their newlines.
 char burst[1024];const char ack[]="{\"id\":16,\"result\":true,\"x\":\"0\"}"; // 31 bytes before newline
 assert(sizeof(ack)==32);
 for(size_t i=0;i<sizeof(burst);i+=32){memcpy(burst+i,ack,31);burst[i+31]='\n';}
 setup(burst,sizeof(burst));bytes_moved=0;
 for(unsigned i=0;i<32;i++) expect(&r,ack);
 printf("SV1 burst: 32 replies / %u network read(s) / %zu bytes moved to compact tails\n",calls,bytes_moved);
 assert(calls==1);
#ifndef MEASURE_BASELINE
 assert(bytes_moved==0);
#endif
 stratum_reader_reset(&r);
 // The long line begins at the end of a batch and crosses a buffer growth.
 char mixed[2060];memset(mixed,'z',sizeof(mixed));
 mixed[0]='x';mixed[1]='\n';mixed[2056]='\n';mixed[2057]='y';mixed[2058]='\n';
 setup(mixed,2059);expect(&r,"x");line=stratum_reader_next(&r,(void*)1);
 assert(line&&strlen(line)==2054&&strspn(line,"z")==2054);free(line);expect(&r,"y");stratum_reader_reset(&r);
 setup("fresh\n",6);expect(&r,"fresh");stratum_reader_reset(&r);stratum_reader_reset(&r);
 for(unsigned failure=1;failure<=2;failure++) {setup("ok\n",3);allocation_count=0;fail_allocation=failure;assert(!stratum_reader_next(&r,(void*)1));assert(r.data==NULL&&r.used==0);fail_allocation=0;}
 puts("PASS: V1 fragmented/coalesced lines, short silence, hard deadline, slow trickle, NUL, error, 64 KiB boundary, allocation failures, clean reconnect");
}
