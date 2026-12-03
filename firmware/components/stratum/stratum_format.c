#include "stratum_format.h"
#include <stdio.h>
#include <string.h>

static bool append_text(char *out, size_t cap, size_t *used, const char *text)
{
    size_t n = strlen(text);
    if (*used >= cap || n >= cap - *used) return false;
    memcpy(out + *used, text, n + 1); *used += n; return true;
}
static bool append_string(char *out, size_t cap, size_t *used, const char *text)
{
    if (!text || !append_text(out, cap, used, "\"")) return false;
    static const char hex[] = "0123456789abcdef";
    for (const unsigned char *p = (const unsigned char *)text; *p; p++) {
        char escaped[7] = {0};
        if (*p == '"' || *p == '\\') { escaped[0] = '\\'; escaped[1] = (char)*p; }
        else if (*p < 0x20) {
            memcpy(escaped, "\\u00", 4); escaped[4] = hex[*p >> 4]; escaped[5] = hex[*p & 15];
        } else escaped[0] = (char)*p;
        if (!append_text(out, cap, used, escaped)) return false;
    }
    return append_text(out, cap, used, "\"");
}
bool stratum_format_request(char *out, size_t capacity, int id, const char *method,
                            const char *const *params, size_t count)
{
    if (!out || capacity == 0) return false;
    out[0] = 0;
    if (!method || (!params && count)) return false;
    size_t used = 0; char prefix[48];
    snprintf(prefix, sizeof(prefix), "{\"id\":%d,\"method\":", id);
    if (!append_text(out, capacity, &used, prefix) || !append_string(out, capacity, &used, method) ||
        !append_text(out, capacity, &used, ",\"params\":[")) goto fail;
    for (size_t i = 0; i < count; i++) {
        if (i && !append_text(out, capacity, &used, ",")) goto fail;
        if (!append_string(out, capacity, &used, params[i])) goto fail;
    }
    if (!append_text(out, capacity, &used, "]}\n")) goto fail;
    return true;
fail:
    out[0] = 0; return false;
}

static bool append_hex32(char *out, size_t cap, size_t *used, uint32_t value)
{
    static const char hex[] = "0123456789abcdef";
    if (*used >= cap || cap - *used <= 10) return false;
    out[(*used)++] = '"';
    for (int shift = 28; shift >= 0; shift -= 4) out[(*used)++] = hex[(value >> shift) & 15];
    out[(*used)++] = '"'; out[*used] = 0;
    return true;
}
bool stratum_format_submit(char *out, size_t capacity, int id, const char *user,
                           const char *job, const char *en2, uint32_t ntime,
                           uint32_t nonce, bool version_rolling, uint32_t version)
{
    if (!out || !capacity) return false;
    out[0] = 0;
    if (id < 0 || !user || !job || !en2) return false;
    char digits[11]; size_t pos = sizeof(digits) - 1; digits[pos] = 0;
    unsigned value = (unsigned)id;
    do { digits[--pos] = '0' + value % 10; value /= 10; } while (value);
    size_t used = 0;
    if (!append_text(out, capacity, &used, "{\"id\":") ||
        !append_text(out, capacity, &used, digits + pos) ||
        !append_text(out, capacity, &used, ",\"method\":\"mining.submit\",\"params\":[") ||
        !append_string(out, capacity, &used, user) || !append_text(out, capacity, &used, ",") ||
        !append_string(out, capacity, &used, job) || !append_text(out, capacity, &used, ",") ||
        !append_string(out, capacity, &used, en2) || !append_text(out, capacity, &used, ",") ||
        !append_hex32(out, capacity, &used, ntime) || !append_text(out, capacity, &used, ",") ||
        !append_hex32(out, capacity, &used, nonce) ||
        (version_rolling && (!append_text(out, capacity, &used, ",") || !append_hex32(out, capacity, &used, version))) ||
        !append_text(out, capacity, &used, "]}\n")) {
        out[0] = 0; return false;
    }
    return true;
}
