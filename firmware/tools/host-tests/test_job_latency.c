#include "stratum_v1_transport.h"
#include <assert.h>
#include <inttypes.h>
#include <pthread.h>
#include <sched.h>
#include <stdatomic.h>
#include <stdio.h>
#include <time.h>
#include <unistd.h>

// Exercise the production guard, not a copy of the algorithm. Fake transport
// callbacks also verify that invalidation precedes close/destroy.
static stratum_v1_transport_guard_t guard;
static esp_transport_handle_t published;
static atomic_bool old_entered, old_done, stop_readers;
static atomic_uint_fast64_t reader_checks;
static uint32_t live_generation;
static uint64_t old_elapsed_ns, fast_elapsed_ns;
static unsigned closes, destroys;

static uint64_t now_ns(void)
{
    struct timespec t;
    assert(clock_gettime(CLOCK_MONOTONIC, &t) == 0);
    return (uint64_t)t.tv_sec * 1000000000ULL + t.tv_nsec;
}

int esp_transport_close(esp_transport_handle_t t)
{
    assert(t == (void *)42);
    assert(atomic_load(&guard.active_generation) == 0);
    ++closes;
    return 0;
}

int esp_transport_get_socket(esp_transport_handle_t t)
{
    assert(t == (void *)42);
    return -1;
}

int esp_transport_destroy(esp_transport_handle_t t)
{
    assert(t == (void *)42);
    assert(atomic_load(&guard.active_generation) == 0);
    ++destroys;
    return 0;
}

static void *fast_check(void *unused)
{
    (void)unused;
    uint64_t start = now_ns();
    for (unsigned i = 0; i < 1000000; ++i) {
        assert(stratum_v1_transport_guard_job_matches(&guard, live_generation));
        assert(!stratum_v1_transport_guard_job_matches(&guard, 0));
        assert(!stratum_v1_transport_guard_job_matches(&guard, live_generation + 1));
    }
    fast_elapsed_ns = now_ns() - start;
    return NULL;
}

static void *old_check(void *unused)
{
    (void)unused;
    uint64_t start = now_ns();
    atomic_store(&old_entered, true);
    stratum_v1_transport_guard_lock(&guard);
    assert(stratum_v1_transport_guard_matches_locked(&guard, live_generation));
    stratum_v1_transport_guard_unlock(&guard);
    old_elapsed_ns = now_ns() - start;
    atomic_store(&old_done, true);
    return NULL;
}

static void *reader(void *unused)
{
    (void)unused;
    uint64_t checks = 0;
    while (!atomic_load(&stop_readers)) {
        // Generation 1 was retired before the readers started and cannot
        // recur during this bounded stress run.
        assert(!stratum_v1_transport_guard_job_matches(&guard, 1));
        assert(!stratum_v1_transport_guard_job_matches(&guard, 0));
        uint32_t token = atomic_load(&guard.active_generation);
        (void)stratum_v1_transport_guard_job_matches(&guard, token);
        checks += 3;
    }
    atomic_fetch_add(&reader_checks, checks);
    return NULL;
}

int main(void)
{
    alarm(30); // Fail a blocking-check regression rather than hanging CI.
    stratum_v1_transport_guard_init(&guard, &published);
    assert(atomic_is_lock_free(&guard.active_generation));
    assert(!stratum_v1_transport_guard_job_matches(&guard, 0));
    assert(!stratum_v1_transport_guard_job_matches(&guard, 1));
    stratum_v1_transport_guard_lock(&guard);
    stratum_v1_transport_guard_publish_locked(&guard, (void *)42);
    live_generation = stratum_v1_transport_guard_generation_locked(&guard);
    pthread_t fast, old;
    assert(pthread_create(&fast, NULL, fast_check, NULL) == 0);
    // A slow share owns this same mutex. New checks must complete even while
    // the mutex remains held. No scheduler-dependent speed threshold here.
    assert(pthread_join(fast, NULL) == 0);
    assert(pthread_create(&old, NULL, old_check, NULL) == 0);
    while (!atomic_load(&old_entered)) sched_yield();
    struct timespec delay = { .tv_nsec = 250000000 };
    assert(nanosleep(&delay, NULL) == 0);
    assert(!atomic_load(&old_done));
    stratum_v1_transport_guard_unlock(&guard);
    assert(pthread_join(old, NULL) == 0);
    assert(atomic_load(&old_done));
    printf("HOST CONTROLLED CONTENTION: old check waited %.3f ms; "
           "3,000,000 nonblocking checks completed in %.3f ms while mutex held\n",
           old_elapsed_ns / 1e6, fast_elapsed_ns / 1e6);
    stratum_v1_transport_guard_retire(&guard);
    assert(!stratum_v1_transport_guard_job_matches(&guard, live_generation));

    pthread_t readers[4];
    for (unsigned i = 0; i < 4; ++i)
        assert(pthread_create(&readers[i], NULL, reader, NULL) == 0);
    for (unsigned i = 0; i < 100000; ++i) {
        stratum_v1_transport_guard_lock(&guard);
        stratum_v1_transport_guard_publish_locked(&guard, (void *)42);
        uint32_t generation = stratum_v1_transport_guard_generation_locked(&guard);
        assert(stratum_v1_transport_guard_job_matches(&guard, generation));
        assert(stratum_v1_transport_guard_matches_locked(&guard, generation));
        stratum_v1_transport_guard_unlock(&guard);
        if (i & 1) {
            stratum_v1_transport_guard_interrupt(&guard);
            assert(!stratum_v1_transport_guard_job_matches(&guard, generation));
            stratum_v1_transport_guard_lock(&guard);
            assert(stratum_v1_transport_guard_get_locked(&guard) == NULL);
            assert(!stratum_v1_transport_guard_matches_locked(&guard, generation));
            stratum_v1_transport_guard_unlock(&guard);
        }
        stratum_v1_transport_guard_retire(&guard);
        assert(!stratum_v1_transport_guard_job_matches(&guard, generation));
    }
    atomic_store(&stop_readers, true);
    for (unsigned i = 0; i < 4; ++i) assert(pthread_join(readers[i], NULL) == 0);
    assert(destroys == 100001 && closes == 100001);
    assert(atomic_load(&reader_checks) > 0);

    // Test zero reservation at generation rollover. This does not claim to
    // eliminate the finite 32-bit ABA horizon after billions of reconnects.
    stratum_v1_transport_guard_lock(&guard);
    guard.generation = UINT32_MAX;
    stratum_v1_transport_guard_publish_locked(&guard, (void *)42);
    assert(stratum_v1_transport_guard_generation_locked(&guard) == 1);
    assert(stratum_v1_transport_guard_job_matches(&guard, 1));
    assert(!stratum_v1_transport_guard_job_matches(&guard, 0));
    stratum_v1_transport_guard_unlock(&guard);
    stratum_v1_transport_guard_interrupt(&guard);
    assert(!stratum_v1_transport_guard_job_matches(&guard, 1));
    stratum_v1_transport_guard_retire(&guard);
    assert(pthread_cond_destroy(&guard.senders_drained) == 0);
    assert(pthread_mutex_destroy(&guard.lock) == 0);
    alarm(0);
    printf("PASS: 100,000 publish/retire cycles, 50,000 interrupts, "
           "4 concurrent readers, %" PRIuFAST64 " reader checks; inactive/wrong/retired/rollover tokens\n",
           atomic_load(&reader_checks));
    return 0;
}
