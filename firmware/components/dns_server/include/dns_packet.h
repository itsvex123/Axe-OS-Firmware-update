#pragma once
#include <stdint.h>
#include <stddef.h>
#include <string.h>

// Captive DNS accepts ordinary uncompressed queries only. No recursive resolving.
typedef uint32_t (*dns_lookup_fn)(const char *name, void *ctx);
static inline uint16_t dns_read16(const uint8_t *p) { return ((uint16_t)p[0] << 8) | p[1]; }
static inline void dns_write16(uint8_t *p, uint16_t n) { p[0] = n >> 8; p[1] = n; }
static inline int captive_dns_reply(const uint8_t *req, size_t len, uint8_t *out, size_t cap, dns_lookup_fn lookup, void *ctx)
{
    if (!req || !out || !lookup || len < 12 || len > cap || (dns_read16(req + 2) & 0xf800)) return -1;
    uint16_t qd = dns_read16(req + 4);
    if (!qd || qd > (len - 12) / 5) return -1;
    size_t off = 12;
    // First pass validates every question before writing any response.
    for (unsigned q = 0; q < qd; ++q) {
        size_t begin = off;
        for (;;) {
            if (off >= len) return -1;
            uint8_t n = req[off++];
            if (!n) break;
            if (n > 63 || n > len - off || off + n - begin > 254) return -1;
            for (unsigned j=0; j<n; ++j) if (!req[off+j] || req[off+j]=='.') return -1;
            off += n;
        }
        if (len - off < 4) return -1;
        off += 4;
    }
    memcpy(out, req, off);
    // No copied trailing EDNS/additional records; actual counts reflect reply.
    dns_write16(out + 2, (dns_read16(req + 2) & 0x0100) | 0x8000);
    dns_write16(out + 6, 0); dns_write16(out + 8, 0); dns_write16(out + 10, 0);
    size_t end = off; off = 12;
    uint16_t answers = 0;
    for (unsigned q = 0; q < qd; ++q) {
        size_t begin = off, used = 0;
        char name[256];
        for (;;) {
            uint8_t n = req[off++];
            if (!n) break;
            if (used) name[used++] = '.';
            memcpy(name + used, req + off, n); used += n; off += n;
        }
        name[used] = 0;
        uint16_t type = dns_read16(req + off), klass = dns_read16(req + off + 2);
        off += 4;
        if (type != 1 || klass != 1) continue;
        uint32_t ip = lookup(name, ctx);
        if (!ip) continue;
        if (cap - end < 16) { out[2] |= 0x02; break; }
        dns_write16(out + end, 0xc000 | (uint16_t)begin);
        dns_write16(out + end + 2, 1); dns_write16(out + end + 4, 1);
        out[end+6]=0; out[end+7]=0; out[end+8]=0; out[end+9]=30;
        dns_write16(out + end + 10, 4); memcpy(out + end + 12, &ip, 4);
        end += 16; answers++;
    }
    dns_write16(out + 6, answers);
    return (int)end;
}
