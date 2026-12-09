/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * Copyright (c) 2026, Arka Mondal. All rights reserved.
 * Use of this source code is governed by a BSD-style license that
 * can be found in the LICENSE file.
 */

/*
 * Check assym.h against the structs it describes
 */

#include <arch/assym.h>
#include <arch/cpu.h>
#include <arch/memlayout.h>
#include <arch/mmu.h>
#include <arch/trapframe.h>
#include <sys/kassert.h>

CTASSERT(offsetof(struct trapframe, x) == TF_X0, "TF_X0");
CTASSERT(offsetof(struct trapframe, x[30]) == TF_X30, "TF_X30");
CTASSERT(offsetof(struct trapframe, sp) == TF_SP, "TF_SP");
CTASSERT(offsetof(struct trapframe, elr) == TF_ELR, "TF_ELR");
CTASSERT(offsetof(struct trapframe, spsr) == TF_SPSR, "TF_SPSR");
CTASSERT(offsetof(struct trapframe, tpidr) == TF_TPIDR, "TF_TPIDR");
CTASSERT(sizeof(struct trapframe) == TF_SIZE, "TF_SIZE");
CTASSERT(TF_SIZE % 16 == TF_X0, "trapframe must keep SP 16-byte aligned");

CTASSERT(offsetof(struct context, x19) == CTX_X19, "CTX_X19");
CTASSERT(offsetof(struct context, x20) == CTX_X20, "CTX_X20");
CTASSERT(offsetof(struct context, x21) == CTX_X21, "CTX_X21");
CTASSERT(offsetof(struct context, x22) == CTX_X22, "CTX_X22");
CTASSERT(offsetof(struct context, x23) == CTX_X23, "CTX_X23");
CTASSERT(offsetof(struct context, x24) == CTX_X24, "CTX_X24");
CTASSERT(offsetof(struct context, x25) == CTX_X25, "CTX_X25");
CTASSERT(offsetof(struct context, x26) == CTX_X26, "CTX_X26");
CTASSERT(offsetof(struct context, x27) == CTX_X27, "CTX_X27");
CTASSERT(offsetof(struct context, x28) == CTX_X28, "CTX_X28");
CTASSERT(offsetof(struct context, x29) == CTX_X29, "CTX_X29");
CTASSERT(offsetof(struct context, x30) == CTX_X30, "CTX_X30");
CTASSERT(offsetof(struct context, sp) == CTX_SP, "CTX_SP");
CTASSERT(sizeof(struct context) == CTX_SP + 8, "struct context size");
CTASSERT(SCTLR_EL1_OFF == SCTLR_EL1_BASE, "SCTLR_EL1_OFF");

CTASSERT(SCTLR_EL1_ON
        == (SCTLR_EL1_BASE | SCTLR_EL1_M | SCTLR_EL1_C | SCTLR_EL1_I
            | SCTLR_EL1_SA | SCTLR_EL1_SA0),
    "SCTLR_EL1_ON");

CTASSERT(MAIR_EL1_VALUE == MAIR_VALUE, "MAIR_EL1_VALUE");
CTASSERT(TCR_EL1_BASE
        == (TCR_T0SZ(48) | TCR_TG0_4KB | TCR_IRGN0_WB_WA | TCR_ORGN0_WB_WA
            | TCR_SH0_INNER | TCR_TBI0 | TCR_TBI1 | TCR_T1SZ(48) | TCR_TG1_4KB
            | TCR_IRGN1_WB_WA | TCR_ORGN1_WB_WA | TCR_SH1_INNER),
    "TCR_EL1_BASE");
CTASSERT(TCR_EL1_IPS_SHIFT == TCR_IPS_SHIFT, "TCR_EL1_IPS_SHIFT");
CTASSERT(TCR_EL1_AS == TCR_AS, "TCR_EL1_AS");
CTASSERT(TCR_EL1_HA == TCR_HA, "TCR_EL1_HA");

CTASSERT(PTE_IMAGE_TEXT == (PAGE_KERNEL_TEXT | PTE_CONT), "PTE_IMAGE_TEXT");
CTASSERT(PTE_IMAGE_RODATA == (PAGE_KERNEL_RO | PTE_CONT), "PTE_IMAGE_RODATA");
CTASSERT(PTE_IMAGE_DATA == (PAGE_KERNEL | PTE_CONT), "PTE_IMAGE_DATA");
CTASSERT(PTE_IDMAP_BLOCK == BLOCK_KERNEL_TEXT, "PTE_IDMAP_BLOCK");
CTASSERT(PTE_TYPE_TABLE == (PTE_VALID | PTE_TABLE), "PTE_TYPE_TABLE");
CTASSERT(IMAGE_L0_INDEX == L0X(IMAGE_BASE), "IMAGE_L0_INDEX");
CTASSERT(IMAGE_L3_TABLES == IMAGE_WINDOW_SIZE / BLOCK_SIZE_2M,
    "IMAGE_L3_TABLES");
