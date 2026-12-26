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
esp_err_t POST_OTA_update(httpd_req_t * req)
{
    if (is_network_allowed(req) != ESP_OK) {
        return httpd_resp_send_err(req, HTTPD_401_UNAUTHORIZED, "Unauthorized");
    }
    if (!input_ota_unlocked()) {
        HTTP_send_json_error(req,"403 Forbidden","Press BOOT briefly, then retry within 120 seconds.");
        return ESP_FAIL;
    }


    wifi_mode_t mode;
    if (esp_wifi_get_mode(&mode) != ESP_OK) {
        HTTP_send_json_error(req, "503 Service Unavailable", "Wi-Fi mode unavailable");
        return ESP_FAIL;
    }
    if (mode == WIFI_MODE_AP || mode == WIFI_MODE_APSTA)
    {
        HTTP_send_json_error(req, "500 Internal Server Error", "Not allowed in AP mode");
        return ESP_OK;
    }

    GLOBAL_STATE->SYSTEM_MODULE.is_firmware_update = true;
    snprintf(GLOBAL_STATE->SYSTEM_MODULE.firmware_update_filename, 20, "esp-miner.bin");
    snprintf(GLOBAL_STATE->SYSTEM_MODULE.firmware_update_status, 20, "Starting...");

    char buf[1000];
    esp_ota_handle_t ota_handle;
    size_t remaining = req->content_len;

    const esp_partition_t * ota_partition = esp_ota_get_next_update_partition(NULL);
    if (!ota_partition || remaining == 0 || remaining > ota_partition->size) {
        GLOBAL_STATE->SYSTEM_MODULE.is_firmware_update = false;
        snprintf(GLOBAL_STATE->SYSTEM_MODULE.firmware_update_status, 20, "Invalid image size");
        HTTP_send_json_error(req, "400 Bad Request", "Invalid image size or partition"); return ESP_FAIL;
    }
    if (esp_ota_begin(ota_partition, remaining, &ota_handle) != ESP_OK) {
        GLOBAL_STATE->SYSTEM_MODULE.is_firmware_update = false;
        snprintf(GLOBAL_STATE->SYSTEM_MODULE.firmware_update_status, 20, "Begin Error");
        HTTP_send_json_error(req, "500 Internal Server Error", "Unable to begin update"); return ESP_FAIL;
    }
    unsigned timeouts = 0;
    const int64_t upload_deadline_us = esp_timer_get_time() + INT64_C(300000000);

    int chunks = 0;
    while (remaining > 0) {
        int recv_len = httpd_req_recv(req, buf, MIN(remaining, sizeof(buf)));

        if (esp_timer_get_time() >= upload_deadline_us) {
            esp_ota_abort(ota_handle); GLOBAL_STATE->SYSTEM_MODULE.is_firmware_update = false;
            snprintf(GLOBAL_STATE->SYSTEM_MODULE.firmware_update_status, 20, "Upload timed out");
            HTTP_send_json_error(req, "408 Request Timeout", "Firmware upload deadline exceeded"); return ESP_FAIL;
        }
        if (recv_len == HTTPD_SOCK_ERR_TIMEOUT && ++timeouts < 5) continue;
        if (recv_len <= 0) {
            esp_ota_abort(ota_handle);
            GLOBAL_STATE->SYSTEM_MODULE.is_firmware_update = false;
            snprintf(GLOBAL_STATE->SYSTEM_MODULE.firmware_update_status, 20, "Protocol Error");
            HTTP_send_json_error(req, "500 Internal Server Error", "Protocol Error");
            return ESP_FAIL;
        }

        timeouts = 0;
        // Successful Upload: Flash firmware chunk
        if (esp_ota_write(ota_handle, (const void *) buf, recv_len) != ESP_OK) {
            esp_ota_abort(ota_handle);
            GLOBAL_STATE->SYSTEM_MODULE.is_firmware_update = false;
            snprintf(GLOBAL_STATE->SYSTEM_MODULE.firmware_update_status, 20, "Write Error");
            HTTP_send_json_error(req, "500 Internal Server Error", "Write Error");
            return ESP_FAIL;
        }

        uint8_t percentage = (uint8_t)(((uint64_t)(req->content_len - remaining + recv_len) * 100) / req->content_len);

        snprintf(GLOBAL_STATE->SYSTEM_MODULE.firmware_update_status, 20, "Working (%d%%)", percentage);

        remaining -= recv_len;

        chunks++;
        if (chunks % 16 == 0) {
            vTaskDelay(10 / portTICK_PERIOD_MS);
        }
    }

    // Validate and switch to new OTA image and reboot
    if (esp_ota_end(ota_handle) != ESP_OK || esp_ota_set_boot_partition(ota_partition) != ESP_OK) {
        GLOBAL_STATE->SYSTEM_MODULE.is_firmware_update = false;
        snprintf(GLOBAL_STATE->SYSTEM_MODULE.firmware_update_status, 20, "Validation Error");
        HTTP_send_json_error(req, "500 Internal Server Error", "Validation / Activation Error");
        return ESP_OK;
    }

    snprintf(GLOBAL_STATE->SYSTEM_MODULE.firmware_update_status, 20, "Rebooting...");

    // Reset custom WWW so the newly flashed firmware defaults to its matching embedded Web UI
    SYSTEM_reset_custom_www();

    httpd_resp_set_type(req, "text/plain");
    httpd_resp_sendstr(req, "Firmware update complete, rebooting now!\n");
    ESP_LOGI(TAG, "Restarting System because of Firmware update complete");
    vTaskDelay(1000 / portTICK_PERIOD_MS);
    esp_restart();

    return ESP_OK;
}static void reset(void){memset(&state,0,sizeof(state));denied=mode=missing=begin_fail=write_fail=end_fail=boot_fail=abort_count=begin_count=end_count=boot_count=restarts=reset_www=rx_calls=rx_fail=rx_timeout=transient=0;written=0;clock_us=read_duration_us=0;ota_locked=false;}
int main(void){httpd_req_t req={3001};for(int scenario=0;scenario<15;scenario++){reset();req.content_len=3001;
 switch(scenario){case 0:break;case 1:transient=1;break;case 2:rx_fail=1;break;case 3:rx_timeout=1;break;case 4:write_fail=1;break;case 5:begin_fail=1;break;case 6:end_fail=1;break;case 7:boot_fail=1;break;case 8:req.content_len=0;break;case 9:req.content_len=4001;break;case 10:missing=1;break;case 11:denied=1;break;case 12:mode=WIFI_MODE_AP;break;case 13:read_duration_us=30000000;break;case 14:ota_locked=true;break;}
 POST_OTA_update(&req);
 if(scenario<2){assert(restarts==1&&reset_www==1&&boot_count==1&&end_count==1&&written==3001&&!abort_count);assert(!strcmp(state.SYSTEM_MODULE.firmware_update_status,"Rebooting..."));}
 else{assert(!restarts&&!reset_www&&!state.SYSTEM_MODULE.is_firmware_update);assert(abort_count==((scenario>=2&&scenario<=4)||scenario==13?1:0));if(scenario==3)assert(rx_calls==5);if(scenario==6)assert(!boot_count);if(scenario>=8&&scenario<13)assert(!begin_count);if(scenario==14)assert(!begin_count&&!rx_calls);if(scenario==13)assert(!boot_count&&clock_us>=300000000&&written<3001);}}
 puts("PASS 15 OTA success/failure/timeout/disconnect/size/access scenarios");}
