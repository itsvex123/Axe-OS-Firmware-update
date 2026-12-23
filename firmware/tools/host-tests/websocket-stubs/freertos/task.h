#pragma once
typedef void *TaskHandle_t;
void xTaskNotifyGive(TaskHandle_t);
#include "FreeRTOS.h"
BaseType_t xTaskCreate(void (*fn)(void *),const char *name,unsigned int stack,void *arg,unsigned priority,TaskHandle_t *h);
