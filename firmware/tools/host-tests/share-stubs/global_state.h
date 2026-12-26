#pragma once
#include <stdbool.h>
#include <stdint.h>
#include <stdatomic.h>
#include <stdio.h>
#include <pthread.h>
#include "freertos/queue.h"
typedef struct {const char *v1_submit_user; bool v1_version_rolling; _Atomic uint32_t v1_version_mask;} stratum_v1_transport_guard_t;
typedef void *esp_transport_handle_t;
typedef struct {char *user;} PoolConfig;
typedef struct GlobalState {
 struct {bool is_using_fallback;uint16_t secondary_pool_index,primary_pool_index;PoolConfig pools[2];float process_time;} SYSTEM_MODULE;
 stratum_v1_transport_guard_t v1_transport_guard,v2_transport_guard;
 pthread_mutex_t valid_jobs_lock;
 int send_uid,stratum_mux;
} GlobalState;
#define taskENTER_CRITICAL(p) ((void)(p))
#define taskEXIT_CRITICAL(p) ((void)(p))
void stratum_v1_transport_guard_lock(stratum_v1_transport_guard_t*);
void stratum_v1_transport_guard_unlock(stratum_v1_transport_guard_t*);
bool stratum_v1_transport_guard_matches_locked(stratum_v1_transport_guard_t*,uint32_t);
void *stratum_v1_transport_guard_get_locked(stratum_v1_transport_guard_t*);
esp_transport_handle_t stratum_v1_transport_guard_acquire(stratum_v1_transport_guard_t*,uint32_t);
void stratum_v1_transport_guard_release(stratum_v1_transport_guard_t*);

bool stratum_v1_transport_guard_seal_idle(stratum_v1_transport_guard_t*);
bool stratum_v1_transport_guard_interrupt_idle_work(stratum_v1_transport_guard_t*, uint32_t);
void *stratum_v1_transport_guard_acquire_session(stratum_v1_transport_guard_t*,uint32_t);
void stratum_v1_transport_guard_interrupt(stratum_v1_transport_guard_t*);
int esp_transport_poll_write(esp_transport_handle_t,int);
void stratum_v1_transport_guard_interrupt_work(stratum_v1_transport_guard_t*,uint32_t);
