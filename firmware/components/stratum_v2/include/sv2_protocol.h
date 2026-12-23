#ifndef SV2_PROTOCOL_H
#define SV2_PROTOCOL_H

#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>

// Frame header size (extension_type[2] + msg_type[1] + msg_length[3])
#define SV2_FRAME_HEADER_SIZE 6

// Common message types
#define SV2_MSG_SETUP_CONNECTION                        0x00
#define SV2_MSG_SETUP_CONNECTION_SUCCESS                0x01
#define SV2_MSG_SETUP_CONNECTION_ERROR                  0x02

// Mining protocol message types (values from SV2 spec / SRI reference)
#define SV2_MSG_OPEN_STANDARD_MINING_CHANNEL            0x10
#define SV2_MSG_OPEN_STANDARD_MINING_CHANNEL_SUCCESS    0x11
#define SV2_MSG_OPEN_MINING_CHANNEL_ERROR               0x12
#define SV2_MSG_OPEN_EXTENDED_MINING_CHANNEL            0x13
#define SV2_MSG_OPEN_EXTENDED_MINING_CHANNEL_SUCCESS    0x14
#define SV2_MSG_NEW_MINING_JOB                          0x15
#define SV2_MSG_CLOSE_CHANNEL                           0x18
#define SV2_MSG_SET_EXTRANONCE_PREFIX                   0x19
#define SV2_MSG_NEW_EXTENDED_MINING_JOB                 0x1f
#define SV2_MSG_SUBMIT_SHARES_STANDARD                  0x1a
#define SV2_MSG_SUBMIT_SHARES_EXTENDED                  0x1b
#define SV2_MSG_SUBMIT_SHARES_SUCCESS                   0x1c
#define SV2_MSG_SUBMIT_SHARES_ERROR                     0x1d
#define SV2_MSG_SET_NEW_PREV_HASH                       0x20
#define SV2_MSG_SET_TARGET                              0x21
#define SV2_MSG_SET_GROUP_CHANNEL                       0x25

#define SV2_MAX_MERKLE_BRANCHES 20

// Extension type flag for channel messages
#define SV2_CHANNEL_MSG_FLAG 0x8000
#define SV2_SETUP_CLIENT_REQUIRES_STANDARD_JOBS 0x01u
#define SV2_SETUP_SERVER_REQUIRES_FIXED_VERSION  0x01u
#define SV2_SETUP_SERVER_REQUIRES_EXTENDED      0x02u

// Channel type selection
typedef enum {
    SV2_CHANNEL_UNKNOWN = 0,
    SV2_CHANNEL_STANDARD = 1,
    SV2_CHANNEL_EXTENDED = 2,
} sv2_channel_type_t;

#define SV2_CHANNEL_TYPE_STANDARD "standard"
#define SV2_CHANNEL_TYPE_EXTENDED "extended"

// Frame header (parsed)
typedef struct {
    uint16_t extension_type;
    uint8_t msg_type;
    uint32_t msg_length; // 24-bit value stored in 32-bit
} sv2_frame_header_t;

typedef struct {
    uint32_t generation, version_mask;
    uint8_t target[32], extranonce_prefix[32];
    uint8_t extranonce_prefix_len, extranonce_size;
} sv2_job_context_t;
// Complete SV2 job (NewMiningJob + SetNewPrevHash combined)
typedef struct {
    uint32_t job_id;
    uint32_t version;
    uint8_t merkle_root[32]; // Internal byte order (as received from SV2)
    uint8_t prev_hash[32];   // Internal byte order (as received from SV2)
    uint32_t ntime;
    uint32_t nbits;
    bool clean_jobs;
    sv2_job_context_t context;
} sv2_job_t;

// Pending future job (waiting for SetNewPrevHash)
typedef struct {
    uint32_t job_id;
    uint32_t version;
    uint8_t merkle_root[32];
    bool valid;
} sv2_pending_job_t;

// Extended mining job (heap-allocated, owns coinbase pointers)
typedef struct {
    uint32_t job_id;
    uint32_t version;
    bool     version_rolling_allowed;
    uint8_t  prev_hash[32];
    uint32_t ntime;
    uint32_t nbits;
    bool     clean_jobs;
    uint8_t  merkle_path[SV2_MAX_MERKLE_BRANCHES][32];
    uint8_t  merkle_path_count;
    uint8_t *coinbase_prefix;     // heap
    uint16_t coinbase_prefix_len;
    uint8_t *coinbase_suffix;     // heap
    uint16_t coinbase_suffix_len;
    sv2_job_context_t context;
} sv2_ext_job_t;

