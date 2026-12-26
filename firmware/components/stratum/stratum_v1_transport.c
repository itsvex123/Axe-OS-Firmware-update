#include "stratum_v1_transport.h"
#include <assert.h>
#include <lwip/sockets.h>

// ESP-IDF's PSRAM workaround disables hardware read/modify/write atomics,
// so atomic_is_lock_free() is false even though the aligned loads/stores used
// here compile to l32i/s32i plus memory barriers. Do not add an atomic RMW here.
// tools/check_job_session_codegen.py verifies the production object code.
_Static_assert(sizeof(_Atomic uint32_t) == 4 && _Alignof(_Atomic uint32_t) >= 4,
               "Job session tokens require aligned 32-bit storage");

void stratum_v1_transport_guard_init(stratum_v1_transport_guard_t *guard,
                                     esp_transport_handle_t *published_transport)
{
    assert(guard != NULL && published_transport != NULL);
    pthread_mutex_init(&guard->lock, NULL);
    pthread_cond_init(&guard->senders_drained, NULL);
    guard->senders = 0;
    guard->transport = NULL;
    guard->published_transport = published_transport;
    guard->generation = 0;
    guard->session_generation = 0;
    guard->interrupted = false;
    atomic_init(&guard->active_generation, 0);
    atomic_init(&guard->v1_version_mask, 0);
    guard->v1_version_rolling = false;
    guard->v1_submit_user = NULL;
}

void stratum_v1_transport_guard_lock(stratum_v1_transport_guard_t *guard)
{
    pthread_mutex_lock(&guard->lock);
}

void stratum_v1_transport_guard_unlock(stratum_v1_transport_guard_t *guard)
{
    pthread_mutex_unlock(&guard->lock);
}

esp_transport_handle_t stratum_v1_transport_guard_acquire(stratum_v1_transport_guard_t *guard,
                                                           uint32_t generation)
{
    pthread_mutex_lock(&guard->lock);
    esp_transport_handle_t transport = NULL;
    if (generation != 0 && !guard->interrupted && guard->transport != NULL &&
        guard->generation == generation) {
        assert(guard->senders < UINT32_MAX);
        ++guard->senders;
        transport = guard->transport;
    }
    pthread_mutex_unlock(&guard->lock);
    return transport;
}

esp_transport_handle_t stratum_v1_transport_guard_acquire_session(stratum_v1_transport_guard_t *guard, uint32_t session)
{
    pthread_mutex_lock(&guard->lock);
    esp_transport_handle_t t = session && guard->session_generation == session && !guard->interrupted ? guard->transport : NULL;
    if (t) ++guard->senders;
    pthread_mutex_unlock(&guard->lock);
    return t;
}

// Commit voluntary retirement without interrupting an already-started frame.
// The coordinator owns the subsequent physical shutdown; no socket I/O here.
bool stratum_v1_transport_guard_seal_idle(stratum_v1_transport_guard_t *guard)
{
    pthread_mutex_lock(&guard->lock);
    bool idle = !guard->senders && !guard->interrupted && guard->transport;
    if (idle) {
        guard->interrupted = true;
        atomic_store_explicit(&guard->active_generation, 0, memory_order_release);
    }
    pthread_mutex_unlock(&guard->lock);
    return idle;
}

void stratum_v1_transport_guard_release(stratum_v1_transport_guard_t *guard)
{
    pthread_mutex_lock(&guard->lock);
    assert(guard->senders > 0);
    if (--guard->senders == 0) pthread_cond_broadcast(&guard->senders_drained);
    pthread_mutex_unlock(&guard->lock);
}

void stratum_v1_transport_guard_publish_locked(stratum_v1_transport_guard_t *guard,
                                               esp_transport_handle_t transport)
{
    assert(guard->transport == NULL && transport != NULL);
    if (++guard->generation == 0) {
        ++guard->generation; // Reserve zero for an inactive session.
    }
    guard->interrupted = false;
    guard->session_generation = guard->generation;
    guard->transport = transport;
    *guard->published_transport = transport;
    atomic_store_explicit(&guard->active_generation, guard->generation, memory_order_release);
}

uint32_t stratum_v1_transport_guard_advance_work_locked(stratum_v1_transport_guard_t *guard)
{
    if (guard->interrupted || guard->transport == NULL) return 0;
    if (++guard->generation == 0) ++guard->generation;
    atomic_store_explicit(&guard->active_generation, guard->generation, memory_order_release);
    return guard->generation;
}

esp_transport_handle_t stratum_v1_transport_guard_get_locked(stratum_v1_transport_guard_t *guard)
{
    return guard->interrupted ? NULL : guard->transport;
}

uint32_t stratum_v1_transport_guard_generation_locked(stratum_v1_transport_guard_t *guard)
{
    return guard->generation;
}

bool stratum_v1_transport_guard_matches_locked(stratum_v1_transport_guard_t *guard,
                                               uint32_t generation)
{
    return !guard->interrupted && guard->transport != NULL && guard->generation == generation;
}

bool stratum_v1_transport_guard_job_matches(const stratum_v1_transport_guard_t *guard,
                                            uint32_t generation)
{
    return generation != 0 &&
           atomic_load_explicit(&guard->active_generation, memory_order_acquire) == generation;
}

static void interrupt_locked(stratum_v1_transport_guard_t *guard)
{
    atomic_store_explicit(&guard->active_generation, 0, memory_order_release);
    if (guard->transport != NULL) {
        // Invalidate queued and active work before the receiver retires the
        // closed handle. Merely closing it leaves old jobs looking current.
        guard->interrupted = true;
        guard->generation++;
        // Wake an in-flight write or read. The handle remains live until the
        // owner retires it after all sender leases have drained.
        int socket = esp_transport_get_socket(guard->transport);
        if (socket >= 0) shutdown(socket, SHUT_RDWR);
    }
}
void stratum_v1_transport_guard_interrupt(stratum_v1_transport_guard_t *guard)
{
    pthread_mutex_lock(&guard->lock);
    interrupt_locked(guard);
    pthread_mutex_unlock(&guard->lock);
}

void stratum_v1_transport_guard_interrupt_work(stratum_v1_transport_guard_t *guard, uint32_t generation)
{
    pthread_mutex_lock(&guard->lock);
    if (stratum_v1_transport_guard_matches_locked(guard, generation)) interrupt_locked(guard);
    pthread_mutex_unlock(&guard->lock);
}

// Voluntary fresh channel request only for the exact, idle work epoch.
bool stratum_v1_transport_guard_interrupt_idle_work(stratum_v1_transport_guard_t *guard, uint32_t generation)
{
    pthread_mutex_lock(&guard->lock);
    bool idle = !guard->senders && stratum_v1_transport_guard_matches_locked(guard, generation);
    if (idle) interrupt_locked(guard);
    pthread_mutex_unlock(&guard->lock);
    return idle;
}

void stratum_v1_transport_guard_retire(stratum_v1_transport_guard_t *guard)
{
    pthread_mutex_lock(&guard->lock);
    atomic_store_explicit(&guard->active_generation, 0, memory_order_release);
    esp_transport_handle_t transport = guard->transport;
    guard->transport = NULL;
    *guard->published_transport = NULL;
    if (transport != NULL) {
        int socket = esp_transport_get_socket(transport);
        if (socket >= 0) shutdown(socket, SHUT_RDWR);
    }
    while (guard->senders != 0) pthread_cond_wait(&guard->senders_drained, &guard->lock);
    pthread_mutex_unlock(&guard->lock);
    if (transport != NULL) {
        esp_transport_close(transport);
        esp_transport_destroy(transport);
    }
}
