/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * Copyright (c) 2026, Arka Mondal. All rights reserved.
 * Use of this source code is governed by a BSD-style license that
 * can be found in the LICENSE file.
 */

#ifndef _AV6_EXEC_H_
#define _AV6_EXEC_H_

#include <sys/types.h>

/*
 * Maximum size of a path string passed to exec() and other path-taking
 * syscalls. Includes the trailing NUL. Lives on the kernel stack of the
 * syscall handler, so keep modest.
 */
#define MAXPATH 128

/*
 * exec() argv limits. The argv strings are copied (packed, NUL-separated)
 * into a single scratch page, never onto kernel stack, so total argument
 * bytes are bounded to one page. MAXARG bounds the number
 * of argv entries (excludes the NULL terminator).
 */
#define MAXARG 32

/* A user program in the kernel image */
struct embedded_prog {
    const char *path;
    const uchar *elf;
    uint64 size;
};

/*
 * exec : replace the calling process's address space with the ELF
 * identified by path.
 *
 * path : NUL-terminated kernel-side string (the syscall stub copies
 *        it in from user space before calling).
 * uargv : user VA of a NULL-terminated array of user strings pointers
 *         (argv), or 0 for none. Copied from the caller's address space
 *         and laid out on the new user stack (standard SysV: SP -> argc),
 *         argv[], NULL, envp NULL, auxv AT_NULL, strings at the top). The
 *         C runtime reads argc/argv from the stack, not from registers.
 *
 * Returns 0 on success : control will eret into the new program's
 * _start rather thatn returning to user code at the SVC instruction.
 * Returns -1 on failure (no such path, OOM, malformed ELF, bad/too-large
 * argv). On any -1 path the caller's address space is left unchanged.
 */
int exec(const char *path, uintptr uargv);

const struct embedded_prog *exec_lookup(const char *path);

int exec_build_stack(char *stack, uint64 new_sz, const char *argbuf, int argc,
    uint64 pos, uintptr *spp);

#endif /* _AV6_EXEC_H_ */
