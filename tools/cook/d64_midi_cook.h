/* SPDX-License-Identifier: MIT */
/*
 * d64_midi_cook.h — Pure C99 HMP -> SMF -> libn64midi MIDD/MIDB music cooker.
 *
 * Implements strictly from:
 *   - docs/formats/hmp-midi.md
 *   - docs/formats/gmbk-wasm-patcher.md
 */
#ifndef D64_MIDI_COOK_H
#define D64_MIDI_COOK_H

#include <stddef.h>
#include <stdint.h>
#include "d64_formats.h"

#define D64_GMBK_MAGIC    0x474D424Bu /* "GMBK" */
#define D64_GMBK_VERSION  1u
#define D64_MIDI_ROW_MAX  98304u      /* 96 KiB N64 midi RDRAM pool ceiling */
#define D64_MIDI_RATE     11025u

/* Cooks up to 12 .HMP songs from `hog` (or a built-in synth arpeggio if `synth_mode`
 * or no HMPs exist) using pre-baked `GMBK` v1 bank `gmbk` (or built-in procedural
 * B64A 4-bit ADPCM fallback bank when `gmbk == NULL` or invalid).
 * Allocates `*out_midd` and `*out_midb` (caller frees both).
 * Returns 0 on success, -1 on failure. */
int d64_midi_cook_hog(const d64_hog_t *hog,
                      const uint8_t *gmbk, size_t gmbk_len,
                      int synth_mode,
                      uint8_t **out_midd, size_t *out_midd_len,
                      uint8_t **out_midb, size_t *out_midb_len,
                      uint32_t *out_song_count);

#endif /* D64_MIDI_COOK_H */
