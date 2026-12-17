from pathlib import Path
import subprocess,tempfile,re,os
r=Path(__file__).resolve().parents[2]
def function(s,name):
 m=re.search(r'^\w[^\n]*\b'+name+r'\([^;]*?\)\s*\{',s,re.M);assert m,name
 i=s.index('{',m.start())+1;depth=1
 while depth:
  if s[i]=='{':depth+=1
  if s[i]=='}':depth-=1
  i+=1
 return s[m.start():i]
format_test=r'''
#include "stratum_format.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <limits.h>
#include <time.h>
static bool reference(char*out,size_t cap,int id,const char*u,const char*j,const char*e,uint32_t t,uint32_t n,bool rolling,uint32_t v){char a[9],b[9],c[9];snprintf(a,9,"%08x",t);snprintf(b,9,"%08x",n);snprintf(c,9,"%08x",v);const char*p[]={u,j,e,a,b,c};return stratum_format_request(out,cap,id,"mining.submit",p,rolling?6:5);}
static uint32_t seed=984353;
static uint32_t rnd(void){seed^=seed<<13;seed^=seed>>17;seed^=seed<<5;return seed;}
static uint64_t ns(void){struct timespec t;clock_gettime(CLOCK_MONOTONIC,&t);return (uint64_t)t.tv_sec*1000000000+t.tv_nsec;}
static int cmp(const void*a,const void*b){uint64_t x=*(const uint64_t*)a,y=*(const uint64_t*)b;return(x>y)-(x<y);}
int main(int argc,char**argv){(void)argv;char a[1024],b[1024],u[65],j[65],e[65];
 if(argc==1){for(int i=0;i<10000;i++){for(int k=0;k<64;k++){u[k]=1+rnd()%126;j[k]=1+rnd()%126;e[k]="0123456789abcdef"[rnd()%16];}u[rnd()%65]=j[rnd()%65]=e[rnd()%65]=0;u[64]=j[64]=e[64]=0;uint32_t t=rnd(),n=rnd(),v=rnd();int id=rnd()&INT_MAX;bool rolling=(i&1)!=0;if(i%3==0)v=0;assert(reference(a,1024,id,u,j,e,t,n,rolling,v));assert(stratum_format_submit(b,1024,id,u,j,e,t,n,rolling,v));assert(!strcmp(a,b));size_t need=strlen(a)+1,cap=i<1024?(size_t)i:rnd()%1025;memset(b,0x5a,sizeof b);bool ok=stratum_format_submit(b,cap,id,u,j,e,t,n,rolling,v);assert(ok==(cap>=need));if(!ok&&cap)assert(!b[0]);if(cap<1024)assert(b[cap]==0x5a);}
 assert(!stratum_format_submit(NULL,100,0,"u","j","",0,0,true,0));assert(!stratum_format_submit(b,1024,-1,"u","j","",0,0,true,0));assert(!stratum_format_submit(b,1024,1,NULL,"j","",0,0,true,0));puts("PASS 10000 legacy and BIP310 submit format reference vectors, escaping, truncation, invalid inputs");return 0;}
 uint64_t old[2000],fast[2000];volatile unsigned sink=0;const char*user="worker.bc1qexampleaddress",*job="6ac58b0a00003136",*en2="0000000000000027";
 for(int i=0;i<2000;i++)for(int pass=0;pass<2;pass++){bool newpath=(pass+(i&1))&1;uint64_t start=ns();for(int n=0;n<200;n++){bool ok=newpath?stratum_format_submit(b,1024,1000+n,user,job,en2,1800000000,n,true,0x62000):reference(b,1024,1000+n,user,job,en2,1800000000,n,true,0x62000);assert(ok);sink+=b[n%50];}(newpath?fast:old)[i]=(ns()-start)/200;}
 qsort(old,2000,sizeof *old,cmp);qsort(fast,2000,sizeof *fast,cmp);printf("HOST ONLY ns/submit: reference p50=%llu p99=%llu; specialized p50=%llu p99=%llu; sink=%u\n",(unsigned long long)old[1000],(unsigned long long)old[1980],(unsigned long long)fast[1000],(unsigned long long)fast[1980],sink);}
'''
s=(r/'components/stratum_v2/sv2_noise.c').read_text()
sv2_test=r'''
#include <assert.h>
#include <stdint.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include "sv2_certificate.h"
#define ESP_LOGE(...) ((void)0)
#define TRANSPORT_TIMEOUT_MS 5000
#define SV2_FRAME_HEADER_SIZE 6
typedef void* esp_transport_handle_t;
typedef struct{bool handshake_complete;uint8_t send_key[32],recv_key[32];uint64_t send_nonce,recv_nonce;}sv2_noise_ctx_t;
static int64_t now,step;
static int count,pos,script[20],calls,closes,allocations,crypto_fail,crypto_calls,wire_len,receive_length;
static uint8_t wire[70000];
static int64_t esp_timer_get_time(void){int64_t r=now;now+=step;return r;}
static int esp_transport_get_socket(void*t){(void)t;return 3;}
static int shut(int fd,int how){assert(fd==3&&how==SHUT_RDWR);closes++;return 0;}
#define shutdown shut
static int esp_transport_write(void*t,const char*b,int n,int ms){assert(t&&ms>0&&ms<=5000);calls++;int v=pos<count?script[pos++]:n;if(v>0&&v<=n){memcpy(wire+wire_len,b,v);wire_len+=v;}return v;}
static int esp_transport_read(void*t,char*b,int n,int ms){assert(t&&ms>0&&ms<=180000);calls++;int v=pos<count?script[pos++]:n;if(v>0&&v<=n)memset(b,0x42,v);return v;}
static void*alloc(size_t n){allocations++;return malloc(n);}
#define malloc alloc
static int noise_encrypt(const uint8_t*k,uint64_t nonce,const uint8_t*a,size_t alen,const uint8_t*p,size_t n,uint8_t*out){(void)k;(void)a;(void)alen;crypto_calls++;if(crypto_calls==crypto_fail)return -1;memcpy(out,p,n);memset(out+n,nonce,16);return 0;}
typedef struct{uint32_t msg_length;}sv2_frame_header_t;
static void sv2_parse_frame_header(const uint8_t*buf,sv2_frame_header_t*hdr){(void)buf;hdr->msg_length=receive_length;}
static int noise_decrypt(const uint8_t*k,uint64_t nonce,const uint8_t*a,size_t alen,const uint8_t*p,size_t n,uint8_t*out){(void)k;(void)nonce;(void)a;(void)alen;assert(n>=16);memcpy(out,p,n-16);return 0;}
#define RECV_TIMEOUT_MS 180000
'''+ '\n'.join(function(s,n) for n in ['noise_recv_until','noise_recv_exact','noise_send_all','sv2_noise_send_timed','sv2_noise_send','sv2_noise_recv'])+r'''
static void reset(void){count=pos=calls=closes=wire_len=allocations=crypto_calls=crypto_fail=0;now=step=0;}
int main(void){uint8_t data[1024];memset(data,0xa5,sizeof data);void*t=(void*)1;
 reset();count=3;script[0]=1;script[1]=2;script[2]=3;assert(!noise_send_all(t,data,10));assert(calls==4&&wire_len==10&&!memcmp(wire,data,10));
 for(int bad=-1;bad<=0;bad++){reset();count=2;script[0]=1;script[1]=bad;assert(noise_send_all(t,data,10)==-1);assert(closes==1&&wire_len==1);}
 reset();count=1;script[0]=11;assert(noise_send_all(t,data,10)==-1&&closes==1);
 reset();step=2600000;count=1;script[0]=1;assert(noise_send_all(t,data,10)==-1&&calls==1&&closes==1);
 reset();count=3;script[0]=1;script[1]=2;script[2]=3;assert(!noise_recv_exact(t,data,10,5000)&&calls==4);
 reset();step=2600000;count=1;script[0]=1;assert(noise_recv_exact(t,data,10,5000)==-1&&calls==1);
 reset();count=1;script[0]=11;assert(noise_recv_exact(t,data,10,5000)==-1);assert(noise_recv_exact(t,NULL,10,5000)==-1);assert(noise_send_all(NULL,data,10)==-1);
 for(int len=6;len<=63;len++){reset();sv2_noise_ctx_t c={.handshake_complete=true};assert(!sv2_noise_send(&c,t,data,len));assert(!allocations);assert(c.send_nonce==(len==6?1:2));assert(wire_len==len+(len==6?16:32));}
 for(int len=0;len<=112;len++){reset();receive_length=len;sv2_noise_ctx_t rc={.handshake_complete=true};uint8_t hdr[6],out[8192];int got=-1;assert(!sv2_noise_recv(&rc,t,hdr,out,sizeof out,&got,0));assert(!allocations&&got==len&&rc.recv_nonce==(len?2:1));}
 reset();receive_length=113;sv2_noise_ctx_t rc={.handshake_complete=true};uint8_t hdr[6],out[8192];int got=-1;assert(!sv2_noise_recv(&rc,t,hdr,out,sizeof out,&got,0));assert(allocations==1&&got==113);
 reset();receive_length=113;assert(sv2_noise_recv(&rc,t,hdr,out,112,&got,0)==-1&&allocations==0);
 reset();step=1000000;receive_length=1;rc.recv_nonce=0;
 assert(sv2_noise_recv(&rc,t,hdr,out,sizeof out,&got,2000000)==-1&&calls==1&&got==0);
 reset();sv2_noise_ctx_t c={.handshake_complete=true};assert(!sv2_noise_send(&c,t,data,1024)&&allocations==1);
 for(int fail=1;fail<=2;fail++){reset();crypto_fail=fail;c.send_nonce=0;assert(sv2_noise_send(&c,t,data,40)==-1&&calls==0);}assert(sv2_noise_send(&c,t,NULL,40)==-1);assert(sv2_noise_send(&c,t,data,65526)==-1);
 assert(sv2_certificate_valid(0,100,200,100));assert(sv2_certificate_valid(0,100,200,200));assert(!sv2_certificate_valid(0,100,200,99));assert(!sv2_certificate_valid(0,100,200,201));assert(!sv2_certificate_valid(0,100,200,0));assert(!sv2_certificate_valid(1,100,200,150));assert(!sv2_certificate_valid(0,200,100,150));assert(!sv2_certificate_valid(0,0,UINT32_MAX,UINT64_MAX));
 puts("PASS SV2 I/O: fragmented writes, deadlines, shutdown, 113 small receives without heap allocation, large-frame fallback, certificate bounds");}
'''
v2_task=(r/'main/tasks/stratum_v2_task.c').read_text()
clock=(r/'components/stratum_v2/sv2_clock.c').read_text();clock=clock[clock.index('static portMUX_TYPE'):]
wait_config='\n'.join(line for line in v2_task.splitlines() if line.startswith('#define SV2_CLOCK_'))
clock_test=r'''
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <assert.h>
#include <sys/time.h>
#include <pthread.h>
#define portMUX_TYPE int
#define portMUX_INITIALIZER_UNLOCKED 0
#define taskENTER_CRITICAL(x) ((void)(x))
#define taskEXIT_CRITICAL(x) ((void)(x))
#define ESP_OK 0
#define ESP_ERR_TIMEOUT 0x107
#define ESP_ERR_INVALID_STATE 0x103
#define pdMS_TO_TICKS(n) (n)
typedef int esp_err_t;
typedef struct{void(*sync_cb)(struct timeval*);bool wait_for_sync;}esp_sntp_config_t;
#define ESP_NETIF_SNTP_DEFAULT_CONFIG(server) ((esp_sntp_config_t){0})
static int starts,fail,sleeps;
static int64_t ticks,sync_at,cancel_at,drop_wifi_at;
static void(*callback)(struct timeval*);
static int64_t esp_timer_get_time(void){return ticks;}
static int esp_netif_sntp_init(esp_sntp_config_t*c){starts++;callback=c->sync_cb;assert(!c->wait_for_sync);return fail;}
static bool protocol_coordinator_v2_should_shutdown(void){return cancel_at && ticks>=cancel_at;}
static bool wifi_is_connected(void){return !drop_wifi_at || ticks<drop_wifi_at;}
static void vTaskDelay(int ms) {
    assert(ms>0);sleeps++;ticks+=(int64_t)ms*1000;
    if (sync_at && ticks>=sync_at) {
        struct timeval tv={.tv_sec=1800000000};
        assert(callback);callback(&tv);sync_at=0;
    }
}
'''+clock+'\n'+wait_config+'\n'+function(v2_task,'stratum_v2_wait_for_clock')+r'''
static void reset(void){
    sync_unix=0;sync_monotonic_us=0;started=false;
    ticks=sync_at=cancel_at=drop_wifi_at=0;starts=fail=sleeps=0;callback=NULL;
}
int main(void){
    reset();
    fail=-1;assert(stratum_v2_wait_for_clock()==-1&&sleeps==0);
    fail=0;sync_at=4800000;assert(stratum_v2_wait_for_clock()==ESP_OK);
    assert(ticks==4800000&&starts==2&&sv2_clock_now()==1800000000);
    ticks+=10000000;assert(sv2_clock_now()==1800000010);
    int slept=sleeps;
    assert(stratum_v2_wait_for_clock()==ESP_OK&&sleeps==slept&&starts==2);
    ticks=0;assert(!sv2_clock_now());
    reset();
    assert(sv2_clock_start()==ESP_OK);sync_at=200000;
    assert(stratum_v2_wait_for_clock()==ESP_OK&&starts==1&&ticks==200000);
    reset();
    assert(stratum_v2_wait_for_clock()==ESP_ERR_TIMEOUT);
    assert(ticks==(int64_t)SV2_CLOCK_WAIT_MS*1000&&starts==1&&!sv2_clock_now());
    reset();cancel_at=250000;
    assert(stratum_v2_wait_for_clock()==ESP_ERR_INVALID_STATE&&ticks==300000);
    reset();drop_wifi_at=350000;
    assert(stratum_v2_wait_for_clock()==ESP_ERR_INVALID_STATE&&ticks==400000);
    puts("PASS SV2 startup clock: delayed/early sync, ready fast path, initialization retry, timeout, shutdown, Wi-Fi loss");
}
'''
authority_test=r'''
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <openssl/sha.h>
#include "libbase58.h"
#define ESP_LOGE(...) ((void)0)
#define ESP_LOGI(...) ((void)0)
typedef struct{char *sv2_authority_pubkey;}PoolConfig;
typedef struct{struct{unsigned primary_pool_index,secondary_pool_index;PoolConfig pools[2];}SYSTEM_MODULE;}GlobalState;
static bool double_sha256_bin_checked(const uint8_t *data,size_t len,uint8_t out[32]){uint8_t first[32];return SHA256(data,len,first)&&SHA256(first,32,out);}
'''+function(v2_task,'stratum_v2_load_authority_pubkey')+r'''
static void encode(char out[96],uint8_t raw[38]){size_t cap=96;assert(b58enc(out,&cap,raw,38));}
int main(void){uint8_t raw[38]={1,0},hash[32],decoded[32];char key[96],bad[96];for(int i=0;i<32;i++)raw[2+i]=(uint8_t)(i+1);assert(double_sha256_bin_checked(raw,34,hash));memcpy(raw+34,hash,4);encode(key,raw);
 GlobalState state={0};state.SYSTEM_MODULE.pools[0].sv2_authority_pubkey=key;assert(b58_sha256_impl==NULL);assert(stratum_v2_load_authority_pubkey(&state,decoded,false));assert(!memcmp(decoded,raw+2,32));
 strcpy(bad,key);bad[strlen(bad)-1]=bad[strlen(bad)-1]=='2'?'3':'2';state.SYSTEM_MODULE.pools[0].sv2_authority_pubkey=bad;assert(!stratum_v2_load_authority_pubkey(&state,decoded,false));
 raw[0]=2;assert(double_sha256_bin_checked(raw,34,hash));memcpy(raw+34,hash,4);encode(bad,raw);state.SYSTEM_MODULE.pools[0].sv2_authority_pubkey=bad;assert(!stratum_v2_load_authority_pubkey(&state,decoded,false));
 state.SYSTEM_MODULE.pools[0].sv2_authority_pubkey="";assert(!stratum_v2_load_authority_pubkey(&state,decoded,false));
 state.SYSTEM_MODULE.pools[0].sv2_authority_pubkey="9anrRNhBh7869XtNnFcCuGBRZP51E635qGbu457J5kHdszhfRc3";assert(stratum_v2_load_authority_pubkey(&state,decoded,false));
 state.SYSTEM_MODULE.pools[0].sv2_authority_pubkey="9awtMD5KQgvRUh2yFbjVeT7b6hjipWcAsQHd6wEhgtDT9soosna";assert(stratum_v2_load_authority_pubkey(&state,decoded,false));
 puts("PASS actual SV2 authority parser: known public Solo CK and Braiins keys, bad checksum, wrong version, empty key");}
'''
setup_error_test=r'''
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "sv2_protocol.h"
#include "stratum_work_gate.h"
int main(void){
    uint32_t detail=0;char error[256];
    uint8_t data[260]={0x04,0x03,0x02,0x01};
    const char *code="unsupported-feature-flags";size_t n=strlen(code);
    data[4]=n;memcpy(data+5,code,n);
    assert(!sv2_parse_connection_error(data,5+n,&detail,error,sizeof error));
    assert(detail==0x01020304&&!strcmp(error,code));
    assert(sv2_parse_connection_error(data,4+n,&detail,error,sizeof error)<0);
    assert(sv2_parse_connection_error(data,6+n,&detail,error,sizeof error)<0);
    assert(sv2_parse_connection_error(data,4,&detail,error,sizeof error)<0);
    assert(sv2_parse_connection_error(data,5+n,&detail,error,0)<0);
    data[4]=3;memcpy(data+5,"a\nb",3);
    assert(!sv2_parse_connection_error(data,8,&detail,error,sizeof error)&&!strcmp(error,"a?b"));
    data[4]=255;memset(data+5,'a',255);
    assert(!sv2_parse_connection_error(data,sizeof data,&detail,error,sizeof error)&&strlen(error)==255);
    assert(!sv2_parse_connection_error(data,sizeof data,&detail,error,4)&&!strcmp(error,"aaa"));
    assert(sv2_setup_accepts_channel(2,0,SV2_CHANNEL_STANDARD));
    assert(!sv2_setup_accepts_channel(2,SV2_SETUP_SERVER_REQUIRES_EXTENDED,SV2_CHANNEL_STANDARD));
    assert(sv2_setup_accepts_channel(2,SV2_SETUP_SERVER_REQUIRES_EXTENDED,SV2_CHANNEL_EXTENDED));
    assert(!sv2_setup_accepts_channel(3,0,SV2_CHANNEL_EXTENDED));
    sv2_conn_t conn={.channel_opened=true,.channel_id=2,.group_channel_id=1,
                     .extranonce_prefix={0xde,0xad},.extranonce_prefix_len=2,.extranonce_size=6};
    assert(sv2_job_version_mask(&conn,0x1fffe000,true)==0x1fffe000);
    assert(!sv2_job_version_mask(&conn,0x1fffe000,false));
    conn.fixed_version=true;
    assert(!sv2_job_version_mask(&conn,0x1fffe000,true));
    sv2_ext_job_t old={0},fresh={0};
    sv2_bind_job_extranonce(&conn,&old);
    uint8_t prefix[]={1,0,0,0,3,0x12,0x34,0x56};
    assert(sv2_apply_set_extranonce_prefix(&conn,prefix,sizeof prefix)==0);
    prefix[0]=2;
    assert(sv2_apply_set_extranonce_prefix(&conn,prefix,sizeof prefix-1)<0);
    assert(sv2_apply_set_extranonce_prefix(&conn,prefix,sizeof prefix)==1);
    sv2_bind_job_extranonce(&conn,&fresh);
    assert(old.context.extranonce_prefix_len==2&&old.context.extranonce_prefix[0]==0xde);
    assert(fresh.context.extranonce_prefix_len==3&&!memcmp(fresh.context.extranonce_prefix,prefix+5,3));
    assert(old.context.extranonce_size==6&&fresh.context.extranonce_size==6);
    stratum_work_gate_t sv1=stratum_work_gate_start(10000,false);
    assert(!stratum_work_gate_qualify(&sv1));
    sv1.work_queued=true;assert(!stratum_work_gate_qualify(&sv1));
    sv1.authorized=true;assert(stratum_work_gate_qualify(&sv1)&&!sv1.deadline_us);
    assert(!stratum_work_gate_qualify(&sv1));
    sv1=stratum_work_gate_start(10000,false);
    sv1.authorized=true;assert(!stratum_work_gate_qualify(&sv1));
    sv1.work_queued=true;assert(stratum_work_gate_qualify(&sv1));
    stratum_work_gate_t sv2=stratum_work_gate_start(30000,true);
    assert(!stratum_work_gate_qualify(&sv2)&&sv2.deadline_us==30000+STRATUM_FIRST_WORK_TIMEOUT_US);
    sv2.work_queued=true;assert(stratum_work_gate_qualify(&sv2));
    puts("PASS SV2 error codec, feature flags, extranonce snapshots, and SV1/SV2 first-work transitions");
}
'''
with tempfile.TemporaryDirectory() as d:
 for name,source in [('format',format_test),('sv2_io',sv2_test),('sv2_clock',clock_test),('authority',authority_test),('setup_error',setup_error_test)]:
  file=Path(d)/(name+'.c');file.write_text(source)
  for opt in ['-O0','-O2']:
   cmd=['gcc',opt,'-std=gnu11','-Wall','-Wextra','-Werror','-I'+str(r/'components/stratum/include'),'-I'+str(r/'components/stratum_v2/include'),str(file)]
   if name=='format':cmd+=[str(r/'components/stratum/stratum_format.c')]
   if name=='authority':cmd+=['-Wno-unused-parameter',str(r/'components/stratum/base58.c'),'-lcrypto']
   if name=='setup_error':cmd+=[str(r/'components/stratum_v2/sv2_protocol.c')]
   exe=str(Path(d)/name)
   subprocess.run(cmd+['-g','-fsanitize=address,undefined','-o',exe],check=True)
   print(opt,name,flush=True);subprocess.run([exe],check=True,env={**os.environ,'ASAN_OPTIONS':'detect_leaks=0'})
   if name=='format':
    subprocess.run(cmd+['-o',exe],check=True);subprocess.run([exe,'bench'],check=True)
