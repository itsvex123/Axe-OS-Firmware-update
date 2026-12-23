#pragma once
typedef void *SemaphoreHandle_t;
SemaphoreHandle_t xSemaphoreCreateMutex(void);
int xSemaphoreTake(SemaphoreHandle_t,unsigned int);
void xSemaphoreGive(SemaphoreHandle_t);
SemaphoreHandle_t xSemaphoreCreateRecursiveMutex(void);
SemaphoreHandle_t xSemaphoreCreateBinary(void);
void vSemaphoreDelete(SemaphoreHandle_t);
int xSemaphoreTakeRecursive(SemaphoreHandle_t,unsigned int);
void xSemaphoreGiveRecursive(SemaphoreHandle_t);
