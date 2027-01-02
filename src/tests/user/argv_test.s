/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * Copyright (c) 2026, Arka Mondal. All rights reserved.
 * Use of this source code is governed by a BSD-style license that
 * can be found in the LICENSE file.
 */

/*
 * argv_test.s - return argc as the exit status
 */

.include "syscall_nr.s"

.section .text
.global _start
.type _start, %function
_start:
    ldr     x0, [sp]
    mov     x8, #SYS_exit
    svc     #0
