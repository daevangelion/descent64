/* SPDX-License-Identifier: MIT */
/* Ported from MIT build64/tr64: libdragon tlbcode driver + TLB probe checks. */
#include <libdragon.h>
#include <tlbcode.h>
#include <stdint.h>
#include "engine/core/log.h"
#include "engine/core/sys.h"
#include "plat/n64/fatal.h"

typedef struct {
    uint32_t mask, hi, lo0, lo1;
} tlb_entry_t;

static void snapshot_tlb(tlb_entry_t rows[32])
{
    disable_interrupts();
    for (uint32_t i = 0; i < 32u; ++i) {
        uint32_t mask, hi, lo0, lo1;
        __asm__ volatile(
            ".set push\n.set noreorder\n"
            "mtc0 %4, $0\nnop\nnop\ntlbr\nnop\nnop\n"
            "mfc0 %0, $5\nmfc0 %1, $10\nmfc0 %2, $2\nmfc0 %3, $3\n"
            ".set pop\n"
            : "=r"(mask), "=r"(hi), "=r"(lo0), "=r"(lo1)
            : "r"(i));
        rows[i].mask = mask;
        rows[i].hi = hi;
        rows[i].lo0 = lo0;
        rows[i].lo1 = lo1;
    }
    enable_interrupts();
}

static void fault_handler(exception_t *ex)
{
    sys_fatal_exception(ex);
}

void sys_code_init(void)
{
    tlbcode_init();
    register_exception_handler(fault_handler);
}

const void *sys_code_find(const char *name, uint32_t *pages)
{
    const tlbcode_unit_t *unit = tlbcode_find(name);
    if (!unit)
        sys_error("code unit %s missing from ROM", name);
    *pages = unit->page_count;
    return unit;
}

void sys_code_load(const void *unit, void *const *frames, uint32_t count)
{
    if (!tlbcode_load((const tlbcode_unit_t *)unit, frames, count))
        sys_error("code unit load failed");
}

void sys_code_unload(const void *unit)
{
    if (!tlbcode_unload((const tlbcode_unit_t *)unit))
        sys_error("code unit unload failed");
}

unsigned sys_code_wired(void)
{
    return tlbcode_wired_entries();
}

unsigned sys_code_entries(void)
{
    tlb_entry_t rows[32];
    unsigned count = 0;
    snapshot_tlb(rows);
    for (unsigned i = 0; i < 32u; ++i) {
        if ((rows[i].lo0 | rows[i].lo1) & 2u)
            ++count;
    }
    return count;
}

void sys_code_probe(const void *handle, int loaded)
{
    const tlbcode_unit_t *unit = (const tlbcode_unit_t *)handle;
    tlb_entry_t rows[32];
    uint32_t mapped = 0;
    snapshot_tlb(rows);
    for (uint32_t page = 0; page < unit->page_count; ++page) {
        uint32_t va = unit->virtual_base + 4096u * page;
        for (uint32_t i = 0; i < 32u; ++i) {
            if (!rows[i].mask && (rows[i].hi & ~8191u) == (va & ~8191u) &&
                (((va & 4096u) ? rows[i].lo1 : rows[i].lo0) & 2u)) {
                ++mapped;
                break;
            }
        }
    }
    if (mapped != (loaded ? unit->page_count : 0u))
        sys_error("code unit %s TLB mismatch mapped=%lu expected=%lu",
                  unit->name, (unsigned long)mapped,
                  (unsigned long)(loaded ? unit->page_count : 0u));
}

void sys_code_before_call(const void *unit)
{
    (void)unit; /* Native TLB hardware fetch enforces residency on cart. */
}

int sys_code_context_ok(void)
{
    uint32_t status = C0_STATUS();
    return (status & C0_STATUS_IE) && !(status & (C0_STATUS_EXL | C0_STATUS_ERL));
}
