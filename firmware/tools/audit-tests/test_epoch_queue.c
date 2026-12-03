#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include "stratum_v1_transport.h"
#include "work_queue.h"
static int freed,closed;
int esp_transport_close(esp_transport_handle_t t){(void)t;closed++;return 0;}
int esp_transport_destroy(esp_transport_handle_t t){(void)t;return 0;}
int esp_transport_get_socket(esp_transport_handle_t t){(void)t;return -1;}
static void dispose(void*p){freed++;free(p);}
int main(void){stratum_v1_transport_guard_t g;esp_transport_handle_t transport=NULL;stratum_v1_transport_guard_init(&g,&transport);stratum_v1_transport_guard_lock(&g);assert(!stratum_v1_transport_guard_advance_work_locked(&g));stratum_v1_transport_guard_publish_locked(&g,(void*)1);uint32_t prior=g.generation;for(int i=0;i<100000;i++){uint32_t next=stratum_v1_transport_guard_advance_work_locked(&g);assert(next&&next!=prior&&transport==(void*)1&&!closed);assert(!stratum_v1_transport_guard_job_matches(&g,prior));assert(stratum_v1_transport_guard_job_matches(&g,next));prior=next;}g.generation=UINT32_MAX;assert(stratum_v1_transport_guard_advance_work_locked(&g)==1);stratum_v1_transport_guard_unlock(&g);stratum_v1_transport_guard_interrupt(&g);stratum_v1_transport_guard_lock(&g);assert(!stratum_v1_transport_guard_advance_work_locked(&g));stratum_v1_transport_guard_unlock(&g);stratum_v1_transport_guard_retire(&g);pthread_mutex_destroy(&g.lock);
 work_queue q;queue_init(&q);q.free_fn=dispose;for(int i=0;i<100000;i++){int *n=malloc(sizeof(int));*n=i;queue_enqueue_latest(&q,n);assert(q.count<=QUEUE_SIZE);}assert(freed==100000-QUEUE_SIZE);for(int i=100000-QUEUE_SIZE;i<100000;i++){int*n=queue_dequeue_timeout(&q,0);assert(n&&*n==i);dispose(n);}assert(freed==100000);assert(!queue_dequeue_timeout(&q,0));queue_clear(&q);pthread_mutex_destroy(&q.lock);pthread_cond_destroy(&q.not_empty);pthread_cond_destroy(&q.not_full);puts("PASS 100000 clean/extranonce epochs, stale token rejection, rollover, no socket reconnect, 100000 atomic queue replacements and exact disposal");}
