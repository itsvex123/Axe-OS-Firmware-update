#include "scoreboard.h"
#include "nvs_config.h"
#include "esp_attr.h"
#include "esp_rom_crc.h"
#include "esp_system.h"
#include <inttypes.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define SCOREBOARD_KEY "vex_topshares1"
#define SCOREBOARD_VERSION UINT32_C(0x53564231)

typedef struct {
    uint32_t version;
    uint32_t count;
    ScoreboardEntry entries[MAX_SCOREBOARD];
} scoreboard_data_t;

typedef struct {
    scoreboard_data_t data;
    uint32_t crc;
} scoreboard_image_t;

// There is one system scoreboard. Keep it across ordinary reset; a valid
// flash snapshot or the old key set is used after a cold boot.
__NOINIT_ATTR static scoreboard_image_t retained;
static uint32_t saved_crc;
static bool saved_image;

static uint32_t scoreboard_crc(const scoreboard_data_t *data)
{
    return esp_rom_crc32_le(0, (const uint8_t *)data, sizeof(*data));
}

static bool scoreboard_valid(const scoreboard_image_t *image)
{
    if (image->data.version != SCOREBOARD_VERSION || image->data.count > MAX_SCOREBOARD ||
        image->crc != scoreboard_crc(&image->data)) return false;
    for (unsigned i = 0; i < image->data.count; ++i) {
        const ScoreboardEntry *entry = &image->data.entries[i];
        if (!(entry->difficulty > 0.0) || !isfinite(entry->difficulty) ||
            !memchr(entry->job_id, 0, sizeof(entry->job_id)) ||
            !memchr(entry->extranonce2, 0, sizeof(entry->extranonce2))) return false;
    }
    return true;
}

esp_err_t scoreboard_init(Scoreboard *scoreboard)
{
    scoreboard->lock = (portMUX_TYPE)portMUX_INITIALIZER_UNLOCKED;
    scoreboard_image_t saved;
    saved_image = nvs_config_read_idle_blob(SCOREBOARD_KEY, &saved, sizeof(saved)) && scoreboard_valid(&saved);
    if (saved_image) saved_crc = saved.crc;
    esp_reset_reason_t reason = esp_reset_reason();
    bool warm = reason == ESP_RST_SW || reason == ESP_RST_PANIC ||
                reason == ESP_RST_WDT || reason == ESP_RST_TASK_WDT || reason == ESP_RST_INT_WDT;
    if (!warm || !scoreboard_valid(&retained)) {
        if (saved_image) retained = saved;
        else {
            memset(&retained, 0, sizeof(retained));
            retained.data.version = SCOREBOARD_VERSION;
            for (int i = 0; i < MAX_SCOREBOARD; i++) {
                char *line = nvs_config_get_string_indexed(NVS_CONFIG_SCOREBOARD, i);
                if (!line || !*line) { free(line); continue; }
                ScoreboardEntry entry = {0};
                // Legacy SV2 Standard rows have no extranonce ("job;;time").
                // A scanset cannot match an empty field. Preserve delimiters.
                int pos = 0;
                if (sscanf(line, "%lf;%31[^;];%n", &entry.difficulty, entry.job_id, &pos) != 2 || !pos) {
                    free(line);
                    continue;
                }
                const char *en = line + pos;
                const char *end = strchr(en, ';');
                int tail = 0;
                if (end && (size_t)(end - en) < sizeof(entry.extranonce2) &&
                    sscanf(end + 1, "%" SCNu32 ";%" SCNu32 ";%" SCNu32 "%n",
                           &entry.ntime, &entry.nonce, &entry.version_bits, &tail) == 3 &&
                    tail > 0 && !end[1 + tail] &&
                    entry.difficulty > 0.0 && isfinite(entry.difficulty)) {
                    memcpy(entry.extranonce2, en, (size_t)(end - en));
                    retained.data.entries[retained.data.count++] = entry;
                }
                free(line);
            }
            retained.crc = scoreboard_crc(&retained.data);
        }
    }
    scoreboard->initialized = true;
    return ESP_OK;
}

esp_err_t scoreboard_add(Scoreboard *scoreboard, double difficulty, const char *job_id, const char *extranonce2,
                          uint32_t ntime, uint32_t nonce, uint32_t version_bits)
{
    if (!scoreboard->initialized || !(difficulty > 0.0) || !isfinite(difficulty)) return ESP_OK;
    // Only the result task writes the ranking. The UI and checkpoint take a
    // bounded RAM snapshot; neither holds this lock during formatting or I/O.
    taskENTER_CRITICAL(&scoreboard->lock);
    scoreboard_data_t *data = &retained.data;
    unsigned i = data->count < MAX_SCOREBOARD ? data->count : MAX_SCOREBOARD - 1;
    if (data->count < MAX_SCOREBOARD || difficulty > data->entries[i].difficulty) {
        while (i > 0 && difficulty > data->entries[i - 1].difficulty) {
            data->entries[i] = data->entries[i - 1];
            i--;
        }
        ScoreboardEntry *entry = &data->entries[i];
        memset(entry, 0, sizeof(*entry));
        entry->difficulty = difficulty;
        entry->ntime = ntime;
        entry->nonce = nonce;
        entry->version_bits = version_bits;
        strncpy(entry->job_id, job_id, sizeof(entry->job_id) - 1);
        strncpy(entry->extranonce2, extranonce2, sizeof(entry->extranonce2) - 1);
        if (data->count < MAX_SCOREBOARD) data->count++;
        retained.crc = scoreboard_crc(data);
    }
    taskEXIT_CRITICAL(&scoreboard->lock);
    return ESP_OK;
}

unsigned scoreboard_snapshot(Scoreboard *scoreboard, ScoreboardEntry entries[MAX_SCOREBOARD])
{
    if (!scoreboard->initialized) return 0;
    taskENTER_CRITICAL(&scoreboard->lock);
    unsigned count = retained.data.count;
    memcpy(entries, retained.data.entries, count * sizeof(*entries));
    taskEXIT_CRITICAL(&scoreboard->lock);
    return count;
}

void scoreboard_checkpoint(Scoreboard *scoreboard)
{
    if (!scoreboard->initialized) return;
    taskENTER_CRITICAL(&scoreboard->lock);
    scoreboard_image_t snapshot = retained;
    taskEXIT_CRITICAL(&scoreboard->lock);
    if ((!saved_image || saved_crc != snapshot.crc) && snapshot.data.count &&
        nvs_config_write_idle_blob(SCOREBOARD_KEY, &snapshot, sizeof(snapshot))) {
        saved_crc = snapshot.crc;
        saved_image = true;
    }
}
