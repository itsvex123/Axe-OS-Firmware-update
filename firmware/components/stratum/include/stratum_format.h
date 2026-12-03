#ifndef STRATUM_FORMAT_H
#define STRATUM_FORMAT_H
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
// No allocation. A failure leaves an empty output string when capacity > 0.
bool stratum_format_request(char *out, size_t capacity, int id, const char *method,
                            const char *const *params, size_t count);
// No allocation or printf; same JSON escaping and truncation rules as above.
bool stratum_format_submit(char *out, size_t capacity, int id, const char *user,
                           const char *job, const char *en2, uint32_t ntime,
                           uint32_t nonce, bool version_rolling, uint32_t version);

// BIP310 replaces allowed bits of the job version with the submitted bits.
// A nonce already hashed under an earlier mask may still be representable.
static inline bool stratum_version_for_submit(uint32_t job_version, uint32_t hashed_version,
                                             uint32_t live_mask, uint32_t *version_bits)
{
    if ((job_version ^ hashed_version) & ~live_mask) return false;
    *version_bits = hashed_version & live_mask;
    return true;
}
#endif
