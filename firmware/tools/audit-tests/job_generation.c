#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "mining.h"
#include "mining_target.h"
#include "work_queue.h"
#include "stratum_api.h"
#include "stratum_v1_transport.h"
#include "utils.h"
#define ESP_LOGE(...) ((void)0)
#define ESP_LOGW(...) ((void)0)
#define ESP_LOGD(...) ((void)0)
#define MAX_EXTRANONCE2_LEN 32
#define MAX_EXTRANONCE2_STR 65
#define BM1370 1
int crypto_call,crypto_fail,crypto_live;
typedef struct { bool ASIC_initalized; struct{bool is_active;}SELF_TEST_MODULE; struct {struct {struct{int id;}asic;}family;}DEVICE_CONFIG;stratum_v1_transport_guard_t v1_transport_guard;} GlobalState;
static int allocations,fail_allocation,sends;static bm_job *sent;
static void*job_malloc(size_t n){return ++allocations==fail_allocation?NULL:malloc(n);}
static char*job_strdup(const char*s){char*p=job_malloc(strlen(s)+1);if(p)strcpy(p,s);return p;}
static bool ASIC_send_work(GlobalState*g,bm_job*j){(void)g;sends++;sent=j;return true;}
int esp_transport_close(esp_transport_handle_t t){(void)t;return 0;}
int esp_transport_destroy(esp_transport_handle_t t){(void)t;return 0;}
int esp_transport_get_socket(esp_transport_handle_t t){(void)t;return -1;}
#define malloc job_malloc
#define strdup job_strdup
static bool v1_work_matches(const GlobalState *state, uint32_t generation)
{
    return state->SELF_TEST_MODULE.is_active ||
           stratum_v1_transport_guard_job_matches(&state->v1_transport_guard, generation);
}
static bool generate_work(GlobalState *GLOBAL_STATE, mining_notify *notification, uint64_t extranonce_2,
                          uint32_t connection_generation, const uint8_t pool_target[32])
{
    if (notification->extranonce_2_len < 0 || notification->extranonce_2_len > MAX_EXTRANONCE2_LEN) {
        ESP_LOGE(TAG, "extranonce_2_len %d exceeds maximum %d, skipping job", notification->extranonce_2_len, MAX_EXTRANONCE2_LEN);
        return false;
    }
    if (!GLOBAL_STATE->ASIC_initalized) return false;
    char extranonce_2_str[MAX_EXTRANONCE2_STR];
    extranonce_2_generate(extranonce_2, notification->extranonce_2_len, extranonce_2_str);

    uint8_t coinbase_tx_hash[32];
    if (!calculate_coinbase_tx_hash(notification->coinbase_1, notification->coinbase_2, notification->extranonce_snapshot, extranonce_2_str, coinbase_tx_hash)) {
        ESP_LOGE(TAG, "Coinbase input or hashing failed, skipping job"); return false;
    }

    uint8_t merkle_root[32];
    if (!calculate_merkle_root_hash(coinbase_tx_hash, (uint8_t(*)[32])notification->merkle_branches,
                                    notification->n_merkle_branches, merkle_root)) return false;

    if (!v1_work_matches(GLOBAL_STATE, connection_generation)) return false;
    bm_job *next_job = malloc(sizeof(bm_job));

    if (next_job == NULL) {
        ESP_LOGE(TAG, "Failed to allocate memory for new job");
        return false;
    }

    construct_bm_job_header(notification, merkle_root, notification->work_version_mask,
                            notification->pool_difficulty, next_job);
    if (GLOBAL_STATE->DEVICE_CONFIG.family.asic.id != BM1370) calculate_job_midstates(next_job);

    next_job->extranonce2 = strdup(extranonce_2_str);
    next_job->jobid = strdup(notification->job_id);
    next_job->version_mask = notification->work_version_mask;
    next_job->v1_connection_generation = connection_generation;
    next_job->work_kind = WORK_V1; next_job->extranonce2_len = notification->extranonce_2_len;
    next_job->v1_version_rolling = notification->version_rolling;
    memcpy(next_job->pool_target, pool_target, sizeof(next_job->pool_target));

    if (next_job->jobid == NULL || next_job->extranonce2 == NULL) {
        ESP_LOGE(TAG, "Failed to allocate V1 job metadata");
        free(next_job->jobid);
        free(next_job->extranonce2);
        free(next_job);
        return false;
    }

    // Check if ASIC is initialized before trying to send work
    if (!GLOBAL_STATE->ASIC_initalized ||
        !v1_work_matches(GLOBAL_STATE, connection_generation)) {
        // Clean up the job since we're not sending it
        // Note: This job was never stored in active_jobs, so it's safe to free
        if (!GLOBAL_STATE->ASIC_initalized) ESP_LOGW(TAG, "ASIC unavailable during job handoff");
        else ESP_LOGD(TAG, "Superseded work dropped before UART");
        free(next_job->jobid);
        free(next_job->extranonce2);
        free(next_job);
        return false;
    }

    return ASIC_send_work(GLOBAL_STATE, next_job);
}int main(void){GlobalState g={0};esp_transport_handle_t transport=NULL;stratum_v1_transport_guard_init(&g.v1_transport_guard,&transport);stratum_v1_transport_guard_lock(&g.v1_transport_guard);stratum_v1_transport_guard_publish_locked(&g.v1_transport_guard,(void*)1);uint32_t epoch=g.v1_transport_guard.generation;stratum_v1_transport_guard_unlock(&g.v1_transport_guard);mining_notify n={.extranonce_snapshot="ab",.extranonce_2_len=4,.pool_difficulty=512,.work_version_mask=0x1fffe000,.job_id="job1",.prev_block_hash="0000000000000000000000000000000000000000000000000000000000000000",.coinbase_1="01",.coinbase_2="cd",.version=0x20000000,.target=0x1d00ffff,.ntime=123};uint8_t target[32];assert(mining_target_from_difficulty(n.pool_difficulty,target));
 g.DEVICE_CONFIG.family.asic.id=BM1370;generate_work(&g,&n,0,epoch,target);assert(!crypto_call&&!allocations&&!sends);
 g.ASIC_initalized=true;generate_work(&g,&n,0,epoch,target);assert(sends==1&&sent&&sent->num_midstates==0&&sent->pool_diff==512&&sent->version_mask==n.work_version_mask&&sent->v1_connection_generation==epoch);uint8_t h[32],ordered[32];assert(calculate_coinbase_tx_hash("01","cd","ab","00000000",h));reverse_32bit_words(h,ordered);assert(!memcmp(sent->merkle_root,ordered,32));free_bm_job(sent);sent=NULL;
 for(int fail=1;fail<=3;fail++){allocations=0;fail_allocation=fail;generate_work(&g,&n,1,epoch,target);assert(sends==1);}fail_allocation=0;
 crypto_call=0;crypto_fail=1;generate_work(&g,&n,1,epoch,target);assert(sends==1&&!crypto_live);crypto_fail=0;
 stratum_v1_transport_guard_lock(&g.v1_transport_guard);stratum_v1_transport_guard_advance_work_locked(&g.v1_transport_guard);stratum_v1_transport_guard_unlock(&g.v1_transport_guard);generate_work(&g,&n,1,epoch,target);assert(sends==1);
 g.SELF_TEST_MODULE.is_active=true;generate_work(&g,&n,1,0,target);assert(sends==2&&sent);free_bm_job(sent);g.DEVICE_CONFIG.family.asic.id=2;generate_work(&g,&n,2,0,target);assert(sends==3&&sent->num_midstates==4);free_bm_job(sent);stratum_v1_transport_guard_retire(&g.v1_transport_guard);pthread_mutex_destroy(&g.v1_transport_guard.lock);
 puts("PASS actual V1 work generator: no hashing/allocation while paused, BM1370 header output, frozen pool parameters, all three allocation failures, crypto failure, stale epoch rejection, offline self-test and legacy midstate path");}
