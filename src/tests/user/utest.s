/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * Copyright (c) 2026, Arka Mondal. All rights reserved.
 * Use of this source code is governed by a BSD-style license that
 * can be found in the LICENSE file.
 */

/*
 * utest.s - run the test programs
 *
 * Runs the programs of a table, one after the other, and compares their exit
 * status with the wanted one.
 *
 * It prints "utest: exec NAME" before a program and "utest: pass NAME" or
 * "utest: fail NAME" after it, and "utest: done" at the end. make check reads
 * these lines.
 */

.include "syscall_nr.s"

KILLED = -1                         /* status if the kernel killed it */
UNKNOWN = 126                       /* there was no program to wait for */
NO_EXEC = 127                       /* exec() returned -1 */

/* An entry of the table */
PATH = 0                            /* path and argv */
WANTED = 16                         /* exit status */
TEXT = 24                           /* address and length of the first text */
ENTRY_SIZE = 40

.macro  text word, name, arg
    .ascii  "utest: \word \name"
    .ifnb   \arg
    .ascii  " \arg"
    .endif
    .ascii  "\n"
.endm

.macro  string value
    .ifnb   \value
    .quad   .Lstring\@
    .pushsection .rodata.strings, "a"
.Lstring\@:
    .asciz  "\value"
    .popsection
    .endif
.endm

/* Run /tests/NAME with up to 3 arguments. Its exit status must be WANTED. */
.macro  program wanted, name, arg1, arg2, arg3
    .quad   .Lpath\@, .Largv\@, \wanted, .Ltext\@, .Lpass\@ - .Ltext\@

    .pushsection .rodata.strings, "a"
.Lpath\@:
    .asciz  "/tests/\name"
.Ltext\@:                           /* The three texts have the same length. */
    text    exec, \name, \arg1
.Lpass\@:
    text    pass, \name, \arg1
    text    fail, \name, \arg1
    .popsection

    .pushsection .rodata.argv, "a"
    .balign 8
.Largv\@:
    .quad   .Lpath\@ + 1
    string  \arg1
    string  \arg2
    string  \arg3
    .quad   0
    .popsection
.endm

.section .rodata
.balign 8
programs:
    program NO_EXEC, no_such_file
    program 4, argv_test, a, bb, ccc
    program 0, fault_test
    program 0, heap_test
    program KILLED, prot_test, text
    program KILLED, prot_test, rodata
    program KILLED, prot_test, data
    program KILLED, prot_test, stack
    program KILLED, prot_test, heap
    program 0, max_addr_test
programs_end:

done:
    .ascii  "utest: done\n"
done_end:

.section .text
.global _start
.type _start, %function
_start:
    sub     sp, sp, #16             /* the status of a program */
    adrp    x19, programs
    add     x19, x19, :lo12:programs
    adrp    x20, programs_end
    add     x20, x20, :lo12:programs_end

.Lnext:
    mov     x0, #0
    bl      print
    mov     w0, #UNKNOWN
    str     w0, [sp]

    mov     x8, #SYS_fork
    svc     #0
    cbz     x0, .Lchild
    mov     x0, sp
    mov     x8, #SYS_wait
    svc     #0

    ldrsw   x0, [sp]
    ldr     x1, [x19, #WANTED]
    cmp     x0, x1
    cset    x0, ne
    add     x0, x0, #1
    bl      print

    add     x19, x19, #ENTRY_SIZE
    cmp     x19, x20
    b.lo    .Lnext

    mov     x0, #1
    adrp    x1, done
    add     x1, x1, :lo12:done
    mov     x2, #(done_end - done)
    mov     x8, #SYS_write
    svc     #0
    mov     x0, #0
    mov     x8, #SYS_exit
    svc     #0

.Lchild:
    ldp     x0, x1, [x19, #PATH]
    mov     x8, #SYS_exec
    svc     #0
    add     x0, x0, #(NO_EXEC + 1)
    mov     x8, #SYS_exit
    svc     #0

/* Print a text of the entry at x19. x0 = 0: exec, 1: pass, 2: fail. */
print:
    ldp     x1, x2, [x19, #TEXT]
    madd    x1, x0, x2, x1
    mov     x0, #1
    mov     x8, #SYS_write
    svc     #0
    ret
