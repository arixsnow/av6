/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * Copyright (c) 2026, Arka Mondal. All rights reserved.
 * Use of this source code is governed by a BSD-style license that
 * can be found in the LICENSE file.
 */

/*
 * entry.s - AArch64 boot stub for QEMU virt machine
 *
 * When QEMU loads the kernel with (-kernel flag)
 *  : CPU is in EL1 (Exception Level 1 = kernel privilege)
 *  : MMU is OFF (virtual address = physical address)
 *  : Caches may be off
 *  : x0 = DTB (Device Tree Blob) pointer
 *  : PC = 0x40080000
 *
 * Two entry points:
 *      _start              - BSP (CPU 0), called by QEMU at boot
 *      mpentry     - secondary CPUs, called via PSCI CPU_ON
 */

/* PSTATE for EL1h with D, A, I and F masked. */
.equ SPSR_EL1H, 0x3c5

/* SCTLR_EL2: MMU and caches off, the RES1 bits set. */
.equ SCTLR_EL2_OFF, 0x30c50830

/* HCR_EL2: ATA | API | APK | E2H | RW. TGE is 0: the kernel runs at EL1. */
.equ HCR_EL2_63_48, 0x0100
.equ HCR_EL2_47_32, 0x0304
.equ HCR_EL2_31_16, 0x8000

/* CPTR_EL2 with E2H = 1: FPEN and ZEN don't trap. CPACR_EL1 decides. */
.equ CPTR_EL2_NOTRAP, 0x330000

/* CNTHCTL_EL2 with E2H = 1: EL1PCTEN and EL1PTEN. */
.equ CNTHCTL_EL2_EL1, 0xc00

/* ICC_SRE_EL2: SRE and Enable. */
.equ ICC_SRE_EL2_EL1, 0x9

.include "assym.s"

.section .text.boot
.global _start
.global mpentry

_start:
    /* Save DTB pointer before anything clobbers x0 :) */
    mov     x19, x0

    /* Mask all exceptions */
    msr     daifset, #0xf

    /* Drop to EL1 if we entered at EL2 (real firmware / virtualization=on) */
    bl      el_setup

    /*
     * BSP is logical CPU 0 by definition, not derived from MPIDR, which is
     * not a dense 0..N index on real (clustered) hardware. x1= 0 is reused
     * as this CPU's stack-slot index
     */
    mov     x1, #0
    msr     tpidr_el1, x1

    add     x2, x1, #1
    adrp    x3, _stack_base
    add     x3, x3, :lo12:_stack_base
    mov     x4, #0x8000
    mul     x2, x2, x4
    add     x3, x3, x2
    mov     sp, x3

    /* Clear BSS - only BSP does this (uninitialized globals must be zero) */
    adrp    x1, __bss_start
    add     x1, x1, :lo12:__bss_start
    adrp    x2, __bss_end
    add     x2, x2, :lo12:__bss_end
1:
    cmp     x1, x2
    b.ge    2f          /* if x1 >= x2 -> done */
    str     xzr, [x1], #8   /* store zero, then x1 += 8 */
    b       1b
2:
    /*
     * VBAR_EL1 = Vector Base Address Register for EL1
     * isb = Instruction Synchronization Barrier
     * Ensures the CPU sees the new VBAR before executing
     * any further instructions that might cause an exception
     */
    adrp    x0, exception_vectors
    add     x0, x0, :lo12:exception_vectors
    msr     vbar_el1, x0
    isb

    /*
     * Early init at PA. bl is PC-relative, which works regardless
     * of linked address. Sets up console, DTB, allocator, page tables,
     * and enables MMU
     */

    mov     x0, x19
    bl      boot_init

    /*
     * MMU is on now. TTBR0 (identity) and TTBR1 (kernel) both
     * point to the same page table. Same physical memory is
     * accessible via low VA (TTBR0) or high VA (TTBR1).
     *
     * Transition to high VA:
     *      1. VBAR -> high VA (exception go through TTBR1)
     *      2. SP -> high VA (stack goes through TTBR1)
     *      3. Jump to main at high VA (code goes through TTBR1)
     *
     * After this point, the kernel run entirely through TTBR1.
     * TTBR0 keeps the identity map until idmap_retire().
     */

    /* VBAR -> high VA */
    ldr     x0, =exception_vectors
    msr     vbar_el1, x0
    isb

    /* SP -> high VA */
    movz    x0, #0xFFFF, lsl #48
    add     sp, sp, x0

    /* Jump to main at high VA */
    ldr     x1, =main
    br      x1
halt:
    wfe
    b       halt

.size _start, . - _start

/*
 * Secondary CPU entry point
 *
 * PSCI CPU_ON jumps here. x0 = CPU ID
 * MMU is OFF, caches may be off - same state as BSP at boot
 */
