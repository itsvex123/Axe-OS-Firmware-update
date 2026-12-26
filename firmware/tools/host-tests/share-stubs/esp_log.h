#pragma once
#define ESP_LOGW(tag,...) ((void)(tag))

#define ESP_LOGI(tag, ...) ((void)(tag))

void test_log_error(const char *message);
#define ESP_LOGE(tag,message,...) ((void)(tag), test_log_error(message))
