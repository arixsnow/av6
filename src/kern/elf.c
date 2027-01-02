/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * Copyright (c) 2026, Arka Mondal. All rights reserved.
 * Use of this source code is governed by a BSD-style license that
 * can be found in the LICENSE file.
 */

/*
 * elf.c - load a program from an ELF64 file
 *
 * The whole file is checked before the first page is mapped.
 */

#include <sys/elf.h>
#include <arch/memlayout.h>
#include <arch/mmu.h>
#include <arch/pmap.h>
#include <sys/kio.h>
#include <sys/string.h>
#include <sys/types.h>
#include <vm/kalloc.h>

/*
 * Page 0 is never mapped, so that using a NULL pointer is a fault. The last
 * page is for the stack, which comes after the last segment.
 */
#define SEGMENT_MIN PGSIZE
#define SEGMENT_MAX (MAXUVA - PGSIZE)

static const uchar elf_ident[] = {
    [EI_MAG0] = ELFMAG0,
    [EI_MAG1] = ELFMAG1,
    [EI_MAG2] = ELFMAG2,
    [EI_MAG3] = ELFMAG3,
    [EI_CLASS] = ELFCLASS64,
    [EI_DATA] = ELFDATA2LSB,
    [EI_VERSION] = EV_CURRENT,
};

/* The elf_check functions return what is wrong with the file, or NULL. */
static const char *elf_check_header(const struct elf64_ehdr *eh, uint64 size)
{
    if (size < sizeof(*eh)
        || memcmp(eh->e_ident, elf_ident, sizeof(elf_ident)) != 0
        || eh->e_version != EV_CURRENT) {
        return "not a little-endian ELF64 file";
    }
    if (eh->e_machine != EM_AARCH64) {
        return "not for AArch64";
    }
    if (eh->e_type != ET_EXEC) {
        return "not a program with fixed addresses";
    }
    if (eh->e_phentsize != sizeof(struct elf64_phdr)
        || eh->e_phnum == PN_XNUM
        || eh->e_phoff % _Alignof(struct elf64_phdr) != 0
        || eh->e_phoff > size
        || eh->e_phnum > (size - eh->e_phoff) / sizeof(struct elf64_phdr)) {
        return "bad program headers";
    }

    return NULL;
}

/* min is the end of the previous segment, rounded up to a page. */
static const char *elf_check_segment(const struct elf64_phdr *ph, uint64 size,
    uintptr min)
{
    if (ph->p_filesz > ph->p_memsz) {
        return "segment is larger in the file than in memory";
    }
    if (ph->p_filesz != 0
        && (ph->p_offset > size || ph->p_filesz > size - ph->p_offset)) {
        return "segment is not completely in the file";
    }
    if (ph->p_vaddr < SEGMENT_MIN
        || ph->p_vaddr > SEGMENT_MAX
        || ph->p_memsz > SEGMENT_MAX - ph->p_vaddr) {
        return "segment is outside the user addresses";
    }
    if (ph->p_vaddr < min) {
        return "segments share a page or are not in order";
    }
    if ((ph->p_flags & PF_W) != 0 && (ph->p_flags & PF_X) != 0) {
        return "segment is writable and executable";
    }

    return NULL;
}

/* ELF allows more rights than the segment asks for, except write. */
static uint64 elf_perm(uint32 flags)
{
    if ((flags & PF_W) != 0) {
        return PAGE_USER;
    }
    if ((flags & PF_X) != 0) {
        return PAGE_USER_TEXT;
    }

    return (flags & PF_R) != 0 ? PAGE_USER_RO : 0;
}

/* npages is how many pages the program needs at most, with its page tables. */
static const char *elf_check(const struct elf64_ehdr *eh, uint64 size,
    struct elf_image *image, uint64 *npages)
{
    const struct elf64_phdr *ph;
    const char *why;
    bool entry_ok = false;

    why = elf_check_header(eh, size);
    if (why != NULL) {
        return why;
    }

    ph = (const struct elf64_phdr *)((const uchar *)eh + eh->e_phoff);
    image->entry = eh->e_entry;
    image->end = 0;
    *npages = 0;

    for (int i = 0; i < eh->e_phnum; i++, ph++) {
        if (ph->p_type == PT_INTERP) {
            return "needs a dynamic linker";
        }
        if (ph->p_type == PT_STACK && (ph->p_flags & PF_X) != 0) {
            return "needs an executable stack";
        }
        if (ph->p_type != PT_LOAD || (ph->p_memsz | ph->p_filesz) == 0) {
            continue;
        }

        why = elf_check_segment(ph, size, image->end);
        if (why != NULL) {
            return why;
        }

        image->end = PGROUNDUP(ph->p_vaddr + ph->p_memsz);
        if (elf_perm(ph->p_flags) != 0) {
            *npages += pt_max_pages(ph->p_vaddr, image->end);
        }
        if ((ph->p_flags & PF_X) != 0
            && eh->e_entry - ph->p_vaddr < ph->p_memsz) {
            entry_ok = true;
        }
    }
    *npages += pt_max_pages(image->end, image->end + PGSIZE);

    return entry_ok ? NULL : "entry point is not in executable memory";
}

static void elf_load_segment(pte_t *pagetable, const uchar *file,
    const struct elf64_phdr *ph, struct kpage_resv *resv)
{
    const uint64 perm = elf_perm(ph->p_flags);
    const uintptr file_end = ph->p_vaddr + ph->p_filesz;
    uintptr va, from, to;
    char *page;

    if (perm == 0 || ph->p_memsz == 0) {
        return;
    }

    for (va = PGROUNDDW(ph->p_vaddr); va < ph->p_vaddr + ph->p_memsz;
        va += PGSIZE) {
        /* The part of the page that is in the file. The rest is zero. */
        from = va > ph->p_vaddr ? va : ph->p_vaddr;
        to = va + PGSIZE < file_end ? va + PGSIZE : file_end;

        page = kpage_take(resv);
        memset(page, 0, PGSIZE);
        if (from < to) {
            memcpy(page + (from - va),
                file + ph->p_offset + (from - ph->p_vaddr), to - from);
        }
        if ((ph->p_flags & PF_X) != 0) {
            icache_sync_page(page);
        }

        mappage(pagetable, va, KVA_TO_PA(page), perm, resv);
    }
}

int loadelf(pte_t *pagetable, const uchar *file, uint64 size,
    struct elf_image *image)
{
    const struct elf64_ehdr *eh = (const struct elf64_ehdr *)file;
    const struct elf64_phdr *ph;
    struct kpage_resv resv;
    const char *why;
    uint64 npages;

    why = elf_check(eh, size, image, &npages);
    if (why == NULL && !kpage_reserve(&resv, npages)) {
        why = "does not fit into memory";
    }
    if (why != NULL) {
        printk("loadelf: %s\n", why);
        return -1;
    }

    ph = (const struct elf64_phdr *)(file + eh->e_phoff);
    for (int i = 0; i < eh->e_phnum; i++) {
        if (ph[i].p_type == PT_LOAD) {
            elf_load_segment(pagetable, file, &ph[i], &resv);
        }
    }

    image->stack = kpage_take(&resv);
    memset(image->stack, 0, PGSIZE);
    mappage(pagetable, image->end, KVA_TO_PA(image->stack), PAGE_USER, &resv);

    kpage_unreserve(&resv);

    return 0;
}
