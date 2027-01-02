# SPDX-License-Identifier: BSD-3-Clause
#
# Copyright (c) 2026, Arka Mondal. All rights reserved.
# Use of this source code is governed by a BSD-style license that
# can be found in the LICENSE file.

# user.mk - build the user programs, included by the project-root Makefile
#
# Output: $(B)/user/blobs.o. It has the ELF files of the programs, and the table
# embedded_progs for exec.c. The path of a program comes from the name of its
# source file:
#
#   user/init.s              /init
#   tests/user/argv_test.s   /tests/argv_test
#
# Adding a program: put <name>.s in src/user and add it to PROGS.

PROGS = user/init.s $(KTEST:%=$(USER_TESTS))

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
	@mkdir -p $(@D)
	@echo '  AS        $@'
	@echo '$@: $(@:$(B)/%.o=src/%.s)' > $(@:.o=.d)
	$(CC) -I $(B)/user -o $@ -c $(@:$(B)/%.o=src/%.s)

# LDFLAGS_<name> are the flags of a single program.
$(USER_ELFS): $(USER_OBJS) src/user/user.mk src/tests/tests.mk
	@echo '  LD        $@'
	$(LD) $(LDFLAGS_$(@F:.elf=)) -o $@ $(@:.elf=.o)

$(B)/user/blobs.s: src/user/user.mk src/tests/tests.mk $(CONFIG_H)
	@mkdir -p $(@D)
	@echo '  GEN       $@'
	@{  echo '/* Generated from PROGS -- do not edit. */'; \
	    echo '.section .rodata'; \
	    echo '.balign 8'; \
	    echo '.global embedded_progs'; \
	    echo 'embedded_progs:'; \
	    for p in $(PROGS:%.s=%); do \
	        echo; \
	        echo '    .quad   1f, 2f, 3f - 2f'; \
	        echo '    .pushsection .rodata.progs, "a"'; \
	        echo "1:  .asciz  \"/$$p\"" | sed 's,/user/,/,'; \
	        echo '    .balign 8'; \
	        echo "2:  .incbin \"$$p.elf\""; \
	        echo '3:  .popsection'; \
	    done; \
	    echo; \
	    echo '    .quad   0, 0, 0'; \
	} > $@

$(USER_BLOB): $(B)/user/blobs.s $(USER_ELFS)
	@echo '  AS        $@'
	$(CC) -I $(B) -o $@ -c $(B)/user/blobs.s
