#include "work_queue.h"
#include <stdio.h>
#include <time.h>
#include <assert.h>
static void noop(void*p){(void)p;}
int main(void){work_queue q;queue_init(&q);q.free_fn=noop;int p[QUEUE_SIZE];unsigned n;long long total=0;for(int j=0;j<1000000;j++){for(int i=0;i<QUEUE_SIZE;i++)queue_enqueue_latest(&q,&p[i]);struct timespec a,b;clock_gettime(CLOCK_MONOTONIC,&a);void*r=queue_dequeue_newest_timeout(&q,0,&n);clock_gettime(CLOCK_MONOTONIC,&b);assert(r==&p[QUEUE_SIZE-1]&&n==QUEUE_SIZE-1);total+=(b.tv_sec-a.tv_sec)*1000000000LL+b.tv_nsec-a.tv_nsec;}printf("%.2f ns/burst\n",(double)total/1000000);}
