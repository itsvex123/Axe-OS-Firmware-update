#include "bm1370_rx.h"
#include "serial.h"
#include "crc.h"
#include "esp_timer.h"
#include <string.h>

// The first read and CRC are the entire healthy path. On a framing fault,
// keep a plausible prefix; never flush the FIFO behind the damaged frame.
bool bm1370_read_result(uint8_t b[BM1370_RX_SIZE], uint64_t *timestamp)
{
    const int size = BM1370_RX_SIZE;
    int n = SERIAL_rx(b, size, 10000);
    int64_t now = esp_timer_get_time();
    int64_t deadline = now + 100000;
    for (unsigned reads = 0; n > 0 && n <= size; ++reads) {
        if (n == size && b[0] == 0xaa && b[1] == 0x55 && crc5(b + 2, size - 2) == 0) {
            *timestamp = now;
            return true;
        }
        if (reads == 3 || now >= deadline) break;
        // A short initial read may already start with the real preamble.
        int i = n == size ? 1 : 0;
        for (; i < n; ++i)
            if (b[i] == 0xaa && (i + 1 == n || b[i + 1] == 0x55)) break;
        if (i == n) break; // Leave all unread data for the next call.
        n -= i;
        if (i) memmove(b, b + i, n);
        int bytes = SERIAL_rx(b + n, size - n, (uint16_t)((deadline - now + 999) / 1000));
        if (bytes <= 0 || bytes > size - n) break;
        n += bytes;
        now = esp_timer_get_time();
    }
    return false;
}
