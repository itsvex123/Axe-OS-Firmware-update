#ifndef SCOREBOARD_H
#define SCOREBOARD_H

#include <stdint.h>
#include <stddef.h>
#include "freertos/FreeRTOS.h"
#include "esp_err.h"

#define MAX_SCOREBOARD 20

typedef struct {
    double difficulty;
    char job_id[32];
    char extranonce2[65];
    uint32_t ntime;
    uint32_t nonce;
    uint32_t version_bits;
} ScoreboardEntry;

typedef struct {
    portMUX_TYPE lock;
    bool initialized;
} Scoreboard;

esp_err_t scoreboard_init(Scoreboard *scoreboard);
esp_err_t scoreboard_add(Scoreboard *scoreboard, double difficulty, const char *job_id, const char *extranonce2, uint32_t ntime, uint32_t nonce, uint32_t version_bits);
unsigned scoreboard_snapshot(Scoreboard *scoreboard, ScoreboardEntry entries[MAX_SCOREBOARD]);
void scoreboard_checkpoint(Scoreboard *scoreboard);

#endif
