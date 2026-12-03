#pragma once

#include <stdbool.h>
#include "esp_transport.h"

// Send a complete newline-delimited frame, serializing all V1 writers.
// An incomplete frame poisons the stream: shut down its socket so the receive
// task reconnects rather than appending another JSON object to the fragment.
int stratum_write_line(esp_transport_handle_t transport, const char *line, int timeout_ms);

// A prepared writer can defer or discard before any bytes are sent. The
// callback runs with the stream's writer reserved, not the transport lease lock.
#define STRATUM_WRITE_DEFERRED (-2)
#define STRATUM_WRITE_DISCARDED (-3)
typedef int (*stratum_prepare_line_fn)(void *arg, const char **line);
int stratum_write_line_prepared(esp_transport_handle_t transport, int timeout_ms, bool opportunistic,
                                stratum_prepare_line_fn prepare, void *arg);
