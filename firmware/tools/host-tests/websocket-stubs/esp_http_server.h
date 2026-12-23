#pragma once
#include <stdint.h>
#include <stddef.h>
#include "esp_err.h"
typedef void *httpd_handle_t;
typedef struct { void *user_ctx; } httpd_req_t;
typedef struct { uint8_t *payload; size_t len; int type; } httpd_ws_frame_t;
#define HTTPD_WS_TYPE_TEXT 1
#define HTTPD_WS_CLIENT_WEBSOCKET 2
#define HTTPD_401_UNAUTHORIZED 401
int httpd_ws_get_fd_info(httpd_handle_t,int);
esp_err_t httpd_ws_send_frame_async(httpd_handle_t,int,httpd_ws_frame_t *);
esp_err_t httpd_sess_trigger_close(httpd_handle_t,int);
esp_err_t httpd_queue_work(httpd_handle_t,void (*)(void *),void *);
esp_err_t httpd_resp_send_err(httpd_req_t *,int,const char *);
esp_err_t httpd_resp_send_custom_err(httpd_req_t *,const char *,const char *);
int httpd_req_to_sockfd(httpd_req_t *);
esp_err_t httpd_ws_recv_frame(httpd_req_t *,httpd_ws_frame_t *,size_t);
