/* SPDX-License-Identifier: MIT */
#ifndef D64_LIMITS_H
#define D64_LIMITS_H

#define D64_WIDTH              320u
#define D64_HEIGHT             240u
#define D64_PAK_MAX_W          640u
#define D64_PAK_MAX_H          400u
#define D64_PAK_FB_BYTES       (D64_PAK_MAX_W * D64_PAK_MAX_H * 2u) /* 512,000 B -> aligned 512 KiB */
#define D64_PAK_FB_STRIDE      (512u * 1024u)

#define D64_RDRAM_BYTES        (4u * 1024u * 1024u)
#define D64_RDRAM_PAK          (8u * 1024u * 1024u)
#define D64_CART_BYTES         (64u * 1024u * 1024u)
#define D64_PACK_OFFSET        (1024u * 1024u) /* 0x100000: resident ELF + tlbcode below 1 MiB */

#define D64_IO_PIECE           4096u
#define D64_IO_FRAME           (32u * 1024u)
#define D64_IO_REQUESTS        16u

#define D64_FILE_HEADER        32u
#define D64_FILE_ENTRY         16u
#define D64_FILE_MAX           128u

#define D64_MAX_LEVELS         32u
#define D64_MAX_SEGS           900u
#define D64_MAX_MATERIALS      320u
#define D64_MAX_PLAYERS        8u
#define D64_LOCAL_PLAYERS_MAX  4u
#define D64_MAX_ROBOTS         128u
#define D64_MAX_ITEMS          192u
#define D64_MAX_DOORS          160u
#define D64_MAX_SHOTS          64u
#define D64_MAX_DEBRIS         32u

#define D64_TICK_HZ            30u
#define D64_TICK_US            33333u

#endif
