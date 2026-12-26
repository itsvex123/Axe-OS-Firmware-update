#include "work_queue.h"
#include <stdlib.h>
work_item *work_item_create(uint8_t kind, void *data, void (*destroy)(void *))
{
    if (!data || !destroy || kind < WORK_V1 || kind > WORK_V2_EXTENDED) return NULL;
    work_item *item = malloc(sizeof(*item));
    if (item) *item = (work_item){.kind = kind, .data = data, .destroy = destroy};
    return item;
}
void work_item_free(void *ptr)
{
    work_item *item = ptr;
    if (item) { item->destroy(item->data); free(item); }
}

#include "esp_log.h"
#include <stdlib.h>
#include <time.h>
#include <errno.h>
#include <string.h>

void queue_init(work_queue *queue)
{
    queue->head = 0;
    queue->tail = 0;
    queue->count = 0;
    queue->free_fn = NULL;
    pthread_mutex_init(&queue->lock, NULL);
    pthread_cond_init(&queue->not_empty, NULL);
    pthread_cond_init(&queue->not_full, NULL);
}

void queue_enqueue(work_queue *queue, void *new_work)
{
    pthread_mutex_lock(&queue->lock);

    while (queue->count == QUEUE_SIZE)
    {
        pthread_cond_wait(&queue->not_full, &queue->lock);
    }

    queue->buffer[queue->tail] = new_work;
    queue->tail = (queue->tail + 1) % QUEUE_SIZE;
    queue->count++;

    pthread_cond_signal(&queue->not_empty);
    pthread_mutex_unlock(&queue->lock);
}

void queue_enqueue_latest(work_queue *queue, void *new_work)
{
    void *oldest = NULL;
    pthread_mutex_lock(&queue->lock);
    if (queue->count == QUEUE_SIZE) {
        oldest = queue->buffer[queue->head];
        queue->head = (queue->head + 1) % QUEUE_SIZE;
        queue->count--;
    }
    queue->buffer[queue->tail] = new_work;
    queue->tail = (queue->tail + 1) % QUEUE_SIZE;
    queue->count++;
    pthread_cond_signal(&queue->not_empty);
    pthread_mutex_unlock(&queue->lock);
    if (oldest) { if (queue->free_fn) queue->free_fn(oldest); else free(oldest); }
}

void *queue_dequeue(work_queue *queue)
{
    pthread_mutex_lock(&queue->lock);

    while (queue->count == 0)
    {
        pthread_cond_wait(&queue->not_empty, &queue->lock);
    }

    void *next_work = queue->buffer[queue->head];
    queue->head = (queue->head + 1) % QUEUE_SIZE;
    queue->count--;

    pthread_cond_signal(&queue->not_full);
    pthread_mutex_unlock(&queue->lock);

    return next_work;
}

static void *take_timed(work_queue *queue, int timeout_ms, unsigned *skipped, void **discard)
{
    pthread_mutex_lock(&queue->lock);

    // A job interval can already have elapsed while processing a notification.
    // Treat non-positive timeouts as a poll; negative tv_nsec makes timedwait
    // return EINVAL on POSIX implementations; never retry such an invalid wait.
    if (queue->count == 0 && timeout_ms <= 0) {
        pthread_mutex_unlock(&queue->lock);
        return NULL;
    }

    // One deadline for the entire wait: a spurious wakeup must not extend the
    // interval before the ASIC receives fresh work.
    struct timespec timeout_time;
    if (queue->count == 0) clock_gettime(CLOCK_REALTIME, &timeout_time);
    else timeout_time = (struct timespec){0};
    if (timeout_ms > 0) {
        timeout_time.tv_sec += timeout_ms / 1000;
        timeout_time.tv_nsec += (timeout_ms % 1000) * 1000000L;
        if (timeout_time.tv_nsec >= 1000000000L) {
            timeout_time.tv_sec += 1;
            timeout_time.tv_nsec -= 1000000000L;
        }
    }

    while (queue->count == 0)
    {
        int result = pthread_cond_timedwait(&queue->not_empty, &queue->lock, &timeout_time);
        if (result != 0) {
            // Do not retry invalid waits while holding the producer's lock.
            if (result != ETIMEDOUT) {
                ESP_LOGE("work_queue", "Timed wait failed: %d", result);
            }
            pthread_mutex_unlock(&queue->lock);
            return NULL;
        }
    }

    // Choose the newest queued job in the same lock acquisition as the wait.
    // Destructors run after unlocking, so a producer can publish immediately.
    if (skipped && queue->count > 1) {
        // Copy the superseded span in at most two contiguous chunks. Do
        // not update the shared ring counters for every discarded item.
        unsigned n = (unsigned)queue->count - 1;
        unsigned first = QUEUE_SIZE - (unsigned)queue->head;
        if (first > n) first = n;
        memcpy(discard, queue->buffer + queue->head, first * sizeof(*discard));
        if (n > first) memcpy(discard + first, queue->buffer, (n - first) * sizeof(*discard));
        *skipped = n;
        queue->head = (queue->head + n) % QUEUE_SIZE;
        queue->count = 1;
    }
    void *next_work = queue->buffer[queue->head];
    queue->head = (queue->head + 1) % QUEUE_SIZE;
    queue->count--;

    pthread_cond_signal(&queue->not_full);
    pthread_mutex_unlock(&queue->lock);

    return next_work;
}

void *queue_dequeue_timeout(work_queue *queue, int timeout_ms)
{
    return take_timed(queue, timeout_ms, NULL, NULL);
}

void queue_clear(work_queue *queue)
{
    void *discard[QUEUE_SIZE];
    unsigned count = 0;
    pthread_mutex_lock(&queue->lock);
    while (queue->count) {
        discard[count++] = queue->buffer[queue->head];
        queue->head = (queue->head + 1) % QUEUE_SIZE;
        queue->count--;
    }
    pthread_cond_signal(&queue->not_full);
    pthread_mutex_unlock(&queue->lock);
    for (unsigned i = 0; i < count; i++) {
        if (queue->free_fn) queue->free_fn(discard[i]); else free(discard[i]);
    }
}

void *queue_dequeue_newest_timeout(work_queue *queue, int timeout_ms, unsigned *skipped)
{
    *skipped = 0;
    void *discard[QUEUE_SIZE];
    void *latest = take_timed(queue, timeout_ms, skipped, discard);
    for (unsigned i = 0; i < *skipped; i++) {
        if (queue->free_fn) queue->free_fn(discard[i]); else free(discard[i]);
    }
    return latest;
}
