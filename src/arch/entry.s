/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * Copyright (c) 2026, Arka Mondal. All rights reserved.
 * Use of this source code is governed by a BSD-style license that
 * can be found in the LICENSE file.
 */

/*
 * Kernel entry. The boot loader jumps to the image header with the MMU off and
 * x0 = physical address of the device tree, at EL2 or EL1. Secondary CPUs enter
 * at mpentry through PSCI CPU_ON with x0 = logical CPU number.
 *
 * Until the MMU is on, this code uses no stack or lock, and writes memory only
 * in the boot tables.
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

/* Image header flags: little-endian, 4 KB pages, any 2 MB-aligned base. */
.equ IMAGE_FLAGS, 0xa

.ifndef AV6_TEXT_OFFSET
.equ AV6_TEXT_OFFSET, 0
.endif

.include "assym.s"

.section .text.head, "ax"
    b       _start
    .long   0
    .quad   AV6_TEXT_OFFSET
    .quad   __image_size
    .quad   IMAGE_FLAGS
    .quad   0
    .quad   0
    .quad   0
    .ascii  "ARM\x64"
    .long   0

.section .text.boot, "ax"
.global _start
.global mpentry

/* x19 = device tree PA, x20 = image PA, kept until main(). */
_start:
    mov     x19, x0
    msr     daifset, #0xf

    mrs     x0, CurrentEL
    cmp     x0, #(2 << 2)
    b.hi    el_unsupported
    b.eq    1f
    mrs     x1, sctlr_el1
    b       2f
1:  mrs     x1, sctlr_el2
2:  tbnz    x1, #0, entry_mmu_on

    adrp    x20, stext
    tst     x20, #0x1fffff
    b.ne    entry_misaligned

    bl      el_setup
    adr     x0, boot_vectors
    msr     vbar_el1, x0
    isb

    bl      boot_tables_build
    bl      mmu_on
    ldr     x0, =boot_high
    br      x0

.size _start, . - _start

mpentry:
    mov     x19, x0
    msr     daifset, #0xf

    bl      el_setup
    adr     x0, boot_vectors
    msr     vbar_el1, x0
    isb

    bl      mmu_on
    ldr     x0, =mp_high
    br      x0

.size mpentry, . - mpentry

/*
 * Fill the boot tables: the image window in TTBR1 with its final permissions,
 * and the boot map in TTBR0, one 2 MB block at the image. The cache is
 * invalidated over the tables before and after, so no stale line is written
 * back over them or read in their place. x20 = image PA. Clobbers x0 to x8
 * and x15.
 */
boot_tables_build:
    mov     x15, x30

    adrp    x0, __boot_tables_start
    adrp    x1, __boot_tables_end
    bl      dcache_inval
    dsb     sy
    adrp    x0, __boot_tables_start
