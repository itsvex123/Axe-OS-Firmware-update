#include "work_queue.h"
#include "fresh_work.h"
#include <assert.h>
#include <stdlib.h>
#include <stdio.h>
static unsigned freed;
static void dispose(void *p) { freed++; free(p); }
int main(void) {
    fresh_work_stats s = {0};
    fresh_work_record(&s, 0, 100); fresh_work_record(&s, 50, 49);
    assert(s.count == 0);
    fresh_work_record(&s, 1, 101); fresh_work_record(&s, 100, 400);
    assert(s.count == 2 && s.total_us == 400 && s.max_us == 300);
    s.count = UINT32_MAX; fresh_work_record(&s, 1, 2); assert(s.total_us == 400);
    s.count = 0; s.total_us = UINT64_MAX; fresh_work_record(&s, 1, 2); assert(!s.count);
    fresh_work_stats bins={0};
    for(int i=0;i<126;i++) fresh_work_record(&bins,1,2002);
    fresh_work_record(&bins,1,7876); fresh_work_record(&bins,1,9001);
    assert(fresh_work_percentile_upper_us(&bins,50)==2125);
    assert(fresh_work_percentile_upper_us(&bins,99)==7875);
    assert(fresh_work_percentile_upper_us(&bins,100)==9000);
    work_queue q; queue_init(&q); q.free_fn = work_item_free;
    unsigned skipped = 123;
    assert(!queue_dequeue_newest_timeout(&q, 0, &skipped) && skipped == 0);
    for (unsigned cycle = 0; cycle < 100000; cycle++) {
        for (unsigned i = 0; i < QUEUE_SIZE; i++) {
            unsigned *value = malloc(sizeof(*value)); assert(value); *value = i;
            work_item *item = work_item_create(WORK_V1, value, dispose); assert(item);
            assert(item->received_us == 0); item->received_us = i + 1;
            queue_enqueue_latest(&q, item);
        }
        work_item *latest = queue_dequeue_newest_timeout(&q, 0, &skipped);
        assert(latest && skipped == QUEUE_SIZE - 1 && q.count == 0);
        assert(*(unsigned *)latest->data == QUEUE_SIZE - 1 && latest->received_us == QUEUE_SIZE);
        work_item_free(latest);
    }
    assert(freed == 100000 * QUEUE_SIZE);
    pthread_mutex_destroy(&q.lock); pthread_cond_destroy(&q.not_empty); pthread_cond_destroy(&q.not_full);
    puts("PASS fresh-work timing bounds, 100000 bursts, newest job selected, 1200000 exact disposals");
}
