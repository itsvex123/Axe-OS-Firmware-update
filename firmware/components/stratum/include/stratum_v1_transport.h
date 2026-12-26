#pragma once

#include <pthread.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdatomic.h>
#include "esp_transport.h"

// The pool task owns the transport. A sender may hold a short-lived lease;
// retirement invalidates the session and waits for all leases before destroy.
typedef struct {
    pthread_mutex_t lock;
    pthread_cond_t senders_drained;
    unsigned senders;
    esp_transport_handle_t transport;
    esp_transport_handle_t *published_transport;
    uint32_t generation;
    uint32_t session_generation; // stable across clean jobs
    bool interrupted;
    // V1 wire state belongs to the published socket; the user string is
    // borrowed from the immutable boot pool configuration.
    const char *v1_submit_user;
    bool v1_version_rolling;
    _Atomic uint32_t v1_version_mask;
    // Read-only job validity token. Zero is inactive. This is never a lease
    // on the transport; sends must still hold lock and revalidate generation.
    _Atomic uint32_t active_generation;
} stratum_v1_transport_guard_t;

void stratum_v1_transport_guard_init(stratum_v1_transport_guard_t *guard,
                                     esp_transport_handle_t *published_transport);
void stratum_v1_transport_guard_lock(stratum_v1_transport_guard_t *guard);
void stratum_v1_transport_guard_unlock(stratum_v1_transport_guard_t *guard);
// A lease pins the transport lifetime without holding the mutex over I/O.
// Returns NULL if the work epoch has already been invalidated.
esp_transport_handle_t stratum_v1_transport_guard_acquire(stratum_v1_transport_guard_t *guard,
                                                           uint32_t generation);
esp_transport_handle_t stratum_v1_transport_guard_acquire_session(stratum_v1_transport_guard_t *guard, uint32_t session);
bool stratum_v1_transport_guard_seal_idle(stratum_v1_transport_guard_t *guard);
void stratum_v1_transport_guard_release(stratum_v1_transport_guard_t *guard);
// Requires the guard lock. The pool must have completed TCP/TLS connection.
void stratum_v1_transport_guard_publish_locked(stratum_v1_transport_guard_t *guard,
                                               esp_transport_handle_t transport);
// Requires the guard lock. A non-NULL result stays valid until unlock.
esp_transport_handle_t stratum_v1_transport_guard_get_locked(stratum_v1_transport_guard_t *guard);
uint32_t stratum_v1_transport_guard_generation_locked(stratum_v1_transport_guard_t *guard);
bool stratum_v1_transport_guard_matches_locked(stratum_v1_transport_guard_t *guard,
                                               uint32_t generation);
// Nonblocking snapshot for work generation only. Never access the transport
// using this result: retirement may start immediately after the check.
bool stratum_v1_transport_guard_job_matches(const stratum_v1_transport_guard_t *guard,
                                            uint32_t generation);
void stratum_v1_transport_guard_interrupt(stratum_v1_transport_guard_t *guard);
void stratum_v1_transport_guard_interrupt_work(stratum_v1_transport_guard_t *guard, uint32_t generation);
bool stratum_v1_transport_guard_interrupt_idle_work(stratum_v1_transport_guard_t *guard, uint32_t generation);
void stratum_v1_transport_guard_retire(stratum_v1_transport_guard_t *guard);

// Advance work epoch without replacing the connection. Requires guard lock.
uint32_t stratum_v1_transport_guard_advance_work_locked(stratum_v1_transport_guard_t *guard);
