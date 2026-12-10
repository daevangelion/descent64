/* SPDX-License-Identifier: MIT */
/* Resident, allocation-free fatal screen using libdragon crashqr.h. */
#include <libdragon.h>
#include <crashqr.h>
#include <stdarg.h>
#include <stdint.h>
#include <string.h>
#include "d64/limits.h"
#include "engine/core/fmt.h"
#include "engine/core/log.h"
#include "engine/core/sys.h"
#include "plat/n64/fatal.h"
#include "plat/n64/harness.h"
#include "plat/n64/surfaces.h"

extern void (*__assert_func_ptr)(const char *, int, const char *, const char *);
static unsigned reporting;

/* Supply SDK register name tables so libdragon's interactive inspector.o is never linked. */
const char *__mips_gpr[34] = {
    "zr","at","v0","v1","a0","a1","a2","a3","t0","t1","t2","t3","t4","t5","t6","t7",
    "s0","s1","s2","s3","s4","s5","s6","s7","t8","t9","k0","k1","gp","sp","s8","ra","lo","hi"
};
const char *__mips_fpreg[32] = {
    "$f0","$f1","$f2","$f3","$f4","$f5","$f6","$f7","$f8","$f9","$f10","$f11","$f12","$f13","$f14","$f15",
    "$f16","$f17","$f18","$f19","$f20","$f21","$f22","$f23","$f24","$f25","$f26","$f27","$f28","$f29","$f30","$f31"
};

static const char glyph_names[] = "0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZ-/: _.,=+!?()[]<>*&|%#\\\"';^~@${}`";
static const uint16_t glyph_bits[] = {
    31599,11415,29671,29647,23497,31183,31215,29257,31727,31695,
    11245,27566,31015,27502,31207,31204,31083,23533,29847,4718,
    23469,18727,24429,24445,31599,31716,31609,31661,31183,29842,
    23407,23402,23421,23213,23186,29351,448,4772,1040,
    0,7,2,20,3640,1488,9346,29378,5265,17556,13459,25750,5393,17492,2728,
    10923,9362,21157,24445,18569,23040,9216,1044,10752,1920,31719,15602,13715,25814,17408
};

static struct { uint16_t *fb; unsigned w, h, kx, ky, lh, qs; } scr;
#define QR_X  (D64_WIDTH - CRASHQR_EDGE * scr.qs)
#define QR_Y  (scr.lh - CRASHQR_EDGE * scr.qs)
#define STRIP (QR_X - 4u)

static uint16_t glyph_of(unsigned char c)
{
    const char *p;
    if (c >= 'a' && c <= 'z')
        c = (unsigned char)(c - 'a' + 'A');
    p = strchr(glyph_names, c);
    return glyph_bits[p && c ? (size_t)(p - glyph_names) : 46u];
}

static void dot(unsigned x, unsigned y, uint16_t colour)
{
    uint16_t *p = scr.fb + (y << scr.ky) * scr.w + (x << scr.kx);
    uint16_t *q = p + (scr.ky ? scr.w : 0u);
    p[0] = p[scr.kx] = q[0] = q[scr.kx] = colour;
}

static unsigned text(unsigned y, const char *s, unsigned rows, uint16_t colour)
{
    unsigned x = 4, end = y + 6 * rows;
    for (unsigned n = 0; s && *s && n < 512 && y < end && y + 5 < scr.lh; ++s, ++n) {
        unsigned char c = (unsigned char)*s;
        if (c == '\r')
            continue;
        if (c == '\n' || x + 3 > STRIP) {
            x = 4;
            y += 6;
            if (c == '\n')
                continue;
        }
        if (y >= end || y + 5 >= scr.lh)
            break;
        uint16_t bits = glyph_of(c == '\t' ? ' ' : c);
        for (unsigned r = 0; r < 5; ++r)
            for (unsigned col = 0; col < 3; ++col)
                if (bits & (1u << (14u - r * 3u - col)))
                    dot(x + col, y + r, colour);
        x += 4;
    }
    return y + 6;
}

static unsigned row(unsigned y, uint16_t colour, const char *fmt, ...) __attribute__((format(printf, 3, 4)));
static unsigned row(unsigned y, uint16_t colour, const char *fmt, ...)
{
    char line[48];
    va_list ap;
    va_start(ap, fmt);
    d64_vsnprintf(line, sizeof(line), fmt, ap);
    va_end(ap);
    return text(y, line, 1, colour);
}

