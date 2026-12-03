#include <string.h>
#include <stdio.h>
#include <limits.h>
#include "mining.h"
#include "stratum_api.h"
#include "utils.h"
#include "psa/crypto.h"

void free_bm_job(bm_job *job)
{
    free(job->jobid);
    free(job->extranonce2);
    free(job);
}

static bool finish_coinbase_hash(psa_hash_operation_t *op, uint8_t dest[32])
{
    uint8_t first[32], second[32]; size_t length = 0;
    if (psa_hash_finish(op, first, sizeof(first), &length) != PSA_SUCCESS || length != 32) return false;
    if (psa_hash_compute(PSA_ALG_SHA_256, first, 32, second, 32, &length) != PSA_SUCCESS || length != 32) return false;
    memcpy(dest, second, 32); return true;
}
static int coinbase_hex_digit(unsigned char c)
{
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}
bool calculate_coinbase_tx_hash(const char *coinbase_1, const char *coinbase_2, const char *extranonce, const char *extranonce_2, uint8_t dest[32])
{
    const char *parts[] = {coinbase_1, extranonce, extranonce_2, coinbase_2};
    if (!dest) return false;
    for (size_t i = 0; i < 4; i++) if (!parts[i]) return false;
    psa_hash_operation_t op = PSA_HASH_OPERATION_INIT;
    bool ok = false;
    if (psa_hash_setup(&op, PSA_ALG_SHA_256) != PSA_SUCCESS) goto cleanup;
    uint8_t chunk[64];
    for (size_t i = 0; i < 4; i++) {
        const char *p = parts[i];
        while (*p) {
            size_t used = 0;
            while (*p && used < sizeof(chunk)) {
                int hi = coinbase_hex_digit((unsigned char)p[0]);
                if (hi < 0 || !p[1]) goto cleanup;
                int lo = coinbase_hex_digit((unsigned char)p[1]);
                if (lo < 0) goto cleanup;
                chunk[used++] = (uint8_t)((hi << 4) | lo); p += 2;
            }
            if (psa_hash_update(&op, chunk, used) != PSA_SUCCESS) goto cleanup;
        }
    }
    ok = finish_coinbase_hash(&op, dest);
cleanup:
    psa_hash_abort(&op); return ok;
}
bool calculate_coinbase_tx_hash_bin(const uint8_t *prefix, size_t prefix_len,
                                    const uint8_t *extranonce_prefix, size_t ep_len,
                                    const uint8_t *extranonce_2, size_t e2_len,
                                    const uint8_t *suffix, size_t suffix_len, uint8_t dest[32])
{
    const uint8_t *parts[] = {prefix, extranonce_prefix, extranonce_2, suffix};
    const size_t lengths[] = {prefix_len, ep_len, e2_len, suffix_len};
    size_t total = 0;
    if (!dest) return false;
    for (size_t i = 0; i < 4; i++) {
        if ((!parts[i] && lengths[i]) || lengths[i] > SIZE_MAX - total) return false;
        total += lengths[i];
    }
#if SIZE_MAX > UINT64_MAX / 8
    if (total > UINT64_MAX / 8) return false;
#endif
    psa_hash_operation_t op = PSA_HASH_OPERATION_INIT; bool ok = false;
    if (psa_hash_setup(&op, PSA_ALG_SHA_256) != PSA_SUCCESS) goto cleanup;
    for (size_t i = 0; i < 4; i++) {
        if (lengths[i] && psa_hash_update(&op, parts[i], lengths[i]) != PSA_SUCCESS) goto cleanup;
    }
    ok = finish_coinbase_hash(&op, dest);
cleanup:
    psa_hash_abort(&op); return ok;
}

bool calculate_merkle_root_hash(const uint8_t coinbase_tx_hash[32], const uint8_t merkle_branches[][32], const int num_merkle_branches, uint8_t dest[32])
{
    if (!coinbase_tx_hash || !dest || num_merkle_branches < 0 ||
        num_merkle_branches > MAX_MERKLE_BRANCHES || (!merkle_branches && num_merkle_branches)) return false;
    uint8_t both_merkles[64];
    memcpy(both_merkles, coinbase_tx_hash, 32);
    for (int i = 0; i < num_merkle_branches; i++) {
        memcpy(both_merkles + 32, merkle_branches[i], 32);
        if (!double_sha256_bin_checked(both_merkles, 64, both_merkles)) return false;
    }

    memcpy(dest, both_merkles, 32);
    return true;
}

