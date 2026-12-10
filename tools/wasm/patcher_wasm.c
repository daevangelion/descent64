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
#include <string.h>

#include "d64_cook.h"

extern void wasm_heap_reset(void);

#define WASM_D2_MAX_FILES 16u
#define WASM_D2_NAME_MAX  64u

static d64_cook_vfile_t g_d2_files[WASM_D2_MAX_FILES];
static char             g_d2_names[WASM_D2_MAX_FILES][WASM_D2_NAME_MAX];
static uint32_t         g_d2_nfiles = 0u;

__attribute__((export_name("wasm_d2_clear")))
void wasm_d2_clear(void)
{
    memset(g_d2_files, 0, sizeof(g_d2_files));
    memset(g_d2_names, 0, sizeof(g_d2_names));
    g_d2_nfiles = 0u;
}

__attribute__((export_name("wasm_d2_add_file")))
int wasm_d2_add_file(const char *name, const uint8_t *data, uint32_t len)
{
    if (!name || !name[0] || !data || len == 0u)
        return -1;

    /* Replace existing entry if the same filename is registered twice. */
    for (uint32_t i = 0u; i < g_d2_nfiles; ++i) {
        if (strcasecmp(g_d2_names[i], name) == 0) {
            g_d2_files[i].data = data;
            g_d2_files[i].len  = (size_t)len;
            return 0;
        }
    }

    if (g_d2_nfiles >= WASM_D2_MAX_FILES)
        return -2;

    uint32_t idx = g_d2_nfiles++;
    size_t nlen = strlen(name);
    if (nlen >= WASM_D2_NAME_MAX)
        nlen = WASM_D2_NAME_MAX - 1u;
    memcpy(g_d2_names[idx], name, nlen);
    g_d2_names[idx][nlen] = '\0';

    g_d2_files[idx].name = g_d2_names[idx];
    g_d2_files[idx].data = data;
    g_d2_files[idx].len  = (size_t)len;
    return 0;
}

__attribute__((export_name("wasm_alloc")))
void *wasm_alloc(size_t n)
{
    return malloc(n);
}

__attribute__((export_name("wasm_reset")))
void wasm_reset(void)
{
    wasm_d2_clear();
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

__attribute__((export_name("wasm_patch_rom_d2")))
int wasm_patch_rom_d2(const uint8_t *base_rom, uint32_t base_len,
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

    if (g_d2_nfiles == 0u) {
        fprintf(stderr, "patcher: no Descent 2 files registered (call wasm_d2_add_file first)\n");
        return -1;
    }

    printf("patcher: cooking Descent 2 D64F pack (%u virtual files, gmbk=%u B)\n",
           (unsigned)g_d2_nfiles, (unsigned)gmbk_len);

    uint8_t *pack_buf = NULL;
    size_t pack_len = 0u;
    d64_cook_info_t info;
    if (d64_cook_pack_d2_mem(g_d2_files, (size_t)g_d2_nfiles,
                             gmbk, (size_t)gmbk_len,
                             &pack_buf, &pack_len, &info) != 0 || !pack_buf || pack_len == 0u) {
        free(pack_buf);
        fprintf(stderr, "patcher: failed to cook Descent 2 D64F pack\n");
        return -2;
    }

    printf("patcher: cooked Descent 2 pack (%u bytes = %.2f MiB, edition=%u, levels=%u, songs=%u)\n",
           (unsigned)pack_len, (double)pack_len / 1048576.0,
           (unsigned)info.edition, (unsigned)info.level_count, (unsigned)info.song_count);

    uint8_t *patched_rom = NULL;
    size_t patched_len = 0u;
    if (d64_patch_rom_mem(base_rom, (size_t)base_len,
                          pack_buf, pack_len,
                          &patched_rom, &patched_len) != 0 || !patched_rom || patched_len == 0u) {
        free(pack_buf);
        free(patched_rom);
        fprintf(stderr, "patcher: failed to splice Descent 2 pack into base ROM TOC0\n");
        return -3;
    }

    free(pack_buf);

    printf("patcher: patched Descent 2 N64 ROM ready (%u bytes = %.2f MiB)\n",
           (unsigned)patched_len, (double)patched_len / 1048576.0);

    *out_ptr = (uint32_t)(uintptr_t)patched_rom;
    *out_len = (uint32_t)patched_len;
    if (out_edition) *out_edition = info.edition;
    if (out_levels)  *out_levels  = info.level_count;
    return 0;
}
