/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * Copyright (c) 2026, Arka Mondal. All rights reserved.
 * Use of this source code is governed by a BSD-style license that
 * can be found in the LICENSE file.
 */

/*
 * prot_test.s - use memory in a way that is not allowed
 *
 * argv[1] says which memory. The program writes to text and rodata, and it
 * executes data, stack and heap. The kernel must kill it. If it does not, the
 * exit status is 0.
 */

.include "syscall_nr.s"

.section .rodata
constant:
    .word   1

.section .data
instruction:
    ret

.section .text
.global _start
.type _start, %function
_start:
    ldr     w10, .Lret
    ldr     x9, [sp, #16]
    ldrb    w9, [x9]
    cmp     w9, #'t'
    b.eq    .Ltext
    cmp     w9, #'r'
    b.eq    .Lrodata
    cmp     w9, #'d'
    b.eq    .Ldata
    cmp     w9, #'s'
    b.eq    .Lstack
    cmp     w9, #'h'
    b.eq    .Lheap
    mov     x0, #1                  /* argv[1] is none of these */
    b       .Lexit

.Ltext:
    adr     x0, _start
    str     wzr, [x0]
    b       .Lalive

.Lrodata:
    adrp    x0, constant
    str     wzr, [x0, :lo12:constant]
    b       .Lalive

.Ldata:
    adrp    x0, instruction
    add     x0, x0, :lo12:instruction
    blr     x0
    b       .Lalive

.Lstack:
    str     w10, [sp, #-16]!
    mov     x0, sp
    blr     x0
    b       .Lalive

.Lheap:
    mov     x0, #16
    mov     x8, #SYS_sbrk
    svc     #0
    str     w10, [x0]
    blr     x0

.Lalive:
    mov     x0, #0
.Lexit:
    mov     x8, #SYS_exit
    svc     #0
.Lret:
    ret
