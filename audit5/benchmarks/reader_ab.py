"""Run from a restored firmware Git checkout. Uses actual reader sources, no network or device."""
import os, pathlib, platform, subprocess, tempfile
P = pathlib.Path
base = 'fd26427173401e9d0e84b2a02738e98616dd215a'
new = '2655974b034a68d56d6ea6d06b3546bf22b653c0'
root=P(subprocess.check_output(['git','rev-parse','--show-toplevel'],text=True).strip())
def get(ref, path): return subprocess.check_output(['git','-C',root,'show',f'{ref}:{path}'],text=True)
wrap = r'''
#include "stratum_reader.h"
#include <assert.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
static stratum_reader r;
void ROUTINE(unsigned count, unsigned expected_len, unsigned char terminal) {
    for(unsigned i=0;i<count;i++) {
        char *s=stratum_reader_next(&r,(void*)1);
        assert(s && strlen(s)==expected_len && (unsigned char)s[expected_len-1]==terminal);
        free(s);
    }
}
'''
driver = r'''
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
void A(unsigned,unsigned,unsigned char); void B(unsigned,unsigned,unsigned char);
static const unsigned char *p;static size_t left;
int esp_transport_read(void *h,char *out,int max,int timeout) {
    (void)h;(void)timeout;assert(left);size_t n=left>(size_t)max?(size_t)max:left;
    memcpy(out,p,n);p+=n;left-=n;return n;
}
int64_t esp_timer_get_time(void){return 1;} // identical virtual transport clock
static uint64_t ns(void){struct timespec t;assert(!clock_gettime(CLOCK_MONOTONIC_RAW,&t));return (uint64_t)t.tv_sec*1000000000+t.tv_nsec;}
static int cmp(const void *x,const void *y){uint64_t a=*(const uint64_t*)x,b=*(const uint64_t*)y;return (a>b)-(a<b);}
#define N 24000
static uint64_t v[2][N];
static void scenario(const char *name,const unsigned char *data,size_t bytes,unsigned lines,unsigned len,unsigned char terminal) {
    for(unsigned k=0;k<N+1000;k++)for(unsigned j=0;j<2;j++) {
        unsigned f=j^(k&1); // alternate which reader goes first, warm both before recording
        p=data;left=bytes;
        uint64_t t=ns();(f?B:A)(lines,len,terminal);uint64_t elapsed=ns()-t;
        assert(!left);if(k>=1000)v[f][k-1000]=elapsed;
    }
    for(unsigned f=0;f<2;f++) {qsort(v[f],N,sizeof(uint64_t),cmp);
        printf("%s: Audit%u p50=%llu ns, p99=%llu ns per batch\n",name,4+f,
               (unsigned long long)v[f][N/2-1],(unsigned long long)v[f][N*99/100-1]);}
}
int main(void) {
    unsigned char ack[]="{\"id\":16,\"result\":true,\"x\":\"0\"}\n",burst[1024],line[512];
    assert(sizeof(ack)-1==32);for(unsigned i=0;i<32;i++)memcpy(burst+i*32,ack,32);
    memset(line,'b',sizeof(line));line[510]='}';line[511]='\n';
    scenario("one 512-byte line",line,sizeof(line),1,511,'}');
    scenario("32 replies in one 1024-byte read",burst,sizeof(burst),32,31,'}');
}
'''
if hasattr(os,'sched_getaffinity'):
    core=min(os.sched_getaffinity(0));os.sched_setaffinity(0,{core})
print(f"{platform.machine()} / {subprocess.check_output(['gcc','-dumpfullversion'],text=True).strip()}; 24000 paired trials per case, 1000 warmups; monotonic raw clock",flush=True)
with tempfile.TemporaryDirectory() as tmp:
    wd=P(tmp); (wd/'driver.c').write_text(driver)
    (wd/'esp_timer.h').write_text('#include <stdint.h>\nint64_t esp_timer_get_time(void);\n')
    (wd/'esp_transport.h').write_text('typedef void * esp_transport_handle_t;\nint esp_transport_read(void *,char *,int,int);\n')
    for opt in ('-O0','-O2'):
        objects=[]
        for name,ref in (('A',base),('B',new)):
            sub=wd/name;sub.mkdir(exist_ok=True)
            (sub/'stratum_reader.h').write_text(get(ref,'components/stratum/include/stratum_reader.h'))
            (sub/'reader.c').write_text(get(ref,'components/stratum/stratum_reader.c')+wrap)
            obj=str(sub/'reader.o');objects.append(obj)
            rename=['-D'+s+'='+s+name for s in ('stratum_reader_next','stratum_reader_next_until','stratum_reader_reset')]
            subprocess.run(['gcc',opt,'-std=gnu11','-Werror','-Wall','-Wextra','-I'+str(wd),'-DROUTINE='+name,*rename,'-c',str(sub/'reader.c'),'-o',obj],check=True)
        exe=wd/'ab';subprocess.run(['gcc',opt,'-std=gnu11','-Werror','-Wall','-Wextra',str(wd/'driver.c'),*objects,'-o',str(exe)],check=True)
        print(opt,flush=True);subprocess.run([exe],check=True)