1:  stp     xzr, xzr, [x0], #16
    cmp     x0, x1
    b.lo    1b

    adrp    x0, kernel_l0
    adrp    x1, l1_high
    orr     x1, x1, #PTE_TYPE_TABLE
    str     x1, [x0, #(IMAGE_L0_INDEX * 8)]

    adrp    x0, l1_high
    adrp    x1, l2_image
    orr     x1, x1, #PTE_TYPE_TABLE
    str     x1, [x0]

    adrp    x0, l2_image
    adrp    x1, l3_image
    orr     x1, x1, #PTE_TYPE_TABLE
    mov     x2, #IMAGE_L3_TABLES
2:  str     x1, [x0], #8
    add     x1, x1, #0x1000
    subs    x2, x2, #1
    b.ne    2b

    adrp    x0, l3_image
    mov     x1, x20
    adrp    x2, etext
    adrp    x3, erodata
    adrp    x4, end
    ldr     x5, =PTE_IMAGE_TEXT
    ldr     x6, =PTE_IMAGE_RODATA
    ldr     x7, =PTE_IMAGE_DATA
3:  cmp     x1, x4
    b.hs    4f
    mov     x8, x7
    cmp     x1, x3
    csel    x8, x6, x8, lo
    cmp     x1, x2
    csel    x8, x5, x8, lo
    orr     x8, x8, x1
    str     x8, [x0], #8
    add     x1, x1, #0x1000
    b       3b

4:  ubfx    x1, x20, #39, #9
    adrp    x0, idmap_l0
    adrp    x2, idmap_l1
    orr     x2, x2, #PTE_TYPE_TABLE
    str     x2, [x0, x1, lsl #3]
    ubfx    x1, x20, #30, #9
    adrp    x0, idmap_l1
    adrp    x2, idmap_l2
    orr     x2, x2, #PTE_TYPE_TABLE
    str     x2, [x0, x1, lsl #3]
    ubfx    x1, x20, #21, #9
    adrp    x0, idmap_l2
    adrp    x2, l3_image
    orr     x2, x2, #PTE_TYPE_TABLE
    str     x2, [x0, x1, lsl #3]

    dsb     sy
    adrp    x0, __boot_tables_start
    adrp    x1, __boot_tables_end
    bl      dcache_inval
    dsb     sy

    mov     x30, x15
    ret

/* Invalidate [x0, x1) to the point of coherency. Clobbers x0, x2 and x3. */
dcache_inval:
    mrs     x2, ctr_el0
    ubfx    x2, x2, #16, #4             /* DminLine, log2 of words */
    mov     x3, #4
    lsl     x3, x3, x2
    sub     x2, x3, #1
    bic     x0, x0, x2
1:  dc      ivac, x0
    add     x0, x0, x3
    cmp     x0, x1
    b.lo    1b
    ret

/* Turn the MMU on with the boot tables. Clobbers x0 to x3. */
mmu_on:
    ldr     x0, =MAIR_EL1_VALUE
    msr     mair_el1, x0

    ldr     x0, =TCR_EL1_BASE
    mrs     x1, id_aa64mmfr0_el1
    ubfx    x2, x1, #0, #4              /* PARange */
    mov     x3, #5                      /* the tables map at most 48 bits */
    cmp     x2, x3
    csel    x2, x3, x2, hi
    bfi     x0, x2, #TCR_EL1_IPS_SHIFT, #3
    ubfx    x2, x1, #4, #4              /* ASIDBits */
    cmp     x2, #2
    b.ne    1f
    orr     x0, x0, #TCR_EL1_AS
1:  mrs     x1, id_aa64mmfr1_el1
    ubfx    x2, x1, #0, #4              /* HAFDBS */
    cbz     x2, 2f
    orr     x0, x0, #TCR_EL1_HA
2:  msr     tcr_el1, x0

    adrp    x0, idmap_l0
    msr     ttbr0_el1, x0
    adrp    x0, kernel_l0
    msr     ttbr1_el1, x0
    isb
    tlbi    vmalle1
    ic      iallu
    dsb     nsh
    isb

    ldr     x0, =SCTLR_EL1_ON
    msr     sctlr_el1, x0
    isb
    ret

/* An exception before the kernel's vectors: x0 to x2 = ESR, ELR, FAR. */
.balign 2048
boot_vectors:
.rept 16
    .balign 128
    b       boot_trap
.endr

boot_trap:
    mrs     x0, esr_el1
    mrs     x1, elr_el1
    mrs     x2, far_el1
1:  wfe
    b       1b

entry_mmu_on:
    wfe
    b       entry_mmu_on

entry_misaligned:
    wfe
    b       entry_misaligned

.ifdef AV6_DIRTY
/* DIRTY=1 test build: junk in the registers that el1_enter sets. */
.macro el1_junk
    mov     x0, #(3 << 20)
    msr     cpacr_el1, x0
    mov     x0, #0x3ff
    msr     cntkctl_el1, x0
    mov     w0, #0x2000
    msr     mdscr_el1, x0
    msr     contextidr_el1, x0
    msr     tpidr_el0, x0
    msr     tpidrro_el0, x0
    mrs     x0, id_aa64dfr0_el1
    ubfx    x0, x0, #8, #4              /* PMUVer */
    cbz     x0, 1f
    cmp     x0, #0xf
    b.eq    1f
    msr     pmuserenr_el0, x0
1:
.endm
.endif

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
    el1_junk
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
    el1_junk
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

.text

/* In the image window. x19 = device tree PA, x20 = image PA. */
boot_high:
    ldr     x0, =exception_vectors
    msr     vbar_el1, x0
    isb

    msr     tpidr_el1, xzr
    adrp    x0, __stack_start
    add     x0, x0, :lo12:__stack_start
    add     sp, x0, #0x8000

    adrp    x1, __bss_start
    add     x1, x1, :lo12:__bss_start
    adrp    x2, __bss_end
    add     x2, x2, :lo12:__bss_end
1:  cmp     x1, x2
    b.hs    2f
    str     xzr, [x1], #8
    b       1b

2:  adrp    x0, image_phys
    str     x20, [x0, :lo12:image_phys]
    mov     x0, x19
    bl      main
3:  wfe
    b       3b

/* x19 = logical CPU number. */
mp_high:
    ldr     x0, =exception_vectors
    msr     vbar_el1, x0
    isb

    msr     tpidr_el1, x19
    adrp    x0, __stack_start
    add     x0, x0, :lo12:__stack_start
    add     x1, x19, #1
    lsl     x1, x1, #15
    add     sp, x0, x1
    bl      mpmain
1:  wfe
    b       1b

.section .boot_tables, "aw", %nobits
.balign 4096
.global kernel_l0
.global l1_high
.global l3_image
.global idmap_l0
kernel_l0:
    .skip   4096
l1_high:
    .skip   4096
l2_image:
    .skip   4096
l3_image:
    .skip   IMAGE_L3_TABLES * 4096
idmap_l0:
    .skip   4096
idmap_l1:
    .skip   4096
idmap_l2:
    .skip   4096