static void show_vi(void)
{
    const vi_timing_preset_t *p = &VI_TIMING_NTSC;
    int tv = get_tv_type();
    if (tv == TV_PAL)
        p = &VI_TIMING_PAL;
    else if (tv == TV_MPAL)
        p = &VI_TIMING_MPAL;
    *VI_CTRL = 0;
    *VI_ORIGIN = PhysicalAddr(scr.fb);
    *VI_WIDTH = scr.w;
    *VI_V_INTR = 2;
    *VI_BURST = p->vi_burst;
    *VI_V_TOTAL = p->vi_v_total;
    *VI_H_TOTAL = p->vi_h_total;
    *VI_H_TOTAL_LEAP = p->vi_h_total_leap;
    *VI_V_BURST = p->vi_v_burst;
    *VI_H_VIDEO = VI_H_VIDEO_SET(p->display.x0, p->display.x0 + p->display.width);
    *VI_V_VIDEO = VI_V_VIDEO_SET(p->display.y0, p->display.y0 + p->display.height);
    *VI_X_SCALE = (scr.w << 10) / p->display.width;
    *VI_Y_SCALE = (scr.h << 11) / p->display.height;
    if (p->display.x0 < 128 && *VI_X_SCALE == 0x200)
        *VI_X_SCALE = 0x201;
    __asm__ volatile("sync" ::: "memory");
    *VI_CTRL = VI_PIXEL_ADVANCE_DEFAULT | VI_AA_MODE_NONE | VI_CTRL_TYPE_16_BPP;
}

typedef struct {
    int kind;
    const char *message;
    const char *detail;
    const reg_block_t *regs;
    uint32_t origin;
} fatal_t;

static void show_fatal(const fatal_t *f) __attribute__((noreturn));
static void show_fatal(const fatal_t *f)
{
    crashqr_t rec;
    char symbol[CRASHQR_CHARS + 1];
    unsigned y = 4;

    disable_interrupts();
    if (++reporting > 2u) {
        for (;;)
            __asm__ volatile("nop");
    }

    scr.fb = UncachedAddr((void *)sys_fb_base());
    scr.w = D64_WIDTH;
    scr.h = D64_HEIGHT;
    if (sys_display_pak && display_get_width()) {
        scr.fb = UncachedAddr((void *)D64_PAK_FB0);
        scr.w = display_get_width();
        scr.h = display_get_height();
    }
    scr.kx = scr.w > D64_WIDTH;
    scr.ky = scr.h > D64_HEIGHT;
    scr.lh = scr.ky ? 200u : D64_HEIGHT;
    scr.qs = scr.ky ? 2u : 3u;

    /* Stop AI DMA immediately without allocating or waiting. */
    *(volatile uint32_t *)0xa4500008u = 0;
    *(volatile uint32_t *)0xa450000cu = 0;
    __asm__ volatile("sync" ::: "memory");

    if (reporting == 2u) {
        text(scr.lh - 14, "NESTED FATAL", 1, 0xf801u);
        show_vi();
        if (th_present()) {
            th_screenshot(scr.fb, (int)scr.w, (int)scr.h, 2);
            th_exit(1);
        }
        for (;;)
            __asm__ volatile("nop");
    }

    crashqr_capture(&rec, f->kind, f->regs, f->detail);
    if (f->kind != CRASHQR_EXCEPTION)
        rec.ra = f->origin;
    uint32_t sp_status = *SP_STATUS;
    uint32_t dp_status = *DP_STATUS;
    *SP_STATUS = SP_WSTATUS_SET_HALT;
    *DP_STATUS = DP_WSTATUS_SET_FREEZE | DP_WSTATUS_SET_FLUSH;

    log_flush();
    for (unsigned i = 0; i < scr.w * scr.h; ++i)
        scr.fb[i] = 0x1001u;

    y = text(y, "D64 FATAL", 1, 0xf801u);
    y = text(y, f->message, 6, 0xffffu);
    y = row(y, 0xafffu, "PC %08lX", (unsigned long)rec.pc);
    y = row(y, 0xafffu, "RA %08lX", (unsigned long)rec.ra);
    y = row(y, 0xafffu, "SP %08lX", (unsigned long)rec.gpr[29]);
    y = row(y, 0xafffu, "CAUSE %08lX", (unsigned long)rec.cause);
    y = row(y, 0xafffu, "BVA %08lX", (unsigned long)rec.badvaddr);
    y = row(y, 0xafffu, "SPST %08lX", (unsigned long)sp_status);
    (void)row(y, 0xafffu, "DPST %08lX", (unsigned long)dp_status);

    unsigned n = crashqr_text(symbol, &rec);
    crashqr_draw(scr.fb, scr.w, QR_X << scr.kx, QR_Y << scr.ky,
                 scr.qs << scr.kx, scr.qs << scr.ky, symbol, n, 0x0001u, 0xffffu);
    log_printf("d64 fatal: %s\nfatal-qr: %s\n", f->message, symbol);
    log_flush();
    show_vi();
    if (th_present()) {
        th_screenshot(scr.fb, (int)scr.w, (int)scr.h, 2);
        th_exit(1);
    }
    for (;;)
        __asm__ volatile("nop");
}

