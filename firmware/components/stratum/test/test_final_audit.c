#include "unity.h"
#include "mining.h"
#include "utils.h"
#include "stratum_api.h"
#include "stratum_v1_transport.h"
#include "esp_transport_tcp.h"
#include <stdlib.h>
#include <string.h>
#include <math.h>

TEST_CASE("BM1370 header path matches full constructor", "[final-audit]")
{
    mining_notify notify = {.prev_block_hash="000102030405060708090a0b0c0d0e0f101112131415161718191a1b1c1d1e1f", .version=0x20000000, .ntime=12345, .target=0x1d00ffff};
    uint8_t root[32]; for(int i=0;i<32;i++)root[i]=i;
    bm_job fast, full;
    construct_bm_job_header(&notify,root,0x1fffe000,256,&fast);
    construct_bm_job(&notify,root,0x1fffe000,256,&full);
    TEST_ASSERT_EQUAL_UINT8(0,fast.num_midstates);
    TEST_ASSERT_EQUAL_UINT8(4,full.num_midstates);
    TEST_ASSERT_EQUAL_UINT32(full.version,fast.version);
    TEST_ASSERT_EQUAL_UINT32(full.version_mask,fast.version_mask);
    TEST_ASSERT_EQUAL_UINT32(full.target,fast.target);
    TEST_ASSERT_EQUAL_UINT32(full.ntime,fast.ntime);
    TEST_ASSERT_EQUAL_MEMORY(full.prev_block_hash,fast.prev_block_hash,32);
    TEST_ASSERT_EQUAL_MEMORY(full.merkle_root,fast.merkle_root,32);
    TEST_ASSERT_EQUAL_DOUBLE(test_nonce_value(&full,0x12345678,full.version),test_nonce_value(&fast,0x12345678,fast.version));
}
TEST_CASE("Checked hashes preserve known vector", "[final-audit]")
{
    uint8_t digest[32],expected[32];
    hex2bin("9595c9df90075148eb06860365df33584b75bff782a510c6cd4883a419833d50",expected,32);
    TEST_ASSERT_TRUE(double_sha256_bin_checked((const uint8_t*)"hello",5,digest));
    TEST_ASSERT_EQUAL_MEMORY(expected,digest,32);
    memset(digest,0xa5,32);TEST_ASSERT_FALSE(sha256_bin_checked(NULL,1,digest));
    for(int i=0;i<32;i++)TEST_ASSERT_EQUAL_HEX8(0xa5,digest[i]);
}
TEST_CASE("Merkle root rejects invalid counts and pointers", "[final-audit]")
{
    uint8_t h[32]={0},out[32];
    TEST_ASSERT_TRUE(calculate_merkle_root_hash(h,NULL,0,out));TEST_ASSERT_EQUAL_MEMORY(h,out,32);
    TEST_ASSERT_FALSE(calculate_merkle_root_hash(NULL,NULL,0,out));
    TEST_ASSERT_FALSE(calculate_merkle_root_hash(h,NULL,1,out));
    TEST_ASSERT_FALSE(calculate_merkle_root_hash(h,NULL,-1,out));
    TEST_ASSERT_FALSE(calculate_merkle_root_hash(h,NULL,33,out));
}
TEST_CASE("Notification owns its session parameters", "[final-audit]")
{
    mining_notify n={0}; char text[]="0123";
    TEST_ASSERT_TRUE(STRATUM_V1_bind_notification(&n,text,4,256,0x1fffe000));
    text[0]='a';TEST_ASSERT_EQUAL_STRING("0123",n.extranonce_snapshot);
    TEST_ASSERT_EQUAL_INT(4,n.extranonce_2_len);TEST_ASSERT_EQUAL_DOUBLE(256,n.pool_difficulty);
    TEST_ASSERT_EQUAL_HEX32(0x1fffe000,n.work_version_mask);
    TEST_ASSERT_FALSE(STRATUM_V1_bind_notification(&n,"",33,1,0));
    TEST_ASSERT_FALSE(STRATUM_V1_bind_notification(&n,"",4,NAN,0));
    TEST_ASSERT_EQUAL_STRING("0123",n.extranonce_snapshot);free(n.extranonce_snapshot);
}
TEST_CASE("Clean work epochs invalidate jobs without reconnecting", "[final-audit]")
{
    stratum_v1_transport_guard_t g;esp_transport_handle_t published=NULL;
    stratum_v1_transport_guard_init(&g,&published);
    esp_transport_handle_t t=esp_transport_tcp_init();TEST_ASSERT_NOT_NULL(t);
    stratum_v1_transport_guard_lock(&g);stratum_v1_transport_guard_publish_locked(&g,t);
    uint32_t old=g.generation,next=stratum_v1_transport_guard_advance_work_locked(&g);
    TEST_ASSERT_TRUE(next!=old);TEST_ASSERT_FALSE(stratum_v1_transport_guard_job_matches(&g,old));
    TEST_ASSERT_TRUE(stratum_v1_transport_guard_job_matches(&g,next));TEST_ASSERT_EQUAL_PTR(t,published);
    g.generation=UINT32_MAX;TEST_ASSERT_EQUAL_UINT32(1,stratum_v1_transport_guard_advance_work_locked(&g));
    stratum_v1_transport_guard_unlock(&g);stratum_v1_transport_guard_retire(&g);pthread_mutex_destroy(&g.lock);
}
TEST_CASE("Version masks require exactly eight hex characters", "[final-audit]")
{
    StratumApiV1Message m={0};
    const char *bad[]={"","g0000000","123456789","1234567","-0000001"};
    for(int i=0;i<5;i++){char line[200];snprintf(line,sizeof(line),"{\"method\":\"mining.set_version_mask\",\"params\":[\"%s\"]}",bad[i]);TEST_ASSERT_FALSE(STRATUM_V1_parse(&m,line));STRATUM_V1_reset_message(&m);}
    TEST_ASSERT_TRUE(STRATUM_V1_parse(&m,"{\"method\":\"mining.set_version_mask\",\"params\":[\"1fffe000\"]}"));
    TEST_ASSERT_EQUAL_HEX32(0x1fffe000,m.version_mask);STRATUM_V1_reset_message(&m);
}
TEST_CASE("Word conversions support unaligned and in-place buffers", "[final-audit]")
{
    uint8_t input[40],output[40];for(int i=0;i<40;i++)input[i]=i;
    for(int offset=0;offset<8;offset++){reverse_32bit_words(input+offset,output+offset);reverse_32bit_words(output+offset,output+offset);TEST_ASSERT_EQUAL_MEMORY(input+offset,output+offset,32);reverse_endianness_per_word(output+offset);reverse_endianness_per_word(output+offset);TEST_ASSERT_EQUAL_MEMORY(input+offset,output+offset,32);TEST_ASSERT_TRUE(le256todouble(input+offset)>0);}
}

