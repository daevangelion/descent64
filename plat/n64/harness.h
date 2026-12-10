/* SPDX-License-Identifier: MIT */
#ifndef D64_PLAT_N64_HARNESS_H
#define D64_PLAT_N64_HARNESS_H

#include <libdragon.h>
#include <stdint.h>

#define TH_REG_CMD   0x13FE0000u /* write: 1=screenshot, 2=exit */
#define TH_REG_ARG0  0x13FE0004u /* screenshot: RDRAM phys addr / exit: code */
#define TH_REG_ARG1  0x13FE0008u /* screenshot: (width<<16)|height */
#define TH_REG_ARG2  0x13FE000Cu /* screenshot: bytes per pixel (2 or 4) */
#define TH_REG_MAGIC 0x13FE0010u /* read: 0x54455354 "TEST" */

void sys_sdk_log_write(const char *s, uint32_t n);
extern uint32_t sys_vi_late;

static inline bool th_present(void)
{
    return io_read(TH_REG_MAGIC) == 0x54455354u;
}

static inline void th_screenshot(const void *buffer, int width, int height, int bpp)
{
    if (!th_present())
        return;
    io_write(TH_REG_ARG0, PhysicalAddr(buffer));
    io_write(TH_REG_ARG1, ((uint32_t)width << 16) | (uint32_t)height);
    io_write(TH_REG_ARG2, (uint32_t)bpp);
    io_write(TH_REG_CMD, 1u);
}

static inline void th_exit(int code)
{
    if (!th_present())
        return;
    io_write(TH_REG_ARG0, (uint32_t)code);
    io_write(TH_REG_CMD, 2u);
}

#endif
