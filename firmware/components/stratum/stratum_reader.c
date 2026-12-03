#include "stratum_reader.h"
#include "esp_timer.h"
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

void stratum_reader_reset(stratum_reader *r)
{
    free(r->data);
    *r = (stratum_reader){0};
}

char *stratum_reader_next_until(stratum_reader *r, esp_transport_handle_t transport, int64_t deadline_us)
{
    const int64_t line_deadline_us = esp_timer_get_time() + (int64_t)STRATUM_LINE_TIMEOUT_MS * 1000;
    if (!deadline_us || deadline_us > line_deadline_us) deadline_us = line_deadline_us;
    size_t scanned = 0;
    for (;;) {
        const int64_t remaining_us = deadline_us - esp_timer_get_time();
        if (remaining_us <= 0) break;
        // Bytes before scanned were already checked on an earlier partial read.
        char *newline = r->used > scanned ? memchr(r->data + r->start + scanned, '\n', r->used - scanned) : NULL;
        if (newline) {
            size_t len = (size_t)(newline - (r->data + r->start));
            char *line = malloc(len + 1);
            if (!line) break;
            memcpy(line, r->data + r->start, len);
            line[len] = 0;
            r->used -= len + 1;
            r->start = r->used ? r->start + len + 1 : 0;
            return line;
        }
        // A trickle of incomplete bytes must not keep a dead pool alive.
        if (r->used == STRATUM_LINE_LIMIT) break;
        scanned = r->used;
        int remaining_ms = (int)((remaining_us + 999) / 1000);
        int timeout_ms = remaining_ms < 5000 ? remaining_ms : 5000;
        size_t room = STRATUM_LINE_LIMIT - r->used;
        size_t chunk = room < 1024 ? room : 1024;
        if (r->start && r->capacity - (r->start + r->used) < chunk) {
            // Compact the remaining partial line once when its tail needs space.
            memmove(r->data, r->data + r->start, r->used);
            r->start = 0;
        }
        if (r->capacity - r->used < chunk) {
            size_t capacity = r->capacity ? r->capacity * 2 : 1024;
            if (capacity > STRATUM_LINE_LIMIT) capacity = STRATUM_LINE_LIMIT;
            char *data = realloc(r->data, capacity);
            if (!data) break;
            r->data = data;
            r->capacity = capacity;
        }
        int bytes = esp_transport_read(transport, r->data + r->start + r->used, chunk, timeout_ms);
        if (bytes < 0 || (size_t)bytes > chunk) break;
        // JSON text cannot contain raw NUL. Avoid silent truncation/concatenation.
        if (bytes && memchr(r->data + r->start + r->used, 0, bytes)) break;
        r->used += bytes;
    }
    stratum_reader_reset(r);
    return NULL;
}

char *stratum_reader_next(stratum_reader *r, esp_transport_handle_t transport)
{
    return stratum_reader_next_until(r, transport, 0);
}
