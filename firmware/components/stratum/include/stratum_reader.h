#pragma once
#include <stddef.h>
#include <stdint.h>
#include "esp_transport.h"
// One reader per V1 task. The owner must reset it between connections.
#define STRATUM_LINE_LIMIT 65536u
#define STRATUM_LINE_TIMEOUT_MS 180000
typedef struct { char *data; size_t used, capacity, start; } stratum_reader;
void stratum_reader_reset(stratum_reader *reader);
// Caller owns the returned line. NULL means discard session and reconnect.
char *stratum_reader_next(stratum_reader *reader, esp_transport_handle_t transport);
// Zero selects the normal receive timeout; nonzero also caps this read.
char *stratum_reader_next_until(stratum_reader *reader, esp_transport_handle_t transport, int64_t deadline_us);
