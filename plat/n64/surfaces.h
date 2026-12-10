/* SPDX-License-Identifier: MIT */
#ifndef D64_PLAT_N64_SURFACES_H
#define D64_PLAT_N64_SURFACES_H

#include <stdint.h>

/* Expansion Pak upper-4 MiB layout (banks 4-7):
 *   0x80400000..0x8047FFFF (512 KiB): reserved / highmem test guard
 *   0x80480000..0x805FFFFF (3 x 512 KiB): triple-buffered FBs (up to 640x400)
 *   0x80600000..0x806FFFFF (1024 KiB): Pak extra carve region 0 (Bank 6)
 *   0x80700000..0x8077FFFF (512 KiB): Z-buffer isolated in Bank 7
 *   0x80780000..0x807FFFFF (512 KiB): Pak extra carve region 1 (Bank 7 tail)
 */
#define D64_PAK_FB0        0x80480000u
#define D64_PAK_FB_STRIDE  (512u * 1024u)
#define D64_PAK_Z          0x80700000u
#define D64_PAK_ROOM0_BASE 0x80600000u
#define D64_PAK_ROOM0_SIZE (1024u * 1024u)
#define D64_PAK_ROOM1_BASE 0x80780000u
#define D64_PAK_ROOM1_SIZE (512u * 1024u)

/* Stock 4 MiB bank-separated FIXED layout:
 *   Bank 2 top: fb (300 KiB = 0x4B000) at 0x802B5000..0x802FFFFF (strictly Bank 2!)
 *   Bank 3 top: stack (64 KiB) at 0x803F0000..0x803FFFFF,
 *               zbuf (150 KiB = 0x25800) at 0x803CA800..0x803EFFFF (strictly Bank 3!)
 */
extern int sys_display_pak;
extern uint32_t sys_hardware_rdram;

uintptr_t sys_stack_base(void);
uintptr_t sys_z_base(void);
uintptr_t sys_fb_base(void);
void sys_display_boot(void);

#endif
