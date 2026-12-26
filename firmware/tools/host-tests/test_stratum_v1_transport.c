#include "stratum_v1_transport.h"
#include <assert.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <time.h>

static atomic_int closes, destroys, in_share, finish_share, retiring, interrupting;
static stratum_v1_transport_guard_t guard;
static esp_transport_handle_t published;
int esp_transport_close(esp_transport_handle_t t) { assert(t==(void *)42); atomic_fetch_add(&closes,1); return 0; }
int esp_transport_destroy(esp_transport_handle_t t) { assert(t==(void *)42); assert(atomic_load(&in_share)==0); atomic_fetch_add(&destroys,1); return 0; }
int esp_transport_get_socket(esp_transport_handle_t t) { assert(t==(void *)42); return -1; }
static void *share(void *unused) {
    (void)unused;
    uint32_t generation = stratum_v1_transport_guard_generation_locked(&guard);
    assert(stratum_v1_transport_guard_acquire(&guard,generation)==(void *)42);
    atomic_store(&in_share,1);
    while (!atomic_load(&finish_share)) { struct timespec ts={0,1000000}; nanosleep(&ts,NULL); }
    atomic_store(&in_share,0);
    stratum_v1_transport_guard_release(&guard);
    return NULL;
}
static void *retire(void *unused) {
    (void)unused;
    atomic_store(&retiring,1);
    stratum_v1_transport_guard_retire(&guard);
    return NULL;
}
static void *interrupt_pool(void *unused) {
    (void)unused;
    atomic_store(&interrupting,1);
    stratum_v1_transport_guard_interrupt(&guard);
    return NULL;
}
int main(void) {
    stratum_v1_transport_guard_init(&guard,&published);
    stratum_v1_transport_guard_interrupt(&guard);
    assert(atomic_load(&closes)==0);
    stratum_v1_transport_guard_lock(&guard);
    stratum_v1_transport_guard_publish_locked(&guard,(void *)42);
    uint32_t first_generation = stratum_v1_transport_guard_generation_locked(&guard);
    assert(stratum_v1_transport_guard_matches_locked(&guard,first_generation));
    stratum_v1_transport_guard_unlock(&guard);
    assert(published==(void *)42);
    pthread_t a,b;
    pthread_create(&a,NULL,share,NULL);
    while (!atomic_load(&in_share)) { struct timespec ts={0,1000000}; nanosleep(&ts,NULL); }
    pthread_create(&b,NULL,retire,NULL);
    while (!atomic_load(&retiring)) { struct timespec ts={0,1000000}; nanosleep(&ts,NULL); }
    assert(atomic_load(&destroys)==0);
    atomic_store(&finish_share,1);
    pthread_join(a,NULL); pthread_join(b,NULL);
    assert(published==NULL && atomic_load(&closes)==1 && atomic_load(&destroys)==1);
    stratum_v1_transport_guard_lock(&guard);
    assert(!stratum_v1_transport_guard_matches_locked(&guard,first_generation));
    stratum_v1_transport_guard_unlock(&guard);
    stratum_v1_transport_guard_retire(&guard);
    assert(atomic_load(&destroys)==1);
    stratum_v1_transport_guard_lock(&guard);
    stratum_v1_transport_guard_publish_locked(&guard,(void *)42);
    uint32_t second_generation = stratum_v1_transport_guard_generation_locked(&guard);
    assert(second_generation != first_generation);
    assert(!stratum_v1_transport_guard_matches_locked(&guard,first_generation));
    assert(stratum_v1_transport_guard_matches_locked(&guard,second_generation));
    stratum_v1_transport_guard_unlock(&guard);
    assert(!stratum_v1_transport_guard_acquire_session(&guard, first_generation));
    atomic_store(&finish_share,0);
    pthread_create(&a,NULL,share,NULL);
    while (!atomic_load(&in_share)) { struct timespec ts={0,1000000}; nanosleep(&ts,NULL); }
    assert(!stratum_v1_transport_guard_interrupt_idle_work(&guard,second_generation));
    pthread_create(&b,NULL,interrupt_pool,NULL);
    while (!atomic_load(&interrupting)) { struct timespec ts={0,1000000}; nanosleep(&ts,NULL); }
    assert(atomic_load(&closes)==1 && atomic_load(&destroys)==1);
    atomic_store(&finish_share,1);
    pthread_join(a,NULL); pthread_join(b,NULL);
    assert(atomic_load(&closes)==1 && atomic_load(&destroys)==1);
    stratum_v1_transport_guard_lock(&guard);
    assert(!stratum_v1_transport_guard_matches_locked(&guard,second_generation));
    assert(!stratum_v1_transport_guard_matches_locked(&guard,stratum_v1_transport_guard_generation_locked(&guard)));
    assert(stratum_v1_transport_guard_get_locked(&guard)==NULL);
    stratum_v1_transport_guard_unlock(&guard);
    stratum_v1_transport_guard_retire(&guard);
    assert(atomic_load(&closes)==2 && atomic_load(&destroys)==2);
    stratum_v1_transport_guard_lock(&guard);
    stratum_v1_transport_guard_publish_locked(&guard,(void *)42);
    uint32_t third_generation = stratum_v1_transport_guard_generation_locked(&guard);
    stratum_v1_transport_guard_unlock(&guard);
    assert(!stratum_v1_transport_guard_interrupt_idle_work(&guard,second_generation));
    assert(stratum_v1_transport_guard_interrupt_idle_work(&guard,third_generation));
    assert(!stratum_v1_transport_guard_job_matches(&guard,third_generation));
    stratum_v1_transport_guard_retire(&guard);
    puts("PASS: connect publish, in-flight share vs teardown, pool interrupt, repeated retire/reconnect");
    return 0;
}
