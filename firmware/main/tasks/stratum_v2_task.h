#ifndef STRATUM_V2_TASK_H
#define STRATUM_V2_TASK_H

#include <stdbool.h>
#include <stdint.h>

typedef struct GlobalState GlobalState;

void stratum_v2_task(void *pvParameters);
void stratum_v2_close_connection(GlobalState *GLOBAL_STATE);
#include "sv2_protocol.h"
int stratum_v2_submit_job_share(GlobalState *state, uint32_t generation, bool extended,
                                uint32_t job_id, uint32_t nonce, uint32_t ntime, uint32_t version,
                                const uint8_t *extranonce, uint8_t extranonce_len);
void stratum_v2_decode_coinbase(GlobalState *state, const sv2_ext_job_t *job);
#endif
