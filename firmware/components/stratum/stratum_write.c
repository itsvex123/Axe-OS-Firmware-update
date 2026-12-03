#include "stratum_write.h"
#include "esp_timer.h"
#include <errno.h>
#include <limits.h>
#include <pthread.h>
#include <stdint.h>
#include <string.h>
#include <lwip/sockets.h>

typedef struct { esp_transport_handle_t transport; unsigned users; pthread_mutex_t lock; } writer_slot;
static pthread_mutex_t registry_lock = PTHREAD_MUTEX_INITIALIZER;
static writer_slot writers[4] = {
    { .lock = PTHREAD_MUTEX_INITIALIZER }, { .lock = PTHREAD_MUTEX_INITIALIZER },
    { .lock = PTHREAD_MUTEX_INITIALIZER }, { .lock = PTHREAD_MUTEX_INITIALIZER }
};
static writer_slot *reserve_writer(esp_transport_handle_t transport)
{
    writer_slot *slot = NULL;
    pthread_mutex_lock(&registry_lock);
    for (unsigned i = 0; i < 4; i++)
        if (writers[i].users && writers[i].transport == transport) { slot = &writers[i]; break; }
    if (!slot) for (unsigned i = 0; i < 4; i++)
        if (!writers[i].users) { slot = &writers[i]; slot->transport = transport; break; }
    if (slot) slot->users++;
    pthread_mutex_unlock(&registry_lock);
    return slot;
}
static void release_writer(writer_slot *slot)
{
    pthread_mutex_lock(&registry_lock);
    slot->users--;
    pthread_mutex_unlock(&registry_lock);
}

static int write_line(esp_transport_handle_t transport, const char *line, int timeout_ms,
                      bool opportunistic, stratum_prepare_line_fn prepare, void *arg)
{
    if (!transport || (!line && !prepare) || timeout_ms <= 0) {
        errno = EINVAL;
        return -1;
    }
    writer_slot *slot = reserve_writer(transport);
    if (!slot) { errno = EBUSY; return -1; }
    int locked = opportunistic ? pthread_mutex_trylock(&slot->lock) : pthread_mutex_lock(&slot->lock);
    if (locked != 0) {
        release_writer(slot);
        if (opportunistic && locked == EBUSY) return STRATUM_WRITE_DEFERRED;
        errno = locked;
        return -1;
    }
    if (prepare) {
        int ready = prepare(arg, &line);
        if (ready != 0) {
            pthread_mutex_unlock(&slot->lock);
            release_writer(slot);
            return ready;
        }
    }
    size_t length = line ? strlen(line) : 0;
    // Catch truncation before any bytes enter the stream.
    if (!length || length > INT_MAX || line[length - 1] != '\n') {
        pthread_mutex_unlock(&slot->lock);
        release_writer(slot);
        errno = EMSGSIZE;
        return -1;
    }
    int64_t deadline = esp_timer_get_time() + (int64_t)timeout_ms * 1000;
    size_t sent = 0;
    int saved_errno = 0;
    while (sent < length) {
        int64_t remaining_us = deadline - esp_timer_get_time();
        if (remaining_us <= 0) {
            saved_errno = ETIMEDOUT;
            break;
        }
        int remaining_ms = (int)((remaining_us + 999) / 1000);
        int result = esp_transport_write(transport, line + sent, (int)(length - sent), remaining_ms);
        if (result <= 0 || result > (int)(length - sent)) {
            saved_errno = result == 0 ? ETIMEDOUT : EIO;
            break;
        }
        sent += (size_t)result;
    }
    if (sent != length) {
        // shutdown, not destroy: the receive task still owns this transport.
        int sock = esp_transport_get_socket(transport);
        if (sock >= 0) {
            shutdown(sock, SHUT_RDWR);
        }
    }
    pthread_mutex_unlock(&slot->lock);
    release_writer(slot);
    if (sent != length) {
        errno = saved_errno;
        return -1;
    }
    return (int)sent;
}

int stratum_write_line(esp_transport_handle_t transport, const char *line, int timeout_ms)
{
    return write_line(transport, line, timeout_ms, false, NULL, NULL);
}

int stratum_write_line_prepared(esp_transport_handle_t transport, int timeout_ms, bool opportunistic,
                                stratum_prepare_line_fn prepare, void *arg)
{
    return write_line(transport, NULL, timeout_ms, opportunistic, prepare, arg);
}
