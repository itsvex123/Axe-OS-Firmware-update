#ifndef WORK_QUEUE_H
#define WORK_QUEUE_H

#include <pthread.h>
#include <stdint.h>
enum { WORK_V1 = 1, WORK_V2_STANDARD, WORK_V2_EXTENDED };
typedef struct { uint8_t kind; void *data; void (*destroy)(void *); int64_t received_us; } work_item;
work_item *work_item_create(uint8_t kind, void *data, void (*destroy)(void *));
void work_item_free(void *item);

#define QUEUE_SIZE 12

typedef struct
{
    void *buffer[QUEUE_SIZE];
    int head;
    int tail;
    int count;
    pthread_mutex_t lock;
    pthread_cond_t not_empty;
    pthread_cond_t not_full;
    void (*free_fn)(void *); // Protocol-specific free function for queue items
} work_queue;

void queue_init(work_queue *queue);
void queue_enqueue(work_queue *queue, void *new_work);
void *queue_dequeue(work_queue *queue);
void *queue_dequeue_timeout(work_queue *queue, int timeout_ms);
void queue_clear(work_queue *queue);
// Discard superseded queued notifications only; never use for result/share queues.
// skipped must be non-NULL. The caller owns the returned item.
void *queue_dequeue_newest_timeout(work_queue *queue, int timeout_ms, unsigned *skipped);

// Atomically evict oldest when full; ownership transfers without waiting.
void queue_enqueue_latest(work_queue *queue, void *new_work);

#endif // WORK_QUEUE_H
