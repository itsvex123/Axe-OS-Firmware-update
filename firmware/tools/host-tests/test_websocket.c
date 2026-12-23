#include <assert.h>
#include <string.h>
#include <stdio.h>
#include <stdbool.h>
#include <stdint.h>
#include "websocket.h"
#include "freertos/semphr.h"
static bool locked, executing, fail_queue, fail_send;
static int sends, last_fd, closed, pending_count;
static uint8_t first_byte;
static size_t inbound_length;
static int inbound_calls;
static void (*work[2])(void *);
static void *contexts[2];
SemaphoreHandle_t xSemaphoreCreateMutex(void){return (void *)1;}
int xSemaphoreTake(SemaphoreHandle_t m,unsigned t){(void)t;assert(m&&!locked);locked=true;return 1;}
void xSemaphoreGive(SemaphoreHandle_t m){assert(m&&locked);locked=false;}
void xTaskNotifyGive(TaskHandle_t h){(void)h;}
void test_log(const char *tag,const char *fmt,...){(void)tag;(void)fmt;assert(!locked);}
const char *esp_err_to_name(esp_err_t err){(void)err;return "sim";}
int httpd_ws_get_fd_info(httpd_handle_t h,int fd){assert(h);return fd>=0?HTTPD_WS_CLIENT_WEBSOCKET:0;}
esp_err_t httpd_ws_send_frame_async(httpd_handle_t h,int fd,httpd_ws_frame_t *f){assert(h&&executing&&!locked);sends++;last_fd=fd;first_byte=f->payload[0];return fail_send?ESP_FAIL:ESP_OK;}
esp_err_t httpd_sess_trigger_close(httpd_handle_t h,int fd){assert(h&&fd>=0&&executing);closed++;return ESP_OK;}
esp_err_t httpd_queue_work(httpd_handle_t h,void (*cb)(void *),void *p){assert(h&&!locked);if(fail_queue)return ESP_FAIL;assert(pending_count<2);work[pending_count]=cb;contexts[pending_count++]=p;return ESP_OK;}
static void flush(void){assert(pending_count);void (*cb)(void *)=work[0];void *p=contexts[0];if(--pending_count){work[0]=work[1];contexts[0]=contexts[1];}executing=true;cb(p);executing=false;}
esp_err_t is_network_allowed(httpd_req_t *r){(void)r;return ESP_OK;}
esp_err_t httpd_resp_send_err(httpd_req_t *r,int e,const char *s){(void)r;(void)e;(void)s;return ESP_OK;}
esp_err_t httpd_resp_send_custom_err(httpd_req_t *r,const char *e,const char *s){(void)r;(void)e;(void)s;return ESP_OK;}
int httpd_req_to_sockfd(httpd_req_t *r){(void)r;return 4;}
void websocket_api_on_connect(int fd){(void)fd;}
esp_err_t httpd_ws_recv_frame(httpd_req_t *r,httpd_ws_frame_t *f,size_t max){(void)r;inbound_calls++;if(!max)f->len=inbound_length;else assert(f->payload&&max==inbound_length);return ESP_OK;}
int main(void){
    websocket_init((void *)1);
    uint8_t data[]="test";httpd_ws_frame_t f={.payload=data,.len=4,.type=HTTPD_WS_TYPE_TEXT};
    assert(websocket_add_client(3,WS_TYPE_LOGS)==ESP_OK);
    assert(websocket_add_client(3,WS_TYPE_LOGS)==ESP_OK);
    assert(websocket_add_client(3,WS_TYPE_API)==ESP_FAIL);
    assert(websocket_get_active_client_count(WS_TYPE_LOGS)==1);
    assert(websocket_get_client_epoch(WS_TYPE_LOGS)==1);
    assert(websocket_broadcast(WS_TYPE_LOGS,&f)&&!sends);
    assert(!websocket_broadcast(WS_TYPE_LOGS,&f));
    data[0]='x';flush();assert(sends==1&&first_byte=='t'&&last_fd==3);
    // Queued payload for a disconnected session must never target a recycled fd.
    assert(websocket_broadcast(WS_TYPE_LOGS,&f));websocket_remove_client(3);
    assert(websocket_add_client(3,WS_TYPE_LOGS)==ESP_OK);flush();assert(sends==1);
    fail_queue=true;assert(!websocket_broadcast(WS_TYPE_LOGS,&f));fail_queue=false;
    assert(websocket_broadcast(WS_TYPE_LOGS,&f));
    assert(websocket_add_client(4,WS_TYPE_API)==ESP_OK);
    assert(websocket_broadcast(WS_TYPE_API,&f));assert(!websocket_broadcast(WS_TYPE_API,&f));
    flush();flush();assert(sends==3&&last_fd==4);
    fail_send=true;assert(websocket_broadcast(WS_TYPE_API,&f));flush();
    assert(closed==1&&websocket_get_active_client_count(WS_TYPE_API)==0);
    assert(websocket_broadcast(WS_TYPE_API,&f)&&pending_count==0);
    httpd_req_t req={0};inbound_length=4097;assert(websocket_handler(&req)!=ESP_OK&&inbound_calls==1);
    inbound_calls=0;inbound_length=32;assert(websocket_handler(&req)==ESP_OK&&inbound_calls==2);
    puts("websocket bounded admission, owned payload, fd generation, backpressure, send failure, input cap passed");
}
