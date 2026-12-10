/* SPDX-License-Identifier: MIT */
/* Cart entry point: boot memory carve, banked display surfaces, RSP GPU, frozen heap, run app. */
#include <libdragon.h>
#include "d64/gpu.h"
#include "engine/core/app.h"
#include "engine/core/log.h"
#include "engine/core/sys.h"
#include "plat/n64/heap.h"
#include "plat/n64/surfaces.h"

#ifndef D64_TEST
#define D64_TEST 0
#endif

int main(void)
{
    sys_memory_boot();
    debug_init_isviewer();
    sys_display_boot();
    timer_init();
    joypad_init();
    d64_gpu_init();

    /* Freeze wrapped heap once libdragon/display/joypad/rdpq/audio boot allocations finish.
     * Note: sys_snd_init allocates audio_init inside D64_MEM_audio, so we freeze immediately
     * after app boot or before d64_app_run? Let's init audio before freezing, inside app?
     * Even cleaner: pre-init audio hardware right here in main, then freeze BEFORE d64_app_run! */
    sys_snd_init(NULL, NULL);
    sys_heap_freeze();

    log_printf("descent64: boot complete (D64_TEST=%d)\n", D64_TEST);
    d64_app_run(D64_TEST);
    return 0;
}
