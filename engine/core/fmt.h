/* SPDX-License-Identifier: MIT */
#ifndef D64_ENGINE_CORE_FMT_H
#define D64_ENGINE_CORE_FMT_H

#include <stdarg.h>
#include <stddef.h>
#include <stdint.h>

typedef int (*d64_fmt_sink_t)(void *opaque, const char *bytes, uint32_t count);

int d64_vformat(d64_fmt_sink_t sink, void *opaque, const char *fmt, va_list ap);
int d64_vsnprintf(char *dst, size_t cap, const char *fmt, va_list ap);
int d64_snprintf(char *dst, size_t cap, const char *fmt, ...) __attribute__((format(printf, 3, 4)));

#endif
