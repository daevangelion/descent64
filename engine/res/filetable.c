/* SPDX-License-Identifier: MIT */
/* Big-endian D64F cart file table and CRC32 (ported from MIT tr64/ac3n64). */
#include <string.h>
#include "d64/res.h"
#include "d64/limits.h"

uint16_t d64_be16(const uint8_t *p)
{
    return (uint16_t)(((uint16_t)p[0] << 8) | p[1]);
}

uint32_t d64_be32(const uint8_t *p)
{
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) |
           ((uint32_t)p[2] << 8) | (uint32_t)p[3];
}

uint32_t d64_crc32(uint32_t crc, const uint8_t *p, uint32_t n)
{
    crc = ~crc;
    while (n--) {
        uint32_t c = (crc ^ *p++) & 0xffu;
        for (int k = 0; k < 8; ++k)
            c = (c & 1u) ? (0xedb88320u ^ (c >> 1)) : (c >> 1);
        crc = (crc >> 8) ^ c;
    }
    return ~crc;
}

int d64_filetable_open(d64_filetable_t *t, const uint8_t *p, uint32_t n)
{
    uint32_t count, i, last = 0, end;
    memset(t, 0, sizeof(*t));
    if (!p || n < D64_FILE_HEADER || d64_be32(p) != D64_FTAB_MAGIC ||
        d64_be32(p + 4) != D64_PACK_VERSION || d64_be32(p + 12) != n ||
        d64_be32(p + 24) || d64_be32(p + 28))
        return -1;
    count = d64_be32(p + 8);
    end = d64_be32(p + 16);
    if (count > D64_FILE_MAX || n != D64_FILE_HEADER + D64_FILE_ENTRY * count ||
        end > D64_CART_BYTES || end < n || (end & 15u) ||
        d64_crc32(0, p + D64_FILE_HEADER, n - D64_FILE_HEADER) != d64_be32(p + 20))
        return -1;
    for (i = 0; i < count; ++i) {
        const uint8_t *e = p + D64_FILE_HEADER + D64_FILE_ENTRY * i;
        uint32_t id = d64_be32(e);
        uint32_t off = d64_be32(e + 4);
        uint32_t len = d64_be32(e + 8);
        if (!id || (i && id <= last) || (off & 15u) || !len ||
            len > end || off > end - len || off < n)
            return -1;
        if (i) {
            const uint8_t *prev = e - D64_FILE_ENTRY;
            if (off < d64_be32(prev + 4) + d64_be32(prev + 8))
                return -1;
        }
        last = id;
    }
    t->bytes = p;
    t->count = count;
    t->cart_size = end;
    return 0;
}

int d64_file_find(const d64_filetable_t *t, uint32_t id, d64_file_t *out)
{
    uint32_t lo = 0, hi = t->count;
    while (lo < hi) {
        uint32_t mid = lo + (hi - lo) / 2u;
        const uint8_t *e = t->bytes + D64_FILE_HEADER + D64_FILE_ENTRY * mid;
        uint32_t key = d64_be32(e);
        if (key < id) {
            lo = mid + 1u;
        } else if (key > id) {
            hi = mid;
        } else {
            out->id = key;
            out->offset = d64_be32(e + 4);
            out->size = d64_be32(e + 8);
            out->crc = d64_be32(e + 12);
            return 0;
        }
    }
    return -1;
}
