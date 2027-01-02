/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * Copyright (c) 2026, Arka Mondal. All rights reserved.
 * Use of this source code is governed by a BSD-style license that
 * can be found in the LICENSE file.
 */

/*
 * heap_test.s - grow and shrink the heap with sbrk()
 *
 * The exit status is 0, or the number of the step that failed.
 */

.include "syscall_nr.s"

/* sbrk(BYTES) must return the value of the register WANTED. */
.macro  sbrk step, bytes, wanted
    mov     x19, #\step
    ldr     x0, =\bytes
    mov     x8, #SYS_sbrk
    svc     #0
    cmp     x0, \wanted
    b.ne    .Lexit
.endm

/* The first and the last byte of the heap must be zero. Overwrite them. */
.macro  use_heap step
    mov     x19, #\step
    ldrb    w0, [x20]
    ldrb    w1, [x21, #-1]
    orr     w0, w0, w1
    cbnz    w0, .Lexit
    mov     w0, #0xff
    strb    w0, [x20]
    strb    w0, [x21, #-1]
.endm

/* Larger than utest, so that the two heaps start at different addresses */
.section .bss
    .skip   0x10000

.section .text
.global _start
.type _start, %function
_start:
    mov     x22, #-1
    mov     x0, #0
    mov     x8, #SYS_sbrk
    svc     #0
    mov     x20, x0                 /* start of the heap */
    add     x21, x0, #0x1000
    add     x21, x21, #1            /* 4097 bytes later */

    /* 1-2: the heap is empty, so it cannot shrink */
    sbrk    1, -1, x22
    sbrk    2, 0, x20

    /* 3-5: grow */
    sbrk    3, 4097, x20
    use_heap 4
    sbrk    5, 0, x21

    /* 6-7: shrink by one byte too many, then by all of it */
    sbrk    6, -4098, x22
    sbrk    7, -4097, x21

    /* 8: the memory is gone, so the kernel cannot read it */
    mov     x19, #8
    mov     x0, #1
    mov     x1, x20
    mov     x2, #1
    mov     x8, #SYS_write
    svc     #0
    cmp     x0, x22
    b.ne    .Lexit

    /* 9-10: grow again. The old data must not come back. */
    sbrk    9, 4097, x20
    use_heap 10

    /* 11-13: more than the address space, the memory, and the heap */
    sbrk    11, 0x1000000000000, x22
    sbrk    12, 0x10000000000, x22
    sbrk    13, -0x100000000, x22

    /* 14: a child has the same heap */
    mov     x8, #SYS_fork
    svc     #0
    cbz     x0, .Lchild
    mov     x19, #14
    sub     sp, sp, #16
    str     wzr, [sp]
    mov     x0, sp
    mov     x8, #SYS_wait
    svc     #0
    ldr     w19, [sp]
    b       .Lexit

.Lchild:
    sbrk    14, -4098, x22
    mov     x19, #0
.Lexit:
    mov     x0, x19
    mov     x8, #SYS_exit
    svc     #0
