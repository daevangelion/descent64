/* SPDX-License-Identifier: MIT */
/* Diagnostic TLB code unit `test`. */
#include <stdint.h>

uint32_t d64_unit_test(uint32_t arg)
{
    return (arg ^ 0x5a5a1234u) + 1u;
}
