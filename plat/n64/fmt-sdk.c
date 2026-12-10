/* SPDX-License-Identifier: MIT */
/* Ported from MIT build64/tr64: routes SDK stdio calls to d64_vformat so newlib
 * printf/FILE streams never link into the cart ELF. */
#include <limits.h>
#include <stdio.h>
#include <string.h>
#include "engine/core/fmt.h"
#include "engine/core/sys.h"
#include "plat/n64/harness.h"

static const char vi_late_format[] = "VI WARNING: __vblank_interrupt outside of vblank period: %d\n";
uint32_t sys_vi_late;

static int output_sink(void *opaque, const char *bytes, uint32_t count)
{
    FILE *stream = (FILE *)opaque;
    if (stream == stdout || stream == stderr) {
        sys_sdk_log_write(bytes, count);
        return 0;
    }
    return -1;
}

int __wrap_vfprintf(FILE *stream, const char *fmt, va_list ap)
{
    if (fmt && !strcmp(fmt, vi_late_format)) {
        ++sys_vi_late;
        return 0;
    }
    return d64_vformat(output_sink, stream, fmt, ap);
}

int __wrap_fprintf(FILE *stream, const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    int n = __wrap_vfprintf(stream, fmt, ap);
    va_end(ap);
    return n;
}

int __wrap_vprintf(const char *fmt, va_list ap) { return __wrap_vfprintf(stdout, fmt, ap); }
int __wrap_printf(const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    int n = __wrap_vprintf(fmt, ap);
    va_end(ap);
    return n;
}

int __wrap_vsnprintf(char *dst, size_t cap, const char *fmt, va_list ap)
{
    return d64_vsnprintf(dst, cap, fmt, ap);
}

int __wrap_snprintf(char *dst, size_t cap, const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    int n = __wrap_vsnprintf(dst, cap, fmt, ap);
    va_end(ap);
    return n;
}

int __wrap_vsprintf(char *dst, const char *fmt, va_list ap)
{
    return d64_vsnprintf(dst, SIZE_MAX, fmt, ap);
}

int __wrap_sprintf(char *dst, const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    int n = __wrap_vsprintf(dst, fmt, ap);
    va_end(ap);
    return n;
}

size_t __wrap_fwrite(const void *ptr, size_t size, size_t count, FILE *stream)
{
    if (stream != stdout && stream != stderr)
        return 0;
    if (!size || !count || count > SIZE_MAX / size)
        return 0;
    size_t left = size * count;
    const char *p = (const char *)ptr;
    while (left) {
        uint32_t take = left > (uint32_t)INT_MAX ? (uint32_t)INT_MAX : (uint32_t)left;
        sys_sdk_log_write(p, take);
        p += take;
        left -= take;
    }
    return count;
}

int __wrap_fputc(int v, FILE *stream)
{
    unsigned char c = (unsigned char)v;
    return output_sink(stream, (const char *)&c, 1u) ? EOF : (int)c;
}

int __wrap_putchar(int v) { return __wrap_fputc(v, stdout); }

int __wrap_fputs(const char *s, FILE *stream)
{
    size_t n = strlen(s);
    if (n > (uint32_t)INT_MAX)
        return EOF;
    return output_sink(stream, s, (uint32_t)n) ? EOF : 0;
}

int __wrap_puts(const char *s)
{
    if (__wrap_fputs(s, stdout) == EOF || __wrap_fputc('\n', stdout) == EOF)
        return EOF;
    return 0;
}

int __wrap_setvbuf(FILE *s, char *b, int m, size_t sz)
{
    (void)s; (void)b; (void)m; (void)sz;
    return 0;
}

void __wrap_abort(void) __attribute__((noreturn));
void __wrap_abort(void)
{
    sys_error("abort");
}
