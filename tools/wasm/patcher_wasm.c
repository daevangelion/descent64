/* SPDX-License-Identifier: MIT */
/*
 * patcher_wasm.c — WebAssembly entrypoint for Descent 64 ROM patcher.
 *
 * Author: daevangelion
 * Implements strictly from docs/formats/gmbk-wasm-patcher.md.
 */
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

#include "d64_cook.h"

extern void wasm_heap_reset(void);

__attribute__((export_name("wasm_alloc")))
void *wasm_alloc(size_t n)
{
    return malloc(n);
}

__attribute__((export_name("wasm_reset")))
void wasm_reset(void)
{
    wasm_heap_reset();
}

__attribute__((export_name("wasm_patch_rom")))
int wasm_patch_rom(const uint8_t *base_rom, uint32_t base_len,
                   const uint8_t *hog, uint32_t hog_len,
                   const uint8_t *pig, uint32_t pig_len,
                   const uint8_t *gmbk, uint32_t gmbk_len,
                   uint32_t *out_ptr, uint32_t *out_len,
                   uint32_t *out_edition, uint32_t *out_levels)
{
    if (out_ptr)     *out_ptr     = 0u;
    if (out_len)     *out_len     = 0u;
    if (out_edition) *out_edition = 0u;
    if (out_levels)  *out_levels  = 0u;

    if (!base_rom || base_len < 0x5000u || !out_ptr || !out_len) {
        fprintf(stderr, "patcher: invalid base ROM or output pointer\n");
        return -1;
    }

    int want_real = (hog != NULL && hog_len > 0u && pig != NULL && pig_len > 0u);
    int synth_mode = want_real ? 0 : 1;

    printf("patcher: cooking D64F pack (hog=%u B, pig=%u B, gmbk=%u B)\n",
           (unsigned)hog_len, (unsigned)pig_len, (unsigned)gmbk_len);

    uint8_t *pack_buf = NULL;
    size_t pack_len = 0u;
    d64_cook_info_t info;
    if (d64_cook_pack_mem(hog, (size_t)hog_len,
                          pig, (size_t)pig_len,
                          gmbk, (size_t)gmbk_len,
                          synth_mode,
                          &pack_buf, &pack_len, &info) != 0 || !pack_buf || pack_len == 0u) {
        free(pack_buf);
        fprintf(stderr, "patcher: failed to cook D64F pack\n");
        return -2;
    }

    if (want_real && info.edition == D64_EDITION_SYNTH) {
        free(pack_buf);
        fprintf(stderr, "patcher: unrecognized DESCENT.HOG / DESCENT.PIG format (expected Descent 1 Registered v1.4a or Shareware v1.4)\n");
        return -4;
    }

    printf("patcher: cooked pack (%u bytes = %.2f MiB, edition=%u, levels=%u, songs=%u)\n",
           (unsigned)pack_len, (double)pack_len / 1048576.0,
           (unsigned)info.edition, (unsigned)info.level_count, (unsigned)info.song_count);

    uint8_t *patched_rom = NULL;
    size_t patched_len = 0u;
    if (d64_patch_rom_mem(base_rom, (size_t)base_len,
                          pack_buf, pack_len,
                          &patched_rom, &patched_len) != 0 || !patched_rom || patched_len == 0u) {
        free(pack_buf);
        free(patched_rom);
        fprintf(stderr, "patcher: failed to splice pack into base ROM TOC0\n");
        return -3;
    }

    free(pack_buf);

    printf("patcher: patched N64 ROM ready (%u bytes = %.2f MiB)\n",
           (unsigned)patched_len, (double)patched_len / 1048576.0);

    *out_ptr = (uint32_t)(uintptr_t)patched_rom;
    *out_len = (uint32_t)patched_len;
    if (out_edition) *out_edition = info.edition;
    if (out_levels)  *out_levels  = info.level_count;
    return 0;
}
