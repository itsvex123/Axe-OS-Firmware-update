#pragma once
void test_log(const char *tag, const char *fmt,...);
#define ESP_LOGE test_log
#define ESP_LOGW test_log
#define ESP_LOGI test_log
#include <stdarg.h>
void esp_log_set_vprintf(int (*fn)(const char *,va_list));
