/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * Copyright (c) 2026, Arka Mondal. All rights reserved.
 * Use of this source code is governed by a BSD-style license that
 * can be found in the LICENSE file.
 */

/*
 * max_addr_test.s - a program at the end of the user addresses
 *
 * tests.mk links it so that its stack is the last user page. The exit status is
 * 0, or the number of the step that failed.
 */

.include "syscall_nr.s"

.section .text
.global _start
.type _start, %function
_start:
    /* 1: there is no room for more memory */
    mov     x19, #1
    mov     x0, #1
    mov     x8, #SYS_sbrk
    svc     #0
    cmn     x0, #1
    b.ne    .Lexit

    /* 2: fork copies the program, in a short time */
    mov     x19, #2
    mov     x8, #SYS_fork
    svc     #0
    cbz     x0, .Lchild
    mov     x20, x0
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
