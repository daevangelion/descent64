/* SPDX-License-Identifier: MIT */
/* Boot-only TLB code unit `init`: executed once during code_boot(), then unloaded. */
#include <stdint.h>
#include "engine/core/log.h"

uint32_t d64_unit_init(uint32_t arg)
{
    (void)arg;
    log_printf("code: init unit executed in kseg2\n");
    return 0xd6400001u;
}
