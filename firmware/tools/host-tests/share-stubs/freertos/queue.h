#pragma once
#include <stdint.h>
typedef struct mock_queue *QueueHandle_t;
typedef struct {int unused;} StaticQueue_t;
typedef void *TaskHandle_t;
typedef int BaseType_t;
typedef uint32_t TickType_t;
#define pdTRUE 1
#define pdPASS 1
#define portMAX_DELAY UINT32_MAX
#define pdMS_TO_TICKS(ms) (ms)
unsigned uxQueueMessagesWaiting(QueueHandle_t queue);
void vTaskDelay(TickType_t ticks);
QueueHandle_t xQueueCreateStatic(unsigned count,unsigned item_size,uint8_t *storage,StaticQueue_t *control);
BaseType_t xQueueSend(QueueHandle_t queue,const void *item,TickType_t wait);
BaseType_t xQueueReceive(QueueHandle_t queue,void *item,TickType_t wait);
void vQueueDelete(QueueHandle_t queue);
BaseType_t xTaskCreate(void (*fn)(void*),const char *name,unsigned stack,void *arg,unsigned priority,TaskHandle_t *handle);
void xTaskNotifyGive(TaskHandle_t handle);
uint32_t ulTaskNotifyTake(BaseType_t clear,TickType_t wait);
