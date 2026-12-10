/* SPDX-License-Identifier: MIT */
#ifndef D64_ENGINE_CORE_LOG_H
#define D64_ENGINE_CORE_LOG_H

#include <stdint.h>

void log_printf(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
void log_flush(void);

#endif
