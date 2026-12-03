#include "unity.h"
#include "esp_transport_tcp.h"
#include "stratum_v1_transport.h"

TEST_CASE("V1 job checks work with transport mutex held", "[stratum]")
{
    stratum_v1_transport_guard_t guard;
    esp_transport_handle_t published = NULL;
    stratum_v1_transport_guard_init(&guard, &published);
    TEST_ASSERT_EQUAL_UINT32(0, (uintptr_t)&guard.active_generation % 4);
    TEST_ASSERT_FALSE(stratum_v1_transport_guard_job_matches(&guard, 0));
    TEST_ASSERT_FALSE(stratum_v1_transport_guard_job_matches(&guard, 1));
    esp_transport_handle_t transport = esp_transport_tcp_init();
    TEST_ASSERT_NOT_NULL(transport);
    stratum_v1_transport_guard_lock(&guard);
    stratum_v1_transport_guard_publish_locked(&guard, transport);
    uint32_t generation = stratum_v1_transport_guard_generation_locked(&guard);
    // Holding the mutex models an in-flight send: no recursive locking is
    // needed for job checks. A blocking regression hangs and fails CI timeout.
    for (unsigned i = 0; i < 10000; ++i) {
        TEST_ASSERT_TRUE(stratum_v1_transport_guard_job_matches(&guard, generation));
        TEST_ASSERT_FALSE(stratum_v1_transport_guard_job_matches(&guard, 0));
        TEST_ASSERT_FALSE(stratum_v1_transport_guard_job_matches(&guard, generation + 1));
    }
    stratum_v1_transport_guard_unlock(&guard);
    stratum_v1_transport_guard_retire(&guard);
    TEST_ASSERT_FALSE(stratum_v1_transport_guard_job_matches(&guard, generation));
    TEST_ASSERT_NULL(published);
    pthread_mutex_destroy(&guard.lock);
}

TEST_CASE("V1 interrupt reconnect and rollover reject inactive job tokens", "[stratum]")
{
    stratum_v1_transport_guard_t guard;
    esp_transport_handle_t published = NULL;
    stratum_v1_transport_guard_init(&guard, &published);
    uint32_t previous = 0;
    for (unsigned i = 0; i < 100; ++i) {
        esp_transport_handle_t transport = esp_transport_tcp_init();
        TEST_ASSERT_NOT_NULL(transport);
        stratum_v1_transport_guard_lock(&guard);
        stratum_v1_transport_guard_publish_locked(&guard, transport);
        uint32_t generation = stratum_v1_transport_guard_generation_locked(&guard);
        TEST_ASSERT_TRUE(stratum_v1_transport_guard_job_matches(&guard, generation));
        TEST_ASSERT_FALSE(stratum_v1_transport_guard_job_matches(&guard, previous));
        stratum_v1_transport_guard_unlock(&guard);
        stratum_v1_transport_guard_interrupt(&guard);
        TEST_ASSERT_FALSE(stratum_v1_transport_guard_job_matches(&guard, generation));
        stratum_v1_transport_guard_lock(&guard);
        TEST_ASSERT_NULL(stratum_v1_transport_guard_get_locked(&guard));
        TEST_ASSERT_FALSE(stratum_v1_transport_guard_matches_locked(&guard, generation));
        stratum_v1_transport_guard_unlock(&guard);
        stratum_v1_transport_guard_retire(&guard);
        previous = generation;
    }
    esp_transport_handle_t transport = esp_transport_tcp_init();
    TEST_ASSERT_NOT_NULL(transport);
    stratum_v1_transport_guard_lock(&guard);
    guard.generation = UINT32_MAX;
    stratum_v1_transport_guard_publish_locked(&guard, transport);
    TEST_ASSERT_EQUAL_UINT32(1, stratum_v1_transport_guard_generation_locked(&guard));
    TEST_ASSERT_TRUE(stratum_v1_transport_guard_job_matches(&guard, 1));
    TEST_ASSERT_FALSE(stratum_v1_transport_guard_job_matches(&guard, 0));
    stratum_v1_transport_guard_unlock(&guard);
    stratum_v1_transport_guard_retire(&guard);
    TEST_ASSERT_FALSE(stratum_v1_transport_guard_job_matches(&guard, 1));
    pthread_mutex_destroy(&guard.lock);
}
