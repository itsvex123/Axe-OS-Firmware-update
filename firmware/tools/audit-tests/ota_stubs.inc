#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
typedef int esp_err_t;typedef int wifi_mode_t;typedef int esp_ota_handle_t;
typedef struct{size_t content_len;}httpd_req_t;typedef struct{size_t size;}esp_partition_t;
#define ESP_OK 0
#define ESP_FAIL -1
#define WIFI_MODE_AP 1
#define WIFI_MODE_APSTA 2
#define HTTPD_401_UNAUTHORIZED 401
#define HTTPD_SOCK_ERR_TIMEOUT -3
#define MIN(a,b) ((a)<(b)?(a):(b))
#define portTICK_PERIOD_MS 1
#define ESP_LOGI(...) ((void)0)
static struct{struct{bool is_firmware_update;char firmware_update_filename[20],firmware_update_status[20];}SYSTEM_MODULE;}state;
static __typeof__(state)*GLOBAL_STATE=&state;
static bool ota_locked;
static bool input_ota_unlocked(void){return !ota_locked;}
static int denied,mode,missing,begin_fail,write_fail,end_fail,boot_fail,abort_count,begin_count,end_count,boot_count,restarts,reset_www,rx_calls,rx_fail,rx_timeout,transient;
static int64_t clock_us, read_duration_us;
static int64_t esp_timer_get_time(void){return clock_us;}
static size_t written;static esp_partition_t partition={4000};
static int is_network_allowed(httpd_req_t*r){(void)r;return denied?-1:0;}
static int httpd_resp_send_err(httpd_req_t*r,int code,const char*s){(void)r;(void)s;return code;}
static int esp_wifi_get_mode(wifi_mode_t*m){*m=mode;return 0;}
static void HTTP_send_json_error(httpd_req_t*r,const char*a,const char*b){(void)r;(void)a;(void)b;}
static const esp_partition_t*esp_ota_get_next_update_partition(void*p){(void)p;return missing?NULL:&partition;}
static int esp_ota_begin(const esp_partition_t*p,size_t n,esp_ota_handle_t*h){assert(p&&n>0&&n<=p->size);begin_count++;*h=1;return begin_fail?-1:0;}
static int httpd_req_recv(httpd_req_t*r,char*b,size_t n){(void)r;(void)b;rx_calls++;clock_us+=read_duration_us;if(rx_timeout||(transient&&rx_calls<=4))return HTTPD_SOCK_ERR_TIMEOUT;if(rx_fail&&rx_calls==2)return 0;return (int)(n>137?137:n);}
static int esp_ota_write(int h,const void*p,size_t n){(void)p;assert(h==1);if(write_fail)return -1;written+=n;return 0;}
static void esp_ota_abort(int h){assert(h==1);abort_count++;}
static int esp_ota_end(int h){assert(h==1);end_count++;return end_fail?-1:0;}
static int esp_ota_set_boot_partition(const esp_partition_t*p){assert(p);boot_count++;return boot_fail?-1:0;}
static void vTaskDelay(int n){(void)n;}
static void SYSTEM_reset_custom_www(void){reset_www++;}
static void httpd_resp_set_type(httpd_req_t*r,const char*s){(void)r;(void)s;}
static void httpd_resp_sendstr(httpd_req_t*r,const char*s){(void)r;(void)s;}
static void esp_restart(void){restarts++;}