mpentry:
    /* x0 = CPU ID (passed by PSCI as context_id) */
    mov     x19, x0

    msr     daifset, #0xf
    bl      el_setup

    msr     tpidr_el1, x19

    /* Setup per-CPU stack */
    add     x2, x19, #1
    adrp    x3, _stack_base
    add     x3, x3, :lo12:_stack_base
    mov     x4, #0x8000
    mul     x2, x2, x4
    add     x3, x3, x2
    mov     sp, x3

    /* VBAR at PA */
    adrp    x0, exception_vectors
    add     x0, x0, :lo12:exception_vectors
    msr     vbar_el1, x0
    isb

    bl      mpboot

    /* Transition to high VA */
    ldr     x0, =exception_vectors
    msr     vbar_el1, x0
    isb

    movz    x0, #0xFFFF, lsl #48
    add     sp, sp, x0

    ldr     x0, =mpmain
    br      x0

    /* Should not return, but just in-case */
    b       halt

.size mpentry, . - mpentry

/*
 * el_setup: return to the caller (address in x30) at EL1 with a known PSTATE
 * and every register that can trap it set. They reset UNKNOWN. Entry
 * above EL2 does not return. Clobbers x0 to x2, preserves the rest.
 */
el_setup:
    mrs     x0, CurrentEL
    cmp     x0, #(3 << 2)
    b.hs    el_unsupported
    cmp     x0, #(2 << 2)
    b.eq    el2_setup

    /* EL1, MMU off. eret to ourselves to set PSTATE. */
.ifdef AV6_DIRTY
    /* DIRTY=1 test build: junk that firmware is free to leave here. */
    mov     x0, #(3 << 20)
    msr     cpacr_el1, x0
    mov     x0, #0x3ff
    msr     cntkctl_el1, x0
    mov     w0, #0x2000
    msr     mdscr_el1, x0
.endif
    mov     w0, #(SCTLR_EL1_OFF & 0xffff)
    movk    w0, #(SCTLR_EL1_OFF >> 16), lsl #16
    msr     sctlr_el1, x0
    isb
    mov     x0, #SPSR_EL1H
    msr     spsr_el1, x0
    adr     x0, el1_enter
    msr     elr_el1, x0
    eret

el2_setup:
.ifdef AV6_DIRTY
    mrs     x0, mpidr_el1
    and     x0, x0, #0xff
    add     x0, x0, #5
    lsl     x0, x0, #48
    msr     vttbr_el2, x0
    mov     x0, #0xffff
    msr     hstr_el2, x0
    msr     cnthctl_el2, xzr
    mov     x0, #-1
    msr     mdcr_el2, x0
    mov     x0, #(3 << 20)
    msr     cpacr_el1, x0
    mov     x0, #0x3ff
    msr     cntkctl_el1, x0
    mov     w0, #0x2000
    msr     mdscr_el1, x0
    mov     x0, #1
    msr     sctlr_el1, x0
.endif
    mov     w0, #(SCTLR_EL2_OFF & 0xffff)
    movk    w0, #(SCTLR_EL2_OFF >> 16), lsl #16
    msr     sctlr_el2, x0
    isb

    movz    x0, #HCR_EL2_63_48, lsl #48
    movk    x0, #HCR_EL2_47_32, lsl #32
    movk    x0, #HCR_EL2_31_16, lsl #16
    msr     hcr_el2, x0
    isb
    /* A cached E2H may outlive the write. */
    tlbi    alle2
    dsb     nsh
    isb

    adr     x0, el2_vectors
    msr     vbar_el2, x0

    /* VMID 0, so broadcast TLBIs reach every CPU. */
    msr     vttbr_el2, xzr

    mov     w0, #(CPTR_EL2_NOTRAP >> 16)
    lsl     w0, w0, #16
    msr     cptr_el2, x0
    msr     hstr_el2, xzr

    mrs     x0, midr_el1
    msr     vpidr_el2, x0
    mrs     x0, mpidr_el1
    msr     vmpidr_el2, x0

    mov     x0, #CNTHCTL_EL2_EL1
    msr     cnthctl_el2, x0
    msr     cntvoff_el2, xzr

    /* HPMN covers every counter, so EL1 owns them all. */
    mrs     x1, id_aa64dfr0_el1
    ubfx    x1, x1, #8, #4              /* PMUVer */
    mov     x0, xzr
    cbz     x1, 1f
    cmp     x1, #0xf
    b.eq    1f
    mrs     x0, pmcr_el0
    ubfx    x0, x0, #11, #5             /* N */
