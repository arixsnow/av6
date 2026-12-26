# SPDX-License-Identifier: BSD-3-Clause
#
# Copyright (c) 2026, Arka Mondal. All rights reserved.
# Use of this source code is governed by a BSD-style license that
# can be found in the LICENSE file.

# user.mk - the user programs, included by the project-root Makefile
#
# Output: $(B)/user/blobs.o, which holds every program's ELF file. exec.c finds
# it with the symbols <name>_elf_start and <name>_elf_end.
#
# Adding a program: put <name>.s in src/user and add it to PROGS.

PROGS = user/init.s user/argvtest.s user/faulttest.s

SYSCALL_NR_S = $(B)/user/syscall_nr.s
USER_OBJS = $(PROGS:%.s=$(B)/%.o)
USER_ELFS = $(PROGS:%.s=$(B)/%.elf)
USER_BLOB = $(B)/user/blobs.o
USER_FILES = $(SYSCALL_NR_S) $(USER_OBJS) $(USER_ELFS) $(B)/user/blobs.s \
	$(USER_BLOB)

$(SYSCALL_NR_S): src/include/sys/syscall.h $(CONFIG_H)
	@mkdir -p $(@D)
	@echo '  GEN       $@'
	@echo '/* Generated from sys/syscall.h -- do not edit. */' > $@
	sed -n 's/^#define \(SYS_[a-z0-9_]*\)  *\([0-9]\)/.equ \1, \2/p' \
	    src/include/sys/syscall.h >> $@
	@test -z '$(KTEST)' && k=0 || k=1; echo ".equ AV6_KTEST, $$k" >> $@

$(USER_OBJS): $(SYSCALL_NR_S)
	@echo '  AS        $@'
	@echo '$@: $(@:$(B)/%.o=src/%.s)' > $(@:.o=.d)
	$(CC) -I $(B)/user -o $@ -c $(@:$(B)/%.o=src/%.s)

$(USER_ELFS): $(USER_OBJS) src/user/init.lds
	@echo '  LD        $@'
	$(LD) -T src/user/init.lds -o $@ $(@:.elf=.o)

$(B)/user/blobs.s: src/user/user.mk $(CONFIG_H)
	@mkdir -p $(@D)
	@echo '  GEN       $@'
	@{  echo '/* Generated from PROGS -- do not edit. */'; \
	    echo '.section .rodata'; \
	    for p in $(PROGS); do \
	        p=$$(basename $$p .s); \
	        echo '.balign 8'; \
	        echo ".global $${p}_elf_start, $${p}_elf_end"; \
	        echo "$${p}_elf_start:"; \
	        echo "    .incbin \"$$p.elf\""; \
	        echo "$${p}_elf_end:"; \
	    done; \
	} > $@

$(USER_BLOB): $(B)/user/blobs.s $(USER_ELFS)
	@echo '  AS        $@'
	$(CC) -I $(B)/user -o $@ -c $(B)/user/blobs.s