#include "stratum_format.h"
#include "../../../main/tasks/mining_checkpoint.h"
#include "../../../main/tasks/fresh_work.h"

TEST_CASE("BIP310 updates preserve exactly representable queued headers", "[vex-cumulative]")
{
    uint32_t bits = 0;
    const uint32_t base = 0x20002000, hashed = 0x20006000;
    TEST_ASSERT_TRUE(stratum_version_for_submit(base, hashed, 0x00004000, &bits));
    TEST_ASSERT_EQUAL_HEX32(0x00004000, bits);
    TEST_ASSERT_EQUAL_HEX32(hashed, (base & ~0x00004000u) | bits);
    TEST_ASSERT_FALSE(stratum_version_for_submit(base, hashed, 0x00002000, &bits));
    TEST_ASSERT_TRUE(stratum_version_for_submit(base, base, 0, &bits));
    TEST_ASSERT_EQUAL_HEX32(0, bits);
}

TEST_CASE("SV1 unnegotiated and zero-mask submissions have distinct framing", "[vex-cumulative]")
{
    StratumApiV1Message msg = {0};
    TEST_ASSERT_TRUE(STRATUM_V1_parse(&msg, "{\"id\":1,\"result\":{\"version-rolling\":false}}"));
    TEST_ASSERT_FALSE(msg.response_success);
    STRATUM_V1_reset_message(&msg);
    TEST_ASSERT_TRUE(STRATUM_V1_parse(&msg, "{\"id\":1,\"result\":{\"version-rolling\":true,\"version-rolling.mask\":\"00000000\"}}"));
    TEST_ASSERT_TRUE(msg.response_success);
    TEST_ASSERT_EQUAL_HEX32(0, msg.version_mask);
    STRATUM_V1_reset_message(&msg);
    char out[256];
    TEST_ASSERT_TRUE(stratum_format_submit(out, sizeof(out), 16, "worker", "job", "", 0, 42, false, 0));
    TEST_ASSERT_NOT_NULL(strstr(out, ",\"0000002a\"]}"));
    TEST_ASSERT_TRUE(stratum_format_submit(out, sizeof(out), 16, "worker", "job", "", 0, 42, true, 0));
    TEST_ASSERT_NOT_NULL(strstr(out, ",\"0000002a\",\"00000000\"]}"));
}

