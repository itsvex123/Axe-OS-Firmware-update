from pathlib import Path
import os, subprocess, tempfile
root=Path(__file__).resolve().parents[2]
src=(root/'main/http_server/http_server.c').read_text()
# Compile exact helper implementations against host mocks, not copied algorithms.
def function(name):
    import re
    m=re.search(r'(?m)^(?:static bool|esp_err_t) '+name+r'\(',src)
    start=m.start()

    braces=0; entered=False
    for i in range(start,len(src)):
        if src[i]=='{': braces+=1; entered=True
        if src[i]=='}':
            braces-=1
            if entered and braces==0:return src[start:i+1]
    raise RuntimeError(name)
prefix=r'''
#include <stdint.h>
#include <stdbool.h>
#include <string.h>
#include <strings.h>
#include <sys/socket.h>
#include <arpa/inet.h>
#include <assert.h>
#include <stdio.h>
#include "http_validation.h"
#define ESP_OK 0
#define ESP_FAIL -1
#define HTTPD_400_BAD_REQUEST 400
typedef int esp_err_t;
typedef struct {size_t content_len;const char *data,*origin; size_t read; int fragment, fail_at; int64_t delay; int error;} httpd_req_t;
static struct sockaddr_storage mock_peer;
static socklen_t mock_peer_len;
static int64_t now;
static int mock_getpeername(int fd,struct sockaddr *a,socklen_t *n){(void)fd; if (!mock_peer_len) return -1;assert(*n>=mock_peer_len);memcpy(a,&mock_peer,mock_peer_len);*n=mock_peer_len;return 0;}
#define getpeername mock_getpeername
static int httpd_req_to_sockfd(httpd_req_t *r){(void)r;return 1;}
static size_t httpd_req_get_hdr_value_len(httpd_req_t *r,const char *h){(void)h;return r->origin?strlen(r->origin):0;}
static int httpd_req_get_hdr_value_str(httpd_req_t*r,const char*h,char*b,size_t n){(void)h;if(!r->origin||strlen(r->origin)>=n)return ESP_FAIL;strcpy(b,r->origin);return ESP_OK;}
static int httpd_req_recv(httpd_req_t*r,char*b,size_t n){assert(n==r->content_len-r->read);now+=r->delay;if(r->fail_at>=0&&r->read>=(size_t)r->fail_at)return 0;if((size_t)r->fragment<n)n=r->fragment;memcpy(b,r->data+r->read,n);r->read+=n;return n;}
static int httpd_resp_send_err(httpd_req_t*r,int e,const char*m){(void)m;r->error=e;return ESP_FAIL;}
static int64_t esp_timer_get_time(void){return now;}
'''
main=r'''
static void peer4(const char *ip){struct sockaddr_in *a=(void*)&mock_peer;memset(a,0,sizeof *a);a->sin_family=AF_INET;assert(inet_pton(AF_INET,ip,&a->sin_addr)==1);mock_peer_len=sizeof *a;}
static void peer6(const char *ip){struct sockaddr_in6 *a=(void*)&mock_peer;memset(a,0,sizeof *a);a->sin6_family=AF_INET6;assert(inet_pton(AF_INET6,ip,&a->sin6_addr)==1);mock_peer_len=sizeof *a;}
int main(void){
 httpd_req_t r={.content_len=7,.data="{\"a\":1}",.fragment=2,.fail_at=-1};
 char b[8]; assert(HTTP_read_json_body(&r,b,sizeof b)==ESP_OK&&!strcmp(b,r.data));
 r.read=0;r.fail_at=3;assert(HTTP_read_json_body(&r,b,sizeof b)==ESP_FAIL&&r.error==400);
 r.read=0;r.fail_at=-1;r.delay=4000000;now=0;assert(HTTP_read_json_body(&r,b,sizeof b)==ESP_FAIL);
 r.delay=0;r.read=0;r.content_len=8;assert(HTTP_read_json_body(&r,b,sizeof b)==ESP_FAIL&&!r.read);
 r.content_len=3;r.data="a\0b";assert(HTTP_read_json_body(&r,b,sizeof b)==ESP_FAIL);
 peer4("8.8.8.8");r.origin="http://miner.local";assert(is_network_allowed(&r)==ESP_FAIL);
 peer4("192.168.1.9");assert(is_network_allowed(&r)==ESP_OK);
 r.origin="http://192.168.1.12:8080";assert(is_network_allowed(&r)==ESP_OK);
 r.origin="http://public.example";assert(is_network_allowed(&r)==ESP_FAIL);
 r.origin="http://miner.local:12x";assert(is_network_allowed(&r)==ESP_FAIL);
 r.origin="http://a@miner.local";assert(is_network_allowed(&r)==ESP_FAIL);
 r.origin=NULL;assert(is_network_allowed(&r)==ESP_OK);
 peer6("::ffff:10.0.0.8");assert(is_network_allowed(&r)==ESP_OK);
 peer6("2001:db8::c0a8:0101");assert(is_network_allowed(&r)==ESP_FAIL);
 mock_peer_len=0;assert(is_network_allowed(&r)==ESP_FAIL);
 puts("PASS exact fragmented/truncated/oversized/deadline/NUL body and actual-peer origin gate");
}
'''
with tempfile.TemporaryDirectory() as d:
 p=Path(d)/'test.c'; p.write_text(prefix+'\n'.join(function(x) for x in ('peer_private','origin_local','is_network_allowed','HTTP_read_json_body'))+main)
 cmd=['gcc',os.environ.get('HOST_TEST_OPT','-O0'),'-std=gnu11','-Wall','-Wextra','-Werror','-fsanitize=address,undefined','-fno-pie','-no-pie','-I'+str(root/'main/http_server'),str(p),'-o',str(Path(d)/'test')]
 subprocess.run(cmd,check=True);subprocess.run([str(Path(d)/'test')],check=True,env={**os.environ,'ASAN_OPTIONS':'detect_leaks=0'})
