/* SPDX-License-Identifier: MIT */
/*
 * d64_cook.h — Reusable in-memory Descent 64 D64F pack cooker & N64 ROM TOC0 splicer.
 *
 * Implements strictly from:
 *   - docs/formats/gmbk-wasm-patcher.md
 *   - docs/formats/shareware-d1.md
 *   - docs/formats/d2-ham-pig-snd.md
 */
#ifndef D64_COOK_H
#define D64_COOK_H

#include <stddef.h>
#include <stdint.h>

enum {
    D64_EDITION_SYNTH        = 0u,
    D64_EDITION_D1_SHAREWARE = 1u,
    D64_EDITION_D1_REG       = 2u,
    D64_EDITION_D2_REG       = 3u
};

typedef struct {
    const char    *name;
    const uint8_t *data;
    size_t         len;
} d64_cook_vfile_t;

typedef struct {
    uint32_t edition;     /* D64_EDITION_* */
    uint32_t level_count;
    uint32_t pof_count;
    uint32_t tex_count;
    uint32_t sfx_count;
    uint32_t song_count;
    uint32_t pack_bytes;
} d64_cook_info_t;

/* Cooks a complete big-endian 16-byte-aligned D64F pack (including MIDD/MIDB) in memory.
 * Auto-detects Registered D1 v1.4a vs Shareware D1 (desc14sw) vs synth fallback.
 * Allocates *out_pack (caller frees). Returns 0 on success, -1 on failure. */
int d64_cook_pack_mem(const uint8_t *hog_data, size_t hog_len,
                      const uint8_t *pig_data, size_t pig_len,
                      const uint8_t *gmbk_data, size_t gmbk_len,
                      int synth_mode,
                      uint8_t **out_pack, size_t *out_len,
                      d64_cook_info_t *info);

/* Cooks a complete Descent 2 big-endian 16-byte-aligned D64F pack (including MIDD/MIDB)
 * purely from in-memory virtual files (zero filesystem calls):
 *   Required: DESCENT2.HOG, DESCENT2.HAM, GROUPA.PIG (case-insensitive)
 *   Optional: DESCENT2.S11 / DESCENT2.S22, WATER.PIG, FIRE.PIG, ICE.PIG, ALIEN1.PIG, ALIEN2.PIG
 * Allocates *out_pack (caller frees). Returns 0 on success, -1 on failure. */
int d64_cook_pack_d2_mem(const d64_cook_vfile_t *files, size_t nfiles,
                         const uint8_t *gmbk_data, size_t gmbk_len,
                         uint8_t **out_pack, size_t *out_len,
                         d64_cook_info_t *info);

/* Splices a cooked D64F pack into an N64 libdragon base ROM by updating the TOC0 `.pack`
 * entry size and splicing `pack` at its offset (0x101000), padded to 256 bytes (<= 64 MiB).
 * Allocates *out_rom (caller frees). Returns 0 on success, -1 on failure. */
int d64_patch_rom_mem(const uint8_t *base_rom, size_t base_len,
                      const uint8_t *pack, size_t pack_len,
                      uint8_t **out_rom, size_t *out_len);

#endif /* D64_COOK_H */