// take a mining_notify struct with ascii hex strings and convert it to a bm_job struct
void construct_bm_job_header(mining_notify *params, const uint8_t merkle_root[32], const uint32_t version_mask, const double difficulty, bm_job *new_job)
{
    *new_job = (bm_job){0};
    new_job->version_mask = version_mask;
    new_job->version = params->version;
    new_job->target = params->target;
    new_job->ntime = params->ntime;
    new_job->starting_nonce = 0;
    new_job->pool_diff = difficulty;
    reverse_32bit_words(merkle_root, new_job->merkle_root);

    uint8_t prev_block_hash[32];
    hex2bin(params->prev_block_hash, prev_block_hash, 32);
    reverse_endianness_per_word(prev_block_hash);
    reverse_32bit_words(prev_block_hash, new_job->prev_block_hash);

}

void calculate_job_midstates(bm_job *new_job)
{
    uint32_t version_mask = new_job->version_mask;
    uint8_t prev_block_hash[32], merkle_root[32], midstate_data[64];
    reverse_32bit_words(new_job->prev_block_hash, prev_block_hash);
    reverse_32bit_words(new_job->merkle_root, merkle_root);

    // copy 64 bytes header data into midstate (and deal with endianess)
    memcpy(midstate_data, &new_job->version, 4);      // copy version
    memcpy(midstate_data + 4, prev_block_hash, 32);   // copy prev_block_hash
    memcpy(midstate_data + 36, merkle_root, 28);      // copy merkle_root

    uint8_t midstate[32];
    midstate_sha256_bin(midstate_data, 64, midstate); // make the midstate hash
    reverse_32bit_words(midstate, new_job->midstate); // reverse the midstate words for the BM job packet

    if (version_mask != 0)
    {
        uint32_t rolled_version = increment_bitmask(new_job->version, version_mask);
        memcpy(midstate_data, &rolled_version, 4);
        midstate_sha256_bin(midstate_data, 64, midstate);
        reverse_32bit_words(midstate, new_job->midstate1);

        rolled_version = increment_bitmask(rolled_version, version_mask);
        memcpy(midstate_data, &rolled_version, 4);
        midstate_sha256_bin(midstate_data, 64, midstate);
        reverse_32bit_words(midstate, new_job->midstate2);

        rolled_version = increment_bitmask(rolled_version, version_mask);
        memcpy(midstate_data, &rolled_version, 4);
        midstate_sha256_bin(midstate_data, 64, midstate);
        reverse_32bit_words(midstate, new_job->midstate3);
        new_job->num_midstates = 4;
    }
    else
    {
        new_job->num_midstates = 1;
    }
}

void construct_bm_job(mining_notify *params, const uint8_t merkle_root[32], uint32_t version_mask,
                      double difficulty, bm_job *new_job)
{
    construct_bm_job_header(params, merkle_root, version_mask, difficulty, new_job);
    calculate_job_midstates(new_job);
}

void extranonce_2_generate(uint64_t extranonce_2, uint32_t length, char dest[static length * 2 + 1])
{
    static const char hex[] = "0123456789abcdef";
    for (uint32_t i = 0; i < length; i++) {
        uint8_t byte = i < sizeof(extranonce_2) ? (uint8_t)(extranonce_2 >> (i * 8)) : 0;
        dest[2 * i] = hex[byte >> 4]; dest[2 * i + 1] = hex[byte & 15];
    }
    dest[2 * length] = '\0';
}

double hash_to_pdiff(const uint8_t hash[32])
{
    double s64 = le256todouble(hash);
    if (s64 == 0.0) return (double)UINT32_MAX;
    return truediffone / s64;
}

///////cgminer nonce testing
/* testing a nonce and return the diff - 0 means invalid */
bool test_nonce_hash(const bm_job *job, uint32_t nonce, uint32_t rolled_version, uint8_t hash_result[32])
{
    uint8_t header[80];

    // copy data from job to header
    memcpy(header, &rolled_version, 4);
    reverse_32bit_words(job->prev_block_hash, header + 4);
    reverse_32bit_words(job->merkle_root, header + 36);
    memcpy(header + 68, &job->ntime, 4);
    memcpy(header + 72, &job->target, 4);
    memcpy(header + 76, &nonce, 4);

    return double_sha256_bin_checked(header, 80, hash_result);
}

double test_nonce_value(const bm_job *job, uint32_t nonce, uint32_t rolled_version)
{
    uint8_t hash[32];
    return test_nonce_hash(job, nonce, rolled_version, hash) ? hash_to_pdiff(hash) : 0.0;
}
