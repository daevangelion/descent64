/* SPDX-License-Identifier: MIT */
#include <stdarg.h>
#include "engine/core/log.h"
#include "engine/core/fmt.h"
#include "engine/core/sys.h"

static char log_buf[512];
static uint32_t log_used;

void log_flush(void)
{
    if (!log_used)
        return;
    sys_log_write(log_buf, log_used);
    log_used = 0;
}

static int log_sink(void *opaque, const char *bytes, uint32_t count)
{
    (void)opaque;
    for (uint32_t i = 0; i < count; ++i) {
        if (log_used == sizeof(log_buf))
            log_flush();
        log_buf[log_used++] = bytes[i];
        if (bytes[i] == '\n')
            log_flush();
    }
    return 0;
}

void log_printf(const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    (void)d64_vformat(log_sink, NULL, fmt, ap);
    va_end(ap);
}
