# SPDX-License-Identifier: BSD-3-Clause
#
# Copyright (c) 2026, Arka Mondal. All rights reserved.
# Use of this source code is governed by a BSD-style license that
# can be found in the LICENSE file.

# tests.mk - the lists of tests, included by the project-root Makefile
#
# Only a test kernel (KTEST=1) contains them. It runs the kernel tests before it
# starts init, and init starts utest, which runs the test programs.
#
# Adding a test: put the file in src/tests/kernel or src/tests/user and add it
# to the list. A test program also needs a line in the table of utest.s.

KERNEL_TESTS = \
	tests/kernel/boot_test.c tests/kernel/console_test.c \
	tests/kernel/elf_test.c tests/kernel/fdt_test.c \
	tests/kernel/fmt_test.c tests/kernel/intr_test.c \
	tests/kernel/kalloc_test.c tests/kernel/kassert_test.c \
	tests/kernel/kmalloc_test.c tests/kernel/kmsg_scenario.c \
	tests/kernel/kmsg_test.c tests/kernel/ktest.c \
	tests/kernel/ktest_self.c tests/kernel/pmap_test.c \
	tests/kernel/slab_test.c

USER_TESTS = \
	tests/user/utest.s tests/user/argv_test.s tests/user/fault_test.s \
	tests/user/heap_test.s tests/user/max_addr_test.s \
	tests/user/prot_test.s

# max_addr_test starts two pages below the end of the user addresses: one for
# its code, one for its stack.
LDFLAGS_max_addr_test = -Ttext=0xffffffffe000
