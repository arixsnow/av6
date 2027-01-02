/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * Copyright (c) 2026, Arka Mondal. All rights reserved.
 * Use of this source code is governed by a BSD-style license that
 * can be found in the LICENSE file.
 */

/*
 * init.s - the first user program
 *
 * In a test kernel it starts utest, which runs the test programs. Then it waits
 * for its children. A process becomes a child of init when its parent exits.
 * init must not exit.
 */

.include "syscall_nr.s"

.section .rodata
hello:
    .ascii  "init: started\n"
hello_end:

.if AV6_KTEST
utest:
    .asciz  "/tests/utest"
.endif

.section .text
.global _start
.type _start, %function
_start:
    mov     x0, #1
    adrp    x1, hello
    add     x1, x1, :lo12:hello
    mov     x2, #(hello_end - hello)
    mov     x8, #SYS_write
    svc     #0

.if AV6_KTEST
    mov     x8, #SYS_fork
    svc     #0
    cbz     x0, .Lchild
.endif

.Lwait:
    mov     x0, #0
    mov     x8, #SYS_wait
    svc     #0
    cmn     x0, #1
    b.ne    .Lwait
.Lidle:
    b       .Lidle                  /* no other program is running */

.if AV6_KTEST
.Lchild:
    adrp    x0, utest
    add     x0, x0, :lo12:utest
    mov     x1, #0
    mov     x8, #SYS_exec
    svc     #0
    mov     x0, #1
    mov     x8, #SYS_exit
    svc     #0
.endif