TEST_CASE("Mining totals survive a torn retained best record", "[vex-cumulative]")
{
    retained_best_t slots[2] = {0};
    const uint64_t offset = UINT64_C(1) << 41;
    mining_best_note(slots, offset + 200);
    mining_best_note(slots, offset + 400);
    slots[0].value = offset + 900; // complement has not been written yet
    TEST_ASSERT_TRUE(mining_best_read(slots) == offset + 400);
    mining_best_note(slots, offset + 700);
    TEST_ASSERT_TRUE(mining_best_read(slots) == offset + 700);
}

TEST_CASE("Latency histogram separates median from a slow tail", "[vex-cumulative]")
{
    fresh_work_stats stats = {0};
    for (int i = 0; i < 98; ++i) fresh_work_record(&stats, 1, 101);
    for (int i = 0; i < 2; ++i) fresh_work_record(&stats, 1, 3001);
    TEST_ASSERT_TRUE(fresh_work_percentile_upper_us(&stats, 50) == 125);
    TEST_ASSERT_TRUE(fresh_work_percentile_upper_us(&stats, 99) == 3000);
}

TEST_CASE("Local latency bins separate nearby milliseconds and bound overflow", "[fresh-work]")
{
    fresh_work_stats stats = {0};
    for (int i = 0; i < 126; ++i) fresh_work_record(&stats, 1, 2002);
    fresh_work_record(&stats, 1, 2876);
    fresh_work_record(&stats, 1, 11046);
    TEST_ASSERT_TRUE(fresh_work_percentile_upper_us(&stats, 50) == 2125);
    TEST_ASSERT_TRUE(fresh_work_percentile_upper_us(&stats, 99) == 2875);
    TEST_ASSERT_TRUE(fresh_work_percentile_upper_us(&stats, 100) == 11045);
}

#include "mining_target.h"
TEST_CASE("regtest genesis is detected by the Gamma result hash and exact network target", "[candidate]")
{
    bm_job job={.version=1,.ntime=1296688602,.target=0x207fffff};
    const uint8_t merkle[32]={0x3b,0xa3,0xed,0xfd,0x7a,0x7b,0x12,0xb2,0x7a,0xc7,0x2c,0x3e,0x67,0x76,0x8f,0x61,0x7f,0xc8,0x1b,0xc3,0x88,0x8a,0x51,0x32,0x3a,0x9f,0xb8,0xaa,0x4b,0x1e,0x5e,0x4a};
    const uint8_t expected[32]={0x6,0x22,0x6e,0x46,0x11,0x1a,0xb,0x59,0xca,0xaf,0x12,0x60,0x43,0xeb,0x5b,0xbf,0x28,0xc3,0x4f,0x3a,0x5e,0x33,0x2a,0x1f,0xc7,0xb2,0xb7,0x3c,0xf1,0x88,0x91,0xf};
    uint8_t hash[32],target[32];
    reverse_32bit_words(merkle,job.merkle_root);
    TEST_ASSERT_TRUE(test_nonce_hash(&job,2,1,hash));
    TEST_ASSERT_EQUAL_HEX8_ARRAY(expected,hash,32);
    TEST_ASSERT_TRUE(mining_target_from_compact(job.target,target));
    TEST_ASSERT_TRUE(mining_hash_meets_target(hash,target));
    TEST_ASSERT_TRUE(mining_target_from_compact(0x1d00ffff,target));
    TEST_ASSERT_FALSE(mining_hash_meets_target(hash,target));
}
TEST_CASE("voluntary retirement cannot truncate a frame or reuse a retired control session", "[handoff]")
{
    stratum_v1_transport_guard_t g;
    esp_transport_handle_t live=NULL, t=esp_transport_tcp_init();
    TEST_ASSERT_NOT_NULL(t);
    stratum_v1_transport_guard_init(&g,&live);
    stratum_v1_transport_guard_lock(&g);
    stratum_v1_transport_guard_publish_locked(&g,t);
    uint32_t session=g.generation;
    uint32_t epoch=stratum_v1_transport_guard_advance_work_locked(&g);
    stratum_v1_transport_guard_unlock(&g);
    TEST_ASSERT_EQUAL_PTR(t,stratum_v1_transport_guard_acquire_session(&g,session));
    TEST_ASSERT_FALSE(stratum_v1_transport_guard_seal_idle(&g));
    stratum_v1_transport_guard_release(&g);
    TEST_ASSERT_TRUE(stratum_v1_transport_guard_seal_idle(&g));
    TEST_ASSERT_FALSE(stratum_v1_transport_guard_job_matches(&g,epoch));
    TEST_ASSERT_NULL(stratum_v1_transport_guard_acquire_session(&g,session));
    stratum_v1_transport_guard_retire(&g);
    pthread_cond_destroy(&g.senders_drained);pthread_mutex_destroy(&g.lock);
}
