/* SPDX-License-Identifier: MIT */
/* Resident display mode (Pak 320x240/640x240/640x400i/320x240 32B) and VI filter switching.
 * Uses libdragon display_change() with zero framebuffer reallocation (post_boot_allocations=0). */
#include <libdragon.h>
#include "d64/gpu.h"
#include "engine/core/log.h"
#include "engine/core/sys.h"
#include "plat/n64/surfaces.h"

static unsigned s_vi_filter;

static filter_options_t resolve_vi_filter(unsigned vi_filter, bitdepth_t bpp)
{
    if (bpp == DEPTH_32_BPP)
        return (vi_filter == 2u) ? FILTERS_RESAMPLE_ANTIALIAS : FILTERS_DISABLED;
    if (vi_filter == 1u)
        return FILTERS_DEDITHER;
    if (vi_filter == 2u)
        return FILTERS_RESAMPLE_ANTIALIAS_DEDITHER;
    return FILTERS_DISABLED;
}

static void apply_display_config(unsigned mode, unsigned vi_filter)
{
    static const resolution_t modes[SYS_DISPLAY_MODES] = {
        { .width = 320, .height = 240, .interlaced = INTERLACE_OFF },
        { .width = 640, .height = 240, .interlaced = INTERLACE_OFF },
        { .width = 640, .height = 400, .interlaced = INTERLACE_FULL },
        { .width = 320, .height = 240, .interlaced = INTERLACE_OFF }
    };
    bitdepth_t bpp;
    uint32_t nbufs;
    filter_options_t flt;

    if (!sys_display_pak)
        mode = 0u;
    else if (mode >= SYS_DISPLAY_MODES)
        mode = 0u;
    if (vi_filter > 2u)
        vi_filter = 0u;

    if (mode == sys_display_mode() && vi_filter == s_vi_filter)
        return;
    if (d64_gpu_in_frame())
        sys_error("display: mode/filter change inside a frame");

    d64_gpu_finish();
    bpp = (mode == 3u) ? DEPTH_32_BPP : DEPTH_16_BPP;
    nbufs = sys_display_pak ? 3u : 2u;
    flt = resolve_vi_filter(vi_filter, bpp);
    display_change(modes[mode], bpp, nbufs, GAMMA_NONE, flt);
    s_vi_filter = vi_filter;
    log_printf("display: mode=%u %ldx%ld%s %ubpp vi_filter=%u\n", mode,
               (long)modes[mode].width, (long)modes[mode].height,
               mode == 2u ? "i" : "", mode == 3u ? 32u : 16u, vi_filter);
}

void sys_display_set(unsigned mode)
{
    if (!sys_display_pak)
        return;
    apply_display_config(mode, s_vi_filter);
}

void sys_display_set_filter(unsigned vi_filter)
{
    apply_display_config(sys_display_mode(), vi_filter);
}

unsigned sys_display_filter(void)
{
    return s_vi_filter;
}