1:  msr     mdcr_el2, x0

    mov     x0, #ICC_SRE_EL2_EL1
    msr     icc_sre_el2, x0
    isb
    msr     ich_hcr_el2, xzr

    /* The rest exists only if the ID registers say so. */
    mrs     x1, id_aa64mmfr1_el1
    ubfx    x1, x1, #40, #4             /* HCX */
    cbz     x1, 1f
    msr     s3_4_c1_c2_2, xzr           /* HCRX_EL2 */
1:  mrs     x1, id_aa64mmfr0_el1
    ubfx    x1, x1, #56, #4             /* FGT */
    cbz     x1, 2f
    msr     s3_4_c1_c1_4, xzr           /* HFGRTR_EL2 */
    msr     s3_4_c1_c1_5, xzr           /* HFGWTR_EL2 */
    msr     s3_4_c1_c1_6, xzr           /* HFGITR_EL2 */
    msr     s3_4_c3_c1_4, xzr           /* HDFGRTR_EL2 */
    msr     s3_4_c3_c1_5, xzr           /* HDFGWTR_EL2 */
    mrs     x2, id_aa64pfr0_el1
    ubfx    x2, x2, #44, #4             /* AMU */
    cbz     x2, 1f
    msr     s3_4_c3_c1_6, xzr           /* HAFGRTR_EL2 */
1:  cmp     x1, #2
    b.lo    2f
    msr     s3_4_c3_c1_2, xzr           /* HFGRTR2_EL2 */
    msr     s3_4_c3_c1_3, xzr           /* HFGWTR2_EL2 */
    msr     s3_4_c3_c1_7, xzr           /* HFGITR2_EL2 */
    msr     s3_4_c3_c1_0, xzr           /* HDFGRTR2_EL2 */
    msr     s3_4_c3_c1_1, xzr           /* HDFGWTR2_EL2 */
2:  mrs     x1, id_aa64pfr0_el1
    ubfx    x1, x1, #40, #4             /* MPAM */
    mrs     x2, id_aa64pfr1_el1
    ubfx    x2, x2, #16, #4             /* MPAM_frac */
    orr     x1, x1, x2
    cbz     x1, 1f
    msr     s3_4_c10_c5_0, xzr          /* MPAM2_EL2 */

    /* With E2H = 1 the name SCTLR_EL1 reaches SCTLR_EL2. */
1:  mov     w0, #(SCTLR_EL1_OFF & 0xffff)
    movk    w0, #(SCTLR_EL1_OFF >> 16), lsl #16
    msr     sctlr_el12, x0
    mov     x0, #SPSR_EL1H
    msr     spsr_el2, x0
    adr     x0, el1_enter
    msr     elr_el2, x0
    isb
    eret

el1_enter:
    msr     cpacr_el1, xzr
    msr     mdscr_el1, xzr
    msr     cntkctl_el1, xzr
    msr     contextidr_el1, xzr
    msr     tpidr_el0, xzr
    msr     tpidrro_el0, xzr
    mrs     x0, id_aa64dfr0_el1
    ubfx    x0, x0, #8, #4              /* PMUVer */
    cbz     x0, 1f
    cmp     x0, #0xf
    b.eq    1f
    msr     pmuserenr_el0, xzr
1:  isb
    ret

.size el_setup, . - el_setup

/*
 * The EL2 vectors. HCR_EL2 routes nothing here, so every entry is unexpected.
 * A trap from EL0 goes back to EL1 as an Undefined Instruction. A trap from EL1
 * is reported by el2_report().
 */
.balign 2048
el2_vectors:
.rept 8
    .balign 128
    b       el2_stuck
.endr
.rept 8
    .balign 128
    b       el2_trap
.endr

el2_trap:
    msr     tpidr_el2, x3
    mrs     x3, spsr_el2
    tst     x3, #0xf
    b.eq    el2_trap_user

    mrs     x0, esr_el2
    mrs     x1, elr_el2
    mrs     x2, far_el2
    mrs     x3, sctlr_el12
    tbz     x3, #0, el2_stuck
    ldr     x3, =el2_report
    msr     elr_el2, x3
    mov     x3, #SPSR_EL1H
    msr     spsr_el2, x3
    eret

el2_trap_user:
    msr     spsr_el12, x3
    mrs     x3, elr_el2
    msr     elr_el12, x3
    mov     w3, #(1 << 25)              /* EC 0, IL */
    msr     esr_el12, x3
    mrs     x3, vbar_el12
    add     x3, x3, #0x400              /* lower EL, AArch64, synchronous */
    msr     elr_el2, x3
    mov     x3, #SPSR_EL1H
    msr     spsr_el2, x3
    mrs     x3, tpidr_el2
    eret

/* x0 = ESR_EL2, x1 = ELR_EL2, x2 = FAR_EL2 for a trap from EL1. */
el2_stuck:
    wfe
    b       el2_stuck

el_unsupported:
    wfe
    b       el_unsupported