// Tests whether replacing a live template would restart the same header search.
bool sv2_extended_search_matches(const sv2_ext_job_t *a, const sv2_ext_job_t *b);

#define SV2_PENDING_JOBS_SIZE 8

#define SV2_MAX_ACTIVE_JOB_IDS 16

// SV2 connection state
typedef struct sv2_conn {
    uint32_t channel_id;
    uint32_t group_channel_id;
    uint32_t sequence_number;       // also the count of shares submitted
    bool success_ack_seen;
    uint32_t last_success_ack;
    uint32_t resolved_shares;       // shares the pool has accepted or rejected
    uint64_t credited_difficulty;  // pool-reported batch job difficulty, per channel
    uint32_t credited_batches;
    bool credited_overflow;
    uint8_t target[32]; // U256 LE target
    bool channel_opened;
    bool has_queued_work;
    bool fixed_version;

    // Pending future jobs ring buffer (standard channels)
    sv2_pending_job_t pending_jobs[SV2_PENDING_JOBS_SIZE];

    // Latest prev_hash state
    uint8_t prev_hash[32];
    uint32_t prev_hash_ntime;
    uint32_t prev_hash_nbits;
    uint32_t activation_job_id;
    uint8_t pending_victim;
    bool has_prev_hash;

    // Extended channel state (zero for standard channels)
    sv2_channel_type_t channel_type;
    uint8_t  extranonce_prefix[32];
    uint8_t  extranonce_prefix_len;
    uint8_t  extranonce_size;              // total extranonce bytes assigned by pool
    sv2_ext_job_t *ext_pending_jobs[SV2_PENDING_JOBS_SIZE];

    // Active job IDs tracking for duplicate detection
    uint32_t active_job_ids[SV2_MAX_ACTIVE_JOB_IDS];
    int active_job_ids_count;
} sv2_conn_t;

// A group broadcast is valid only for the group assigned to this connection's channel.
static inline bool sv2_channel_matches(const sv2_conn_t *conn, uint32_t channel_id, bool allow_group)
{
    return conn && conn->channel_opened &&
        (channel_id == conn->channel_id || (allow_group && channel_id == conn->group_channel_id));
}

// Returns -1 for malformed input, 0 for another channel, 1 when membership changes.
int sv2_apply_set_group_channel(sv2_conn_t *conn, const uint8_t *payload, uint32_t len);
// Returns -1 for malformed input, 0 for another channel, 1 for an update.
int sv2_apply_set_extranonce_prefix(sv2_conn_t *conn, const uint8_t *payload, uint32_t len);

static inline bool sv2_setup_accepts_channel(uint16_t version, uint32_t flags, sv2_channel_type_t type)
{
    return version == 2 && (type == SV2_CHANNEL_EXTENDED ||
        (type == SV2_CHANNEL_STANDARD && !(flags & SV2_SETUP_SERVER_REQUIRES_EXTENDED)));
}

static inline uint32_t sv2_job_version_mask(const sv2_conn_t *conn, uint32_t supported_mask, bool allows_rolling)
{
    return !conn->fixed_version && allows_rolling ? supported_mask : 0;
}

// A prefix update applies to jobs received after the update, not to an
// earlier future job that has yet to receive SetNewPrevHash.
static inline void sv2_bind_job_extranonce(const sv2_conn_t *conn, sv2_ext_job_t *job)
{
    for (uint8_t i = 0; i < conn->extranonce_prefix_len; ++i)
        job->context.extranonce_prefix[i] = conn->extranonce_prefix[i];
    job->context.extranonce_prefix_len = conn->extranonce_prefix_len;
    job->context.extranonce_size = conn->extranonce_size;
}

// --- Frame encode/decode ---

// Parse 6-byte frame header. Returns 0 on success.
int sv2_parse_frame_header(const uint8_t *data, sv2_frame_header_t *header);

// Encode 6-byte frame header into dest. Returns 6.
int sv2_encode_frame_header(uint8_t *dest, uint16_t extension_type, uint8_t msg_type, uint32_t msg_length);

// --- Message builders (return total frame size, or -1 on error) ---

