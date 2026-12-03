#include "stratum_socket.h"
#include "esp_netif.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>
static struct addrinfo records[4];
static struct sockaddr_in addr4[2]; static struct sockaddr_in6 addr6;
static int resolves, frees, creates, destroyed, attempts, success_at; static int64_t elapsed;
static const char *expected[]={"192.0.2.1","fe80::1%3","192.0.2.2"};
int __wrap_getaddrinfo(const char *name,const char *port,const struct addrinfo *h,struct addrinfo **out){
    assert(!strcmp(name,"pool.example")&&!strcmp(port,"3336")&&h->ai_family==AF_UNSPEC);
    resolves++;*out=records;return 0;
}
void __wrap_freeaddrinfo(struct addrinfo *r){assert(r==records);frees++;}
int64_t esp_timer_get_time(void){return elapsed;}
esp_netif_t *esp_netif_get_handle_from_ifkey(const char *name){static esp_netif_t net;assert(!strcmp(name,"WIFI_STA_DEF"));return &net;}
int esp_netif_get_netif_impl_index(esp_netif_t*t){assert(t);return 3;}
static void *make(void*ctx){assert(ctx==records);creates++;return records;}
int esp_transport_connect(void*t,const char *ip,int port,int ms){
    assert(t==records && port==3336 && ms>0 && !strcmp(ip,expected[attempts]));
    elapsed+=(int64_t)ms*1000;return ++attempts==success_at?0:-1;
}
int esp_transport_close(void*t){assert(t==records);return 0;}
int esp_transport_destroy(void*t){assert(t==records);destroyed++;return 0;}
int esp_transport_get_socket(void*t){assert(t==records);return -1;}
int main(void){
    for(int i=0;i<2;i++){addr4[i].sin_family=AF_INET;inet_pton(AF_INET,expected[i*2],&addr4[i].sin_addr);}
    addr6.sin6_family=AF_INET6;inet_pton(AF_INET6,"fe80::1",&addr6.sin6_addr);
    for(int i=0;i<4;i++){
        records[i].ai_family=i==0?AF_INET6:AF_INET;
        records[i].ai_addr=i==0?(struct sockaddr*)&addr6:(struct sockaddr*)&addr4[i==3];
        records[i].ai_addrlen=i==0?sizeof(addr6):sizeof(addr4[0]);
        records[i].ai_next=i<3?&records[i+1]:NULL;
    }
    for(int k=1;k<=4;k++){
        attempts=creates=destroyed=resolves=frees=0;elapsed=0;success_at=k;int family=0;
        void*t=stratum_socket_connect_pool("pool.example",3336,5000,make,records,&family);
        assert(!!t==(k<=3)&&resolves==1&&frees==1&&attempts==creates);
        assert(destroyed==attempts-!!t&&elapsed<=5000000);
        if(t)assert(family==(k==2?AF_INET6:AF_INET));
    }
    puts("PASS actual DNS/connect path: alternate IPs, deduplication, IPv6 scope, fresh handles, one shared 5s connection budget");
}
