#ifndef STRATUM_V1_TASK_H_
#define STRATUM_V1_TASK_H_

typedef struct GlobalState GlobalState;

void stratum_v1_task(void *pvParameters);

struct mining_notify;
void stratum_v1_decode_notification(GlobalState *state, const struct mining_notify *notify);
#endif // STRATUM_V1_TASK_H_
