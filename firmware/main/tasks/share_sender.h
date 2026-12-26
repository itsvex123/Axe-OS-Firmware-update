#pragma once
#include <stdbool.h>
#include "mining.h"
#include "asic_common.h"
typedef struct GlobalState GlobalState;
bool share_sender_candidate_busy(void);
void share_sender_classifying(bool active);
bool share_sender_try_handoff(GlobalState *state, bool current_is_v2);
bool share_sender_request_fresh_standard(GlobalState *state, uint32_t generation);
bool share_sender_enqueue_control(uint32_t session, int id, bool version);
bool share_sender_start(GlobalState *state);
void share_sender_note_retired_candidate(void);
bool share_sender_enqueue(const bm_job *job, const task_result *result, bool block_candidate);
