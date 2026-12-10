/* SPDX-License-Identifier: MIT */
#ifndef D64_PLAT_N64_FATAL_H
#define D64_PLAT_N64_FATAL_H

#include <libdragon.h>
#include <stdint.h>

void sys_fatal_install(void);
void sys_fatal_message(const char *message, uint32_t origin) __attribute__((noreturn));
void sys_fatal_exception(exception_t *ex) __attribute__((noreturn));

#endif
