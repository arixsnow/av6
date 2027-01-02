/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * Copyright (c) 2026, Arka Mondal. All rights reserved.
 * Use of this source code is governed by a BSD-style license that
 * can be found in the LICENSE file.
 */

/*
 * fault_test.s - give bad pointers to system calls
 *
 * The exit status is 0, or the number of the step that failed.
 */

.include "syscall_nr.s"

.section .text
.global _start
.type _start, %function
_start:
    /* 1: the kernel reads memory that is not mapped */
    mov     x19, #1
    mov     x0, #1
    mov     x1, #0x400000000000
    mov     x2, #16
    mov     x8, #SYS_write
    svc     #0
    cmn     x0, #1
    b.ne    .Lexit

    /* 2: the kernel writes to memory that is read-only */
    mov     x19, #2
    mov     x8, #SYS_fork
    svc     #0
    cbz     x0, .Lchild
    mov     x20, x0
    adr     x0, _start
    mov     x8, #SYS_wait
    svc     #0
    cmn     x0, #1
    b.ne    .Lexit

    /* 3: the next wait() still finds the child */
    mov     x19, #3
    mov     x0, #0
    mov     x8, #SYS_wait
    svc     #0
    cmp     x0, x20
    b.ne    .Lexit

.Lchild:
    mov     x19, #0
.Lexit:
    mov     x0, x19
    mov     x8, #SYS_exit
    svc     #0
