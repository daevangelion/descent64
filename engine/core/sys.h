/* SPDX-License-Identifier: MIT */
#ifndef D64_ENGINE_CORE_SYS_H
#define D64_ENGINE_CORE_SYS_H

#include <stdint.h>
#include "d64/game.h"

#define SYS_DISPLAY_MODES 4u /* 0=320x240, 1=640x240 (Pak), 2=640x400i (Pak), 3=320x240 32B (Pak) */

void sys_memory_boot(void);
void sys_memory_boot_pak(void);
void sys_memory_report(void);
void sys_stack_check(void);

void sys_log_write(const char *s, uint32_t n);
void sys_error(const char *fmt, ...) __attribute__((noreturn, format(printf, 1, 2)));
void sys_cache_writeback(void *p, uint32_t n);

void sys_pad_read(d64_pad_t *p1, d64_pad_t *p2);

int sys_cart_bind(uint32_t rom_offset, uint32_t bytes);
uint32_t sys_cart_size(void);
int sys_read_start(void *dst, uint32_t off, uint32_t n);
int sys_read_poll(void);
uint64_t sys_io_total_us(void);

uint32_t sys_time_us(void);
uint32_t sys_profile_ticks(void);
uint32_t sys_profile_us(uint32_t ticks);

unsigned sys_display_modes(void);
unsigned sys_display_mode(void);
uint16_t sys_display_width(void);
uint16_t sys_display_height(void);
void sys_display_set(unsigned mode);
void sys_display_set_filter(unsigned vi_filter);
unsigned sys_display_filter(void);

int sys_shot(const char *name);
void sys_quit(int code) __attribute__((noreturn));

/* TLB code unit platform hooks. */
void sys_code_init(void);
const void *sys_code_find(const char *name, uint32_t *pages);
void sys_code_load(const void *unit, void *const *frames, uint32_t count);
void sys_code_unload(const void *unit);
unsigned sys_code_wired(void);
unsigned sys_code_entries(void);
void sys_code_probe(const void *unit, int loaded);
void sys_code_before_call(const void *unit);
int sys_code_context_ok(void);

/* Audio hooks. */
void sys_snd_init(const uint8_t *sfx_base, const d64_sfx_hdr_t *hdr);
void sys_snd_play_3d(unsigned sfx_id, uint8_t vol, int8_t pan);
void sys_snd_play(unsigned sfx_id);
void sys_snd_frame(void);

/* 32 KiB cartridge SRAM save hooks. */
#define D64_SRAM_BYTES 32768u

int sys_save_init(void);                                          /* returns 1 if 32 KiB SRAM ready, 0 if absent */
int sys_save_present(void);                                       /* returns 1 if SRAM available, else 0 */
int sys_save_read(void *dst, uint32_t offset, uint32_t n);        /* 0 on success, -1 on error */
int sys_save_write(const void *src, uint32_t offset, uint32_t n); /* 0 on success, -1 on error */

#endif
