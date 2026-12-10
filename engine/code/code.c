/* SPDX-License-Identifier: MIT */
/* Demand-loaded 4 KiB TLB code unit manager (ported from MIT tr64/build64). */
#include <limits.h>
#include <string.h>
#include "d64/code.h"
#include "d64/mem.h"
#include "engine/mem/pool.h"
#include "engine/core/sys.h"
#include "engine/core/log.h"
#include "units.h"

typedef uint32_t (*entry_t)(uint32_t);
#define DECLARE(n) extern uint32_t d64_unit_##n(uint32_t);
D64_UNITS(DECLARE)
#undef DECLARE

#define FRAME_COUNT (D64_BYTES_code / 4096u)

typedef struct {
    const char *name;
    entry_t entry;
    const void *handle;
    uint32_t pages;
    int loaded;
    void *frames[FRAME_COUNT];
} unit_t;

#define ROW(n) { #n, d64_unit_##n, NULL, 0, 0, { NULL } },
static unit_t units[] = { D64_UNITS(ROW) };
#undef ROW

static mem_slots_t frames;
static uint32_t bitmap[(FRAME_COUNT + 31u) / 32u];

enum { CODE_OFF, CODE_BOOT, CODE_IDLE, CODE_LOADING, CODE_FRAME };
static unsigned phase;
static unsigned loading_depth;
static unsigned dispatch_depth;
static unsigned frame_loads;
static uint32_t call_total;
static uint32_t load_total;
static d64_code_frame_fn frame_handler;
static void *frame_ctx;

static void context_check(void)
{
    if (phase == CODE_OFF)
        sys_error("code: not booted");
    if (!sys_code_context_ok())
        sys_error("code: requires IRQ-enabled resident context");
}

static unit_t *find_unit(const char *name)
{
    if (!name)
        sys_error("code: NULL unit name");
    for (unsigned i = 0; i < sizeof(units) / sizeof(units[0]); ++i) {
        if (units[i].name == name || !strcmp(units[i].name, name))
            return &units[i];
    }
    sys_error("code unit %s unknown", name);
}

static void transition_check(void)
{
    context_check();
    if (dispatch_depth)
        sys_error("code: transition while unit executing");
    if (phase != CODE_BOOT && phase != CODE_LOADING && phase != CODE_FRAME)
        sys_error("code: transition outside loading/frame point");
}

void code_load(const char *name)
{
    unit_t *u;
    transition_check();
    u = find_unit(name);
    if (phase != CODE_BOOT && !strcmp(u->name, "init"))
        sys_error("code unit init is boot-only");
    if (u->loaded)
        sys_error("code unit %s already loaded", name);
    uint32_t free_frames = frames.count - frames.used;
    if (!u->pages || u->pages > free_frames)
        sys_error("pool code cannot fit unit %s pages=%lu free=%lu",
                  name, (unsigned long)u->pages, (unsigned long)free_frames);
    if (sys_code_entries() + (u->pages + 1u) / 2u > 32u)
        sys_error("code unit %s exceeds TLB capacity", name);
    if (phase == CODE_FRAME && frame_loads)
        sys_error("code: more than one load per frame");

    for (uint32_t i = 0; i < u->pages; ++i)
        u->frames[i] = mem_slots_take(&frames, 1u, 4096u);
    sys_code_load(u->handle, u->frames, u->pages);
    sys_code_probe(u->handle, 1);
    u->loaded = 1;
    if (phase == CODE_FRAME)
        ++frame_loads;
    ++load_total;
    log_printf("code: load %s pages=%lu first=%08lx\n",
               name, (unsigned long)u->pages,
               (unsigned long)(uintptr_t)u->frames[0]);
}

void code_unload(const char *name)
{
    unit_t *u;
    transition_check();
    u = find_unit(name);
    if (!u->loaded)
        sys_error("code unit %s not loaded", name);
    sys_code_unload(u->handle);
    sys_code_probe(u->handle, 0);
    u->loaded = 0;
    for (uint32_t i = 0; i < u->pages; ++i)
        mem_slots_release(&frames, u->frames[i], 1u);
    log_printf("code: unload %s released=%lu\n", name, (unsigned long)u->pages);
}

int code_is_loaded(const char *name)
{
    context_check();
    return find_unit(name)->loaded;
}

uint32_t code_call(const char *name, uint32_t arg)
{
    unit_t *u;
    uint32_t result;
    context_check();
    u = find_unit(name);
    ++call_total;
    if (dispatch_depth)
        sys_error("code: unit dispatch re-entry");
    sys_code_before_call(u->handle);
    dispatch_depth = 1;
    result = u->entry(arg);
    dispatch_depth = 0;
    return result;
}

void code_loading_begin(void)
{
    context_check();
    if (dispatch_depth)
        sys_error("code: loading scope while unit executing");
    if (phase != CODE_IDLE && phase != CODE_LOADING)
        sys_error("code: invalid loading scope entry");
    if (loading_depth == UINT_MAX)
        sys_error("code: loading scope overflow");
    ++loading_depth;
    phase = CODE_LOADING;
}

void code_loading_end(void)
{
    context_check();
    if (dispatch_depth)
        sys_error("code: loading scope while unit executing");
    if (phase != CODE_LOADING || !loading_depth)
        sys_error("code: loading scope not open");
    if (!--loading_depth)
        phase = CODE_IDLE;
}

void code_set_frame_handler(d64_code_frame_fn fn, void *ctx)
{
    context_check();
    if (phase != CODE_LOADING || dispatch_depth)
        sys_error("code: frame handler requires loading state");
    frame_handler = fn;
    frame_ctx = ctx;
}

void code_frame(uint32_t frame)
{
    context_check();
    if (phase != CODE_IDLE || dispatch_depth)
        sys_error("code: invalid frame transition");
    frame_loads = 0;
    phase = CODE_FRAME;
    if (frame_handler)
        frame_handler(frame, frame_ctx);
    phase = CODE_IDLE;
}

void code_stats(uint32_t *calls, uint32_t *loads)
{
    if (calls)
        *calls = call_total;
    if (loads)
        *loads = load_total;
}

void code_log(void)
{
    log_printf("code: frames used=%lu free=%lu tlb_entries=%u wired=%u\n",
               (unsigned long)frames.used,
               (unsigned long)(frames.count - frames.used),
               sys_code_entries(), sys_code_wired());
}

void code_boot(void)
{
    uint32_t sig;
    if (phase != CODE_OFF)
        sys_error("code: duplicate boot");
    phase = CODE_BOOT;
    sys_code_init();
    mem_slots_init(&frames, D64_MEM_code, 4096u, bitmap, (FRAME_COUNT + 31u) / 32u);
    for (unsigned i = 0; i < sizeof(units) / sizeof(units[0]); ++i)
        units[i].handle = sys_code_find(units[i].name, &units[i].pages);
    code_load("init");
    sig = code_call("init", 0u);
    if (sig != 0xd6400001u)
        sys_error("code init signature %08lx", (unsigned long)sig);
    code_unload("init");
    phase = CODE_IDLE;
    code_log();
    log_flush();
}
