/* SPDX-License-Identifier: MIT */
#ifndef D64_CODE_H
#define D64_CODE_H

#include <stdint.h>

typedef void (*d64_code_frame_fn)(uint32_t frame, void *ctx);

void code_boot(void);
void code_load(const char *name);
void code_unload(const char *name);
int code_is_loaded(const char *name);
uint32_t code_call(const char *name, uint32_t arg);

void code_loading_begin(void);
void code_loading_end(void);
void code_set_frame_handler(d64_code_frame_fn fn, void *ctx);
void code_frame(uint32_t frame);

void code_stats(uint32_t *calls, uint32_t *loads);
void code_log(void);

#endif