static struct { int kind; const char *message; uint32_t origin; } pending;

static void fatal_message(int kind, const char *message, uint32_t origin) __attribute__((noreturn, noinline));
static void fatal_message(int kind, const char *message, uint32_t origin)
{
    if (reporting)
        show_fatal(NULL);
    pending.kind = kind;
    pending.message = message;
    pending.origin = origin;
    __asm__ volatile("break 0x52" ::: "memory");
    for (;;)
        __asm__ volatile("nop");
}

void sys_fatal_message(const char *message, uint32_t origin)
{
    fatal_message(CRASHQR_ERROR, message, origin);
}

void sys_fatal_exception(exception_t *ex)
{
    if (reporting)
        show_fatal(NULL);
    if (ex->code == EXCEPTION_CODE_BREAKPOINT && pending.message) {
        fatal_t f = { pending.kind, pending.message, pending.message, ex->regs, pending.origin };
        show_fatal(&f);
    }
    char message[160];
    uint32_t pc = ex->regs->epc;
    d64_snprintf(message, sizeof(message), "EXCEPTION %u EPC %08lX: %s",
                 (unsigned)ex->code, (unsigned long)pc, ex->info ? ex->info : "");
    fatal_t f = { CRASHQR_EXCEPTION, message, ex->info ? ex->info : message, ex->regs, pc };
    show_fatal(&f);
}

void exception_default_handler(exception_t *ex) { sys_fatal_exception(ex); }
void __inspector_exception(exception_t *ex) { sys_fatal_exception(ex); }

void __inspector_assertion(const char *expression, const char *fmt, va_list ap)
{
    char detail[128], message[256];
    if (fmt)
        d64_vsnprintf(detail, sizeof(detail), fmt, ap);
    else
        detail[0] = '\0';
    d64_snprintf(message, sizeof(message), "ASSERT %s %s", expression ? expression : "", detail);
    fatal_message(CRASHQR_ASSERT, message, (uint32_t)(uintptr_t)__builtin_return_address(0));
}

void __wrap_debug_assert_func_f(const char *file, int line, const char *fn,
                                const char *expr, const char *fmt, ...)
{
    char detail[128], message[256];
    va_list ap;
    va_start(ap, fmt);
    if (fmt)
        d64_vsnprintf(detail, sizeof(detail), fmt, ap);
    else
        detail[0] = '\0';
    va_end(ap);
    d64_snprintf(message, sizeof(message), "%s:%d %s ASSERT %s %s",
                 file ? file : "", line, fn ? fn : "", expr ? expr : "", detail);
    fatal_message(CRASHQR_ASSERT, message, (uint32_t)(uintptr_t)__builtin_return_address(0));
}

static void assertion_cb(const char *file, int line, const char *fn, const char *expr)
{
    __wrap_debug_assert_func_f(file, line, fn, expr, NULL);
}

void sys_fatal_install(void)
{
    __assert_func_ptr = assertion_cb;
}

void __rsp_crash(const char *file, int line, const char *fn, const char *fmt, ...)
{
    char detail[128], message[256];
    va_list ap;
    va_start(ap, fmt);
    if (fmt)
        d64_vsnprintf(detail, sizeof(detail), fmt, ap);
    else
        detail[0] = '\0';
    va_end(ap);
    d64_snprintf(message, sizeof(message), "RSP FATAL %s:%d %s %s",
                 file ? file : "", line, fn ? fn : "", detail);
    sys_fatal_message(message, (uint32_t)(uintptr_t)__builtin_return_address(0));
}
