#include <assert.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdint.h>
#include <stdbool.h>
#include <string.h>
#include <stdlib.h>
#include "log_buffer.h"
#include "websocket.h"
#include "esp_cache.h"
#include "freertos/semphr.h"
static int (*sink)(const char *,va_list);
static bool locked;
SemaphoreHandle_t xSemaphoreCreateRecursiveMutex(void){return (void *)1;}
SemaphoreHandle_t xSemaphoreCreateBinary(void){return (void *)2;}
void vSemaphoreDelete(SemaphoreHandle_t s){(void)s;}
int xSemaphoreTakeRecursive(SemaphoreHandle_t s,unsigned t){(void)t;assert(s&&!locked);locked=true;return 1;}
void xSemaphoreGiveRecursive(SemaphoreHandle_t s){assert(s&&locked);locked=false;}
int xSemaphoreTake(SemaphoreHandle_t s,unsigned t){(void)s;(void)t;return 1;}
void xSemaphoreGive(SemaphoreHandle_t s){(void)s;}
void test_log(const char *tag,const char *fmt,...){(void)tag;(void)fmt;}
void esp_log_set_vprintf(int (*fn)(const char *,va_list)){sink=fn;}
int esp_cache_msync(void *p,size_t n,int f){(void)p;(void)n;(void)f;return 0;}
BaseType_t xTaskCreate(void (*fn)(void *),const char *name,unsigned int stack,void *arg,unsigned priority,TaskHandle_t *h){(void)fn;(void)name;(void)stack;(void)arg;(void)priority;(void)h;return pdPASS;}
void websocket_log_notify(void){}
static int log_text(const char *fmt,...){va_list ap;va_start(ap,fmt);int result=sink(fmt,ap);va_end(ap);return result;}
int main(void){
    log_buffer_init();assert(sink);
    uint64_t pos=0;char small[64];
    assert(log_text("%s","one\ntwo\npartial")==15);
    size_t n=log_buffer_read_absolute(&pos,small,sizeof(small));
    assert(n==8&&!memcmp(small,"one\ntwo\n",8));
    assert(log_buffer_read_absolute(&pos,small,sizeof(small))==7&&!memcmp(small,"partial",7));
    // Larger than the actual ring. Verify byte-for-byte retained tail and logical cursor.
    size_t length=LOG_BUFFER_SIZE+919;
    char *large=malloc(length+1),*copy=malloc(LOG_BUFFER_SIZE);
    assert(large&&copy);
    for(size_t i=0;i<length;i++)large[i]='a'+i%26;
    large[length]=0;
    assert(log_text("%s",large)==(int)length);assert(log_buffer_get_total_written()==15+length);
    pos=0;n=log_buffer_read_absolute(&pos,copy,LOG_BUFFER_SIZE);
    assert(n==LOG_BUFFER_SIZE&&!memcmp(copy,large+919,n));
    assert(pos==15+length);free(large);free(copy);
    puts("log ring full-chunk newline grouping, partial continuation, oversized tail and absolute cursor passed");
}
