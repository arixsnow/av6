/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * Copyright (c) 2026, Arka Mondal. All rights reserved.
 * Use of this source code is governed by a BSD-style license that
 * can be found in the LICENSE file.
 */

/*
 * swtch.s - Context switch for AArch64
 *
 * void swtch(struct context *old, struct context *new)
 *
 * Save callee-saved registers in old, load from new.
 * Returns to the new context's saved x30 (lr).
 *
 * Arguments:
 *      x0 = pointer to old context (saved current regs here)
 *      x1 = pointer to new context (loads regs from here)
 *
 * struct context layout (from cpu.h):
 *      offset 0:       x19
 *      offset 8:       x20
 *        ...
 *      offset 88:      x30 (lr)
 *      offset 96:      sp
 */

.include "assym.s"

.global swtch
swtch:
    /*
     * A thread can be preempted in mappage(), after it has written an entry
     * and before its dsb. If it continues on another CPU, that dsb does not
     * wait for the stores of this CPU. So this CPU waits for them here.
     *
     * ishst would wait only for stores. The thread can also have started cache
     * maintenance, so this is ish.
     */
    dsb         ish
    /* Save callee-saved registers to old context */
    stp         x19, x20, [x0, #CTX_X19]
    stp         x21, x22, [x0, #CTX_X21]
    stp         x23, x24, [x0, #CTX_X23]
    stp         x25, x26, [x0, #CTX_X25]
    stp         x27, x28, [x0, #CTX_X27]
    stp         x29, x30, [x0, #CTX_X29]
    mov         x9, sp
    str         x9, [x0, #CTX_SP]

    /* Load callee-saved registers from new context */
    ldp         x19, x20, [x1, #CTX_X19]
    ldp         x21, x22, [x1, #CTX_X21]
    ldp         x23, x24, [x1, #CTX_X23]
    ldp         x25, x26, [x1, #CTX_X25]
    ldp         x27, x28, [x1, #CTX_X27]
    ldp         x29, x30, [x1, #CTX_X29]
    ldr         x9, [x1, #CTX_SP]
    mov         sp, x9

    ret

.size swtch, . - swtch
