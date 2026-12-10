/* SPDX-License-Identifier: MIT */
/* Linked into `front` TLB code unit: Expansion Pak display resolution switching. */
#include <libdragon.h>
#include "d64/gpu.h"
#include "engine/core/log.h"
#include "engine/core/sys.h"
#include "plat/n64/surfaces.h"

static const resolution_t pak_modes[SYS_DISPLAY_MODES] = {
    { .width = 320, .height = 240, .interlaced = INTERLACE_OFF },
    { .width = 640, .height = 240, .interlaced = INTERLACE_OFF },
    { .width = 640, .height = 400, .interlaced = INTERLACE_FULL }
};

void sys_display_set(unsigned mode)
{
    if (!sys_display_pak)
        return;
    if (mode >= SYS_DISPLAY_MODES)
        mode = 0u;
    if ((uint32_t)pak_modes[mode].width == display_get_width() &&
        (uint32_t)pak_modes[mode].height == display_get_height())
        return;
    if (d64_gpu_in_frame())
        sys_error("display: mode change inside a frame");
    d64_gpu_finish();
    display_change(pak_modes[mode], DEPTH_16_BPP, 3, GAMMA_NONE, FILTERS_DISABLED);
    log_printf("display: mode=%u %ldx%ld%s\n", mode,
               (long)pak_modes[mode].width, (long)pak_modes[mode].height,
               mode == 2u ? " interlaced" : "");
}
