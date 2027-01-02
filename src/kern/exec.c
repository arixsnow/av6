/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * Copyright (c) 2026, Arka Mondal. All rights reserved.
 * Use of this source code is governed by a BSD-style license that
 * can be found in the LICENSE file.
 */

/*
 * exec.c - the exec() system call
 */

#include <sys/exec.h>
#include <arch/asid.h>
#include <arch/copy.h>
#include <arch/memlayout.h>
#include <arch/mmu.h>
#include <arch/pmap.h>
#include <sys/elf.h>
#include <sys/proc.h>
#include <sys/string.h>
#include <sys/types.h>
#include <vm/kalloc.h>

#define EXEC_FIXED_WORDS 5

/*
 * The table of the user programs in the kernel image. The build writes it to
 * user/blobs.s. Its last entry has no path.
 */
extern const struct embedded_prog embedded_progs[];

const struct embedded_prog *exec_lookup(const char *path)
{
    const struct embedded_prog *prog;

    for (prog = embedded_progs; prog->path != NULL; prog++) {
        if (strcmp(path, prog->path) == 0) {
            return prog;
        }
    }

    return NULL;
}

static int exec_read_args(uintptr uargv, char *argbuf, int *argcp, uint64 *posp)
{
    uintptr uarg;
    uint64 pos;
    int argc, slen, err;

    pos = 0;
    for (argc = 0; argc < MAXARG; argc++) {
        err = copyin(&uarg, uargv + (uint64)argc * sizeof(uintptr),
            sizeof(uarg));
        if (err < 0) {
            return -1;
        }
        if (uarg == 0) {
            break;
        }
        slen = copyinstr(argbuf + pos, uarg, PGSIZE - pos);
        if (slen < 0) {
            return -1;
        }
        pos += (uint64)slen + 1;
    }
    if (argc == MAXARG) {
        return -1;
    }

    *argcp = argc;
    *posp = pos;

    return 0;
}

/*
 * Lay out the new user stack, writing through the stack pages's KVA.
 * It maps to user VA. argv strings at the top, then the info block.
 * (argc, argv[], NULL, envp NULL, auxv AT_NULL) with SP pointing at argc.
 * argv pointer values are re-derived by walking the packed string.
 */
int exec_build_stack(char *stack, uint64 new_sz, const char *argbuf, int argc,
    uint64 pos, uintptr *spp)
{
    uintptr strbase, sp;
    uint64 infosz, off, *w;

    strbase = (new_sz + PGSIZE - pos) & ~(STACK_ALIGN - 1);
    if (pos != 0) {
        memcpy(stack + (strbase - new_sz), argbuf, pos);
    }

    /*
     * Info-block words: the argc argv pointers, plus 5 fixed words:
     * argc + the argv NULL, the envp NULL, and the auxv AT_NULL pair.
     */
    infosz = ((uint64)argc + EXEC_FIXED_WORDS) * sizeof(uint64);
    sp = (strbase - infosz) & ~(STACK_ALIGN - 1);
    if (sp < new_sz) {
        return -1;
    }

    w = (uint64 *)(stack + (sp - new_sz));
    w[0] = (uint64)argc;
    off = 0;
    for (int i = 0; i < argc; i++) {
        w[1 + i] = strbase + off;
        off += strlen(argbuf + off) + 1;
    }
    w[1 + argc] = 0; /* argv[argc] = NULL */
    w[2 + argc] = 0; /* envp[0] = NULL */
    w[3 + argc] = 0; /* auxv: AT_NULL type */
    w[4 + argc] = 0; /* auxv: value 0 */

    *spp = sp;

    return 0;
}

static void exec_set_name(struct proc *p, const char *path)
{
    const char *base, *q;

    base = path;
    for (q = path; *q != '\0'; q++) {
        if (*q == '/') {
            base = q + 1;
        }
    }
    strncpy(p->name, base, sizeof(p->name) - 1);
    p->name[sizeof(p->name) - 1] = '\0';
}

/*
 * exec : replace the program of the calling process.
 *
 * Phase 1 builds the new user memory. If a step fails, that memory is freed and
 * exec() returns -1. The old program is not changed and continues.
 *
 * Phase 2 cannot fail. The process keeps its ASID, so the TLB entries of the
 * old program are flushed before the new page table is loaded. Otherwise the
 * TLB could have two translations for one address, and the old one leads to a
 * page that is freed.
 *
 * No locks are needed, because no other CPU uses the page table, the trapframe,
 * the name or the ASID of a running process.
 *
 * uargv is the user address of argv, or 0. All strings together must fit into
 * one page. They are first copied to a kernel page and not to the kernel stack,
 * which is small. The new stack follows the System V ABI: argc, argv[], NULL,
 * an empty envp and an empty auxv. The strings are at the top of the page.
 */
int exec(const char *path, uintptr uargv)
{
    struct proc *p = myproc();
    const struct embedded_prog *prog;
    pte_t *new_pagetable, *old_pagetable;
    struct elf_image image;
    uint64 pos;
    uintptr sp;
    char *argbuf;
    int argc;

    prog = exec_lookup(path);
    if (prog == NULL) {
        return -1;
    }

    /* Phase 1 */
    new_pagetable = uvmcreate();
    if (new_pagetable == NULL) {
        return -1;
    }

    if (loadelf(new_pagetable, prog->elf, prog->size, &image) < 0) {
        uvmfree(new_pagetable);
        return -1;
    }

    argbuf = NULL;
    argc = 0;
    pos = 0;
    if (uargv != 0) {
        argbuf = kpage_alloc();
        if (argbuf == NULL) {
            goto bad;
        }
        if (exec_read_args(uargv, argbuf, &argc, &pos) < 0) {
            goto bad;
        }
    }

    if (exec_build_stack(image.stack, image.end, argbuf, argc, pos, &sp) < 0) {
        goto bad;
    }

    if (argbuf != NULL) {
        kpage_free(argbuf);
    }

    /* Phase 2 */
    old_pagetable = p->pagetable;
    p->pagetable = new_pagetable;
    p->sz = image.end + PGSIZE;
    p->heap_start = p->sz;

    memset(p->tf, 0, sizeof(*p->tf));
    p->tf->sp = sp;
    p->tf->elr = image.entry;
    p->tf->spsr = 0x0;

    exec_set_name(p, path);

    switchuvm_reserved();
    asid_flush(p);
    switchuvm(asid_num(p), p->pagetable);
    uvmfree(old_pagetable);

    return 0;

bad:
    if (argbuf != NULL) {
        kpage_free(argbuf);
    }
    uvmfree(new_pagetable);
    return -1;
}
