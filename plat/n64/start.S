/* SPDX-License-Identifier: MIT */
/* Ported from MIT build64/tr64.
 * First application stack use is below 4 MiB, including constructors.
 * Records true hardware RDRAM (4 MiB or 8 MiB) in sys_hardware_rdram while
 * clamping libdragon's __boot_memsize to stock 4 MiB. */
.set noreorder
.section .boot
.globl __wrap___do_global_ctors
__wrap___do_global_ctors:
    li $sp, 0x803ffff0
    lw $t0, %gp_rel(__boot_memsize)($gp)
    sw $t0, %gp_rel(sys_hardware_rdram)($gp)
    li $t0, 0x00400000
    sw $t0, %gp_rel(__boot_memsize)($gp)
    la $t9, sys_boot_ctors
    jr $t9
    nop