int sv2_build_setup_connection(uint8_t *buf, size_t buf_len,
                               const char *host, uint16_t port,
                               const char *vendor, const char *hw_version,
                               const char *firmware, const char *device_id,
                               uint32_t flags);

int sv2_build_open_standard_mining_channel(uint8_t *buf, size_t buf_len,
                                           uint32_t request_id,
                                           const char *user_identity,
                                           float nominal_hash_rate);

int sv2_build_submit_shares_standard(uint8_t *buf, size_t buf_len,
                                     uint32_t channel_id, uint32_t sequence_number,
                                     uint32_t job_id, uint32_t nonce,
                                     uint32_t ntime, uint32_t version);

// --- Message parsers (return 0 on success, -1 on error) ---

int sv2_parse_setup_connection_success(const uint8_t *payload, uint32_t len,
                                       uint16_t *used_version, uint32_t *flags);

// SetupConnection.Error and OpenMiningChannel.Error both carry a U32
// (flags or request ID), then a STR0_255 error code.
int sv2_parse_connection_error(const uint8_t *payload, uint32_t len,
                               uint32_t *detail, char *error_code, size_t error_code_size);

int sv2_parse_open_channel_success(const uint8_t *payload, uint32_t len,
                                   uint32_t *request_id, uint32_t *channel_id,
                                   uint8_t target[32],
                                   uint8_t *extranonce_prefix, uint8_t *extranonce_prefix_len,
                                   uint32_t *group_channel_id);

int sv2_parse_new_mining_job(const uint8_t *payload, uint32_t len,
                             uint32_t *channel_id, uint32_t *job_id,
                             bool *has_min_ntime, uint32_t *min_ntime,
                             uint32_t *version,
                             uint8_t merkle_root[32]);

int sv2_parse_set_new_prev_hash(const uint8_t *payload, uint32_t len,
                                uint32_t *channel_id, uint32_t *job_id,
                                uint8_t prev_hash[32],
                                uint32_t *min_ntime, uint32_t *nbits);

int sv2_parse_set_target(const uint8_t *payload, uint32_t len,
                         uint32_t *channel_id, uint8_t max_target[32]);

int sv2_parse_submit_shares_success(const uint8_t *payload, uint32_t len,
                                    uint32_t *channel_id, uint32_t *last_sequence_number,
                                    uint32_t *accepted_count);

// Fixed-size Success frame including pool-reported job-difficulty sum.
int sv2_parse_submit_shares_success_full(const uint8_t *payload, uint32_t len,
                                       uint32_t *channel_id, uint32_t *last_sequence_number,
                                       uint32_t *accepted_count, uint64_t *shares_sum);
static inline void sv2_credit_batch(sv2_conn_t *conn, uint64_t sum)
{
    if (UINT64_MAX - conn->credited_difficulty < sum) {
        conn->credited_difficulty = UINT64_MAX;
        conn->credited_overflow = true;
    } else conn->credited_difficulty += sum;
    if (conn->credited_batches < UINT32_MAX) ++conn->credited_batches;
}

int sv2_parse_submit_shares_error(const uint8_t *payload, uint32_t len,
                                  uint32_t *channel_id, uint32_t *seq_num,
                                  char *error_code, size_t error_code_size);

// --- Extended channel message builders/parsers ---

int sv2_build_open_extended_mining_channel(uint8_t *buf, size_t buf_len,
                                           uint32_t request_id, const char *user_identity,
                                           float nominal_hash_rate, uint16_t min_extranonce_size);

int sv2_build_submit_shares_extended(uint8_t *buf, size_t buf_len,
                                     uint32_t channel_id, uint32_t sequence_number,
                                     uint32_t job_id, uint32_t nonce, uint32_t ntime,
                                     uint32_t version, const uint8_t *extranonce,
                                     uint8_t extranonce_len);

int sv2_parse_open_extended_channel_success(const uint8_t *payload, uint32_t len,
                                            uint32_t *request_id, uint32_t *channel_id,
                                            uint8_t target[32], uint16_t *extranonce_size,
                                            uint8_t *extranonce_prefix,
                                            uint8_t *extranonce_prefix_len,
                                            uint32_t *group_channel_id);

sv2_ext_job_t *sv2_parse_new_extended_mining_job(const uint8_t *payload, uint32_t len,
                                                  uint32_t *channel_id_out);

void sv2_ext_job_free(sv2_ext_job_t *job);

#endif /* SV2_PROTOCOL_H */
