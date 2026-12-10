/* SPDX-License-Identifier: MIT */
/* Allocation-free integer formatter replacing libc printf/stdio on the cart. */
#include <stdint.h>
#include <string.h>
#include "engine/core/fmt.h"

typedef struct {
    d64_fmt_sink_t sink;
    void *opaque;
    char buf[64];
    uint32_t len;
    int total;
    int failed;
} fmt_out_t;

static void flush_buf(fmt_out_t *o)
{
    if (!o->len)
        return;
    if (!o->failed && o->sink && o->sink(o->opaque, o->buf, o->len) != 0)
        o->failed = 1;
    o->len = 0;
}

static void put_ch(fmt_out_t *o, char c)
{
    o->total++;
    if (o->len == sizeof(o->buf))
        flush_buf(o);
    o->buf[o->len++] = c;
}

static void put_str(fmt_out_t *o, const char *s, int width, int prec, int left)
{
    int len = 0;
    if (!s)
        s = "(null)";
    while (s[len] && (prec < 0 || len < prec))
        len++;
    if (!left) {
        for (int i = len; i < width; ++i)
            put_ch(o, ' ');
    }
    for (int i = 0; i < len; ++i)
        put_ch(o, s[i]);
    if (left) {
        for (int i = len; i < width; ++i)
            put_ch(o, ' ');
    }
}

static void put_uint(fmt_out_t *o, uint64_t val, unsigned base, int upper,
                     int neg, int width, int zero_pad, int left)
{
    const char *digs = upper ? "0123456789ABCDEF" : "0123456789abcdef";
    char tmp[32];
    int n = 0;
    if (val == 0) {
        tmp[n++] = '0';
    } else {
        while (val) {
            tmp[n++] = digs[val % base];
            val /= base;
        }
    }
    int total_len = n + (neg ? 1 : 0);
    if (!left && !zero_pad) {
        for (int i = total_len; i < width; ++i)
            put_ch(o, ' ');
    }
    if (neg)
        put_ch(o, '-');
    if (!left && zero_pad) {
        for (int i = total_len; i < width; ++i)
            put_ch(o, '0');
    }
    while (n > 0)
        put_ch(o, tmp[--n]);
    if (left) {
        for (int i = total_len; i < width; ++i)
            put_ch(o, ' ');
    }
}

int d64_vformat(d64_fmt_sink_t sink, void *opaque, const char *fmt, va_list ap)
{
    fmt_out_t o;
    o.sink = sink;
    o.opaque = opaque;
    o.len = 0;
    o.total = 0;
    o.failed = 0;

    if (!fmt)
        return 0;

    while (*fmt) {
        if (*fmt != '%') {
            put_ch(&o, *fmt++);
            continue;
        }
        fmt++;
        if (*fmt == '%') {
            put_ch(&o, *fmt++);
            continue;
        }

        int left = 0;
        int zero_pad = 0;
        while (*fmt == '-' || *fmt == '0' || *fmt == '+' || *fmt == ' ' || *fmt == '#') {
            if (*fmt == '-')
                left = 1;
            else if (*fmt == '0')
                zero_pad = 1;
            fmt++;
        }
        int width = 0;
        if (*fmt == '*') {
            width = va_arg(ap, int);
            if (width < 0) {
                left = 1;
                width = -width;
            }
            fmt++;
        } else {
            while (*fmt >= '0' && *fmt <= '9') {
                width = width * 10 + (*fmt - '0');
                fmt++;
            }
        }
        int prec = -1;
        if (*fmt == '.') {
            fmt++;
            prec = 0;
            if (*fmt == '*') {
                prec = va_arg(ap, int);
                fmt++;
            } else {
                while (*fmt >= '0' && *fmt <= '9') {
                    prec = prec * 10 + (*fmt - '0');
                    fmt++;
                }
            }
        }

        int lng = 0;
        if (*fmt == 'l') {
            lng = 1;
            fmt++;
            if (*fmt == 'l') {
                lng = 2;
                fmt++;
            }
        } else if (*fmt == 'z' || *fmt == 't') {
            lng = (sizeof(size_t) == 8) ? 2 : 1;
            fmt++;
        } else if (*fmt == 'h') {
            fmt++;
            if (*fmt == 'h')
                fmt++;
        }

        char spec = *fmt ? *fmt++ : '\0';
        switch (spec) {
        case 's':
            put_str(&o, va_arg(ap, const char *), width, prec, left);
            break;
        case 'c':
            put_ch(&o, (char)va_arg(ap, int));
            break;
        case 'd':
        case 'i': {
            int64_t v = (lng == 2) ? va_arg(ap, long long)
                      : (lng == 1) ? va_arg(ap, long)
                                   : va_arg(ap, int);
            int neg = v < 0;
            uint64_t uv = neg ? (uint64_t)(-(v + 1)) + 1u : (uint64_t)v;
            put_uint(&o, uv, 10u, 0, neg, width, zero_pad, left);
            break;
        }
        case 'u':
        case 'x':
        case 'X':
        case 'o': {
            uint64_t uv = (lng == 2) ? va_arg(ap, unsigned long long)
                        : (lng == 1) ? va_arg(ap, unsigned long)
                                     : va_arg(ap, unsigned int);
            unsigned base = (spec == 'u') ? 10u : (spec == 'o') ? 8u : 16u;
            put_uint(&o, uv, base, spec == 'X', 0, width, zero_pad, left);
            break;
        }
        case 'p': {
            uintptr_t pv = (uintptr_t)va_arg(ap, void *);
            put_ch(&o, '0');
            put_ch(&o, 'x');
            put_uint(&o, (uint64_t)pv, 16u, 0, 0, (int)(sizeof(uintptr_t) * 2), 1, 0);
            break;
        }
        case 'f':
        case 'g':
        case 'e': {
            /* Consume double argument without pulling libc decimal FP. */
            (void)va_arg(ap, double);
            put_str(&o, "<fp>", width, prec, left);
            break;
        }
        default:
            put_ch(&o, '?');
            break;
        }
    }
    flush_buf(&o);
    return o.failed ? -1 : o.total;
}

typedef struct {
    char *dst;
    size_t cap;
    size_t pos;
} str_sink_t;

static int str_sink(void *opaque, const char *bytes, uint32_t count)
{
    str_sink_t *s = (str_sink_t *)opaque;
    if (s->cap == 0)
        return 0;
    for (uint32_t i = 0; i < count; ++i) {
        if (s->pos + 1u < s->cap)
            s->dst[s->pos++] = bytes[i];
    }
    return 0;
}

int d64_vsnprintf(char *dst, size_t cap, const char *fmt, va_list ap)
{
    str_sink_t s;
    s.dst = dst;
    s.cap = cap;
    s.pos = 0;
    int n = d64_vformat(str_sink, &s, fmt, ap);
    if (dst && cap > 0)
        dst[s.pos] = '\0';
    return n;
}

int d64_snprintf(char *dst, size_t cap, const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    int n = d64_vsnprintf(dst, cap, fmt, ap);
    va_end(ap);
    return n;
}
