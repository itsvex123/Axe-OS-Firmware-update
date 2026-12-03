#include "work_queue.h"
#include <assert.h>
#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

static int calls, clock_calls, mode, failures;
static struct timespec first;
int __wrap_clock_gettime(clockid_t id, struct timespec *t) {
    (void)id; t->tv_sec=100; t->tv_nsec=900000000L+10000000L*clock_calls++; return 0;
}
int __wrap_pthread_cond_timedwait(pthread_cond_t *c,pthread_mutex_t *m,const struct timespec *t) {
    (void)c;(void)m;
    calls++;
    if (calls==1) first=*t;
    if (calls>8) return ETIMEDOUT;
    if (mode==1 && calls==1) return 0;
    if (mode==2 && calls==1) return EINVAL;
    return ETIMEDOUT;
}
#define CHECK(c) do { if (!(c)) { printf("FAIL line %d: %s\n",__LINE__,#c); failures++; } } while(0)
static void reset(int m) { calls=clock_calls=0;mode=m; }
int main(void) {
    work_queue q; queue_init(&q);
    reset(0); CHECK(queue_dequeue_timeout(&q,-999)==NULL); CHECK(calls==0);
    reset(0); CHECK(queue_dequeue_timeout(&q,0)==NULL); CHECK(calls==0);
    int item=7; queue_enqueue(&q,&item); reset(0); CHECK(queue_dequeue_timeout(&q,-999)==&item); CHECK(calls==0);
    reset(1); CHECK(queue_dequeue_timeout(&q,150)==NULL); CHECK(calls==2); CHECK(clock_calls==1); CHECK(first.tv_sec==101 && first.tv_nsec==50000000);
    reset(2); CHECK(queue_dequeue_timeout(&q,150)==NULL); CHECK(calls==1); CHECK(pthread_mutex_trylock(&q.lock)==0); pthread_mutex_unlock(&q.lock);
    for(int i=0;i<QUEUE_SIZE;i++) queue_enqueue(&q,&item);
    for(int i=0;i<QUEUE_SIZE;i++) CHECK(queue_dequeue_timeout(&q,0)==&item);
    if(!failures) puts("PASS: overdue/zero polling, queued work, fixed wakeup deadline, error unlock, full queue");
    return failures?1:0;
}
