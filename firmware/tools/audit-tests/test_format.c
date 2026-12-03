#include <assert.h>
#include <stdio.h>
#include <string.h>
#include <limits.h>
#include "stratum_format.h"
#include "cJSON.h"
int main(void){char out[1024];const char *params[]={"wallet.worker","job1","0100","12345678","00112233","00000001"};
 assert(stratum_format_request(out,sizeof(out),7,"mining.submit",params,6));assert(!strcmp(out,"{\"id\":7,\"method\":\"mining.submit\",\"params\":[\"wallet.worker\",\"job1\",\"0100\",\"12345678\",\"00112233\",\"00000001\"]}\n"));
 char special[128];for(int i=1;i<128;i++)special[i-1]=(char)i;special[127]=0;const char*p[]={special,"x\"\\\n"};assert(stratum_format_request(out,sizeof(out),INT_MAX,"a\"b",p,2));cJSON*j=cJSON_Parse(out);assert(j);assert(!strcmp(cJSON_GetObjectItem(j,"method")->valuestring,"a\"b"));assert(!strcmp(cJSON_GetArrayItem(cJSON_GetObjectItem(j,"params"),0)->valuestring,special));cJSON_Delete(j);
 size_t n=strlen(out);for(size_t cap=1;cap<=n;cap++){memset(out,0xa5,sizeof(out));assert(!stratum_format_request(out,cap,INT_MAX,"a\"b",p,2));assert(out[0]==0&&(unsigned char)out[cap]==0xa5);}assert(stratum_format_request(out,n+1,INT_MAX,"a\"b",p,2));
 const char*bad[]={NULL};assert(!stratum_format_request(out,sizeof(out),1,"x",bad,1));assert(!out[0]);assert(!stratum_format_request(out,0,1,"x",p,2));assert(!stratum_format_request(NULL,1,1,"x",p,2));assert(stratum_format_request(out,sizeof(out),-1,"x",NULL,0));
 for(int i=0;i<10000;i++){assert(stratum_format_request(out,sizeof(out),i,"mining.submit",params,6));j=cJSON_Parse(out);assert(j&&cJSON_GetObjectItem(j,"id")->valueint==i);cJSON_Delete(j);}puts("PASS exact legacy wire vector, quotes/backslashes/control bytes, every short capacity, null inputs, 10000 requests");}
