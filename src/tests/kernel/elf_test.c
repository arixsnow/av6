/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * Copyright (c) 2026, Arka Mondal. All rights reserved.
 * Use of this source code is governed by a BSD-style license that
 * can be found in the LICENSE file.
 */

/*
 * Tests for the ELF loader. They build program files in memory.
 */

#include <arch/memlayout.h>
#include <arch/mmu.h>
#include <arch/pmap.h>
#include <sys/cdefs.h>
#include <sys/elf.h>
#include <sys/string.h>
#include <sys/types.h>
#include <tests/kalloc_test.h>
#include <tests/ktest.h>
#include <tests/pmap_test.h>
#include <vm/kalloc.h>

#define FILE_SIZE 0x5000
#define ENTRY     0x20104

#define LOAD(flags, offset, vaddr, filesz, memsz) \
    {PT_LOAD, flags, offset, vaddr, 0, filesz, memsz, PGSIZE}

/* Constants, code and data, as linkers place them */
static const struct elf64_phdr normal[] = {
    LOAD(PF_R, 0x1070, 0x10070, 0x90, 0x90),
    LOAD(PF_R | PF_X, 0x1100, 0x20100, 0x200, 0x200),
    LOAD(PF_R | PF_W, 0x1ff8, 0x31ff8, 0x1010, 0x2500),
    {PT_STACK, PF_R | PF_W, 0, 0, 0, 0, 0, 0},
};

static const struct elf64_phdr unusual[] = {
    /* A type that the loader does not know */
    {0x60000000, ~0U, ~0UL, ~0UL, ~0UL, ~0UL, ~0UL, ~0UL},
    /* The lowest page that a segment can use, and the page after it */
    LOAD(PF_R | PF_W, 0, PGSIZE, 0x10, PGSIZE),
    /* The last bytes of the file */
    LOAD(PF_R, FILE_SIZE - 0x123, 2UL * PGSIZE, 0x123, 0x123),
    /* Zeroes only, in two pages. Their offset is past the end of the file. */
    LOAD(PF_R | PF_W, 0x10ff0, 0x10ff0, 0, 0x20),
    LOAD(PF_R | PF_X, 0x1100, 0x20100, 0x200, 0x200),
    /* Empty segments are ignored, so these addresses are allowed. */
    LOAD(PF_R | PF_W | PF_X, 0, 0, 0, 0),
    LOAD(PF_R | PF_W, ~0UL, 0x20180, 0, 0),
    /* The offset in the page is not the same in the file and in memory. */
    LOAD(PF_R, 0x1234, 0x30000, 0x1100, 0x1100),
    /* The highest pages that a segment can use. The stack comes after them. */
    LOAD(PF_R | PF_W, 0x2000, MAXUVA - 3UL * PGSIZE, 0x10, 2UL * PGSIZE),
};

#define EHDR(field)                     \
    offsetof(struct elf64_ehdr, field), \
        sizeof(((struct elf64_ehdr *)NULL)->field)
#define PHDR(i, field)                                          \
    sizeof(struct elf64_ehdr) + (i) * sizeof(struct elf64_phdr) \
        + offsetof(struct elf64_phdr, field),                   \
        sizeof(((struct elf64_phdr *)NULL)->field)

/* The normal file with one field changed, so that it must be refused */
static const struct {
    const char *what;
    uint64 at, len, value;
} broken[] = {
    {"magic", 0, 1, 'e'},
    {"32-bit", EI_CLASS, 1, 1},
    {"big-endian", EI_DATA, 1, 2},
    {"version in e_ident", EI_VERSION, 1, 2},
    {"version", EHDR(e_version), 2},
    {"other CPU", EHDR(e_machine), 62},
    {"object file", EHDR(e_type), 1},
    {"size of a program header", EHDR(e_phentsize), 32},
    {"too many program headers", EHDR(e_phnum), PN_XNUM - 1},
    {"program headers past the end", EHDR(e_phoff), FILE_SIZE - 0xd8},
    {"program headers before the file", EHDR(e_phoff), -0xe0UL},
    {"program headers not aligned", EHDR(e_phoff), 0x41},
    {"file part larger than memory part", PHDR(0, p_memsz), 0x8f},
    {"file part without memory part", PHDR(0, p_memsz), 0},
    {"file part past the end", PHDR(0, p_offset), FILE_SIZE - 0x8f},
    {"file part wraps around", PHDR(0, p_offset), -0x80UL},
    {"page 0", PHDR(0, p_vaddr), 0xf70},
    {"memory part wraps around", PHDR(2, p_memsz), -0x31000UL},
    {"no room for the stack", PHDR(2, p_vaddr), MAXUVA - 0x34ff},
    {"kernel address", PHDR(2, p_vaddr), KERN_BASE + 0x31ff8},
    {"two segments at one address", PHDR(2, p_vaddr), 0x20100},
    {"two segments in one page", PHDR(2, p_vaddr), 0x20ff8},
    {"segments not in order", PHDR(2, p_vaddr), 0x5ff8},
    {"writable and executable", PHDR(1, p_flags), PF_R | PF_W | PF_X},
    {"executable stack", PHDR(3, p_flags), PF_R | PF_W | PF_X},
    {"dynamic linker", PHDR(3, p_type), PT_INTERP},
    {"no program headers", EHDR(e_phnum), 0},
    {"entry in data", EHDR(e_entry), 0x32000},
    {"entry before the code", EHDR(e_entry), 0x200fc},
    {"entry after the code", EHDR(e_entry), 0x20300},
    {"entry 0", EHDR(e_entry), 0},
    /* The direct map ends at 2^47, so no machine has more memory. */
    {"larger than the memory", PHDR(2, p_memsz), 1UL << 47},
};

/* The file, with room for program headers that are partly outside of it */
static _Alignas(8) uchar memory[FILE_SIZE + 2 * sizeof(normal)];
static uchar *const file = memory + sizeof(normal);
static _Alignas(PGSIZE) uchar page[PGSIZE];

static void make_file(const struct elf64_phdr *ph, uint16 n)
{
    const struct elf64_ehdr eh = {
        .e_ident = {0x7f, 'E', 'L', 'F', 2, 1, 1},
        .e_type = ET_EXEC,
        .e_machine = EM_AARCH64,
        .e_version = EV_CURRENT,
        .e_entry = ENTRY,
        .e_phoff = sizeof(eh),
        .e_ehsize = sizeof(eh),
        .e_phentsize = sizeof(*ph),
        .e_phnum = n,
    };

    for (uint32 i = 0; i < FILE_SIZE; i++) {
        file[i] = (uchar)(i * 13 + (i >> 8) + 1);
    }

    memcpy(file, &eh, sizeof(eh));
    memcpy(file + sizeof(eh), ph, n * sizeof(*ph));
}

/* What a program may do with a page */
static uint32 rights(pte_t entry)
{
    uint32 r = 0;

    if ((entry & PTE_VALID) == 0) {
        return 0;
    }
    if ((entry & PTE_AP_RW_ALL) != 0) {
        r |= PF_R;
        r |= (entry & PTE_AP_RO_EL1) == 0 ? PF_W : 0;
    }
    r |= (entry & PTE_UXN) == 0 ? PF_X : 0;

    return r;
}

/* Compare each page of a segment with the file. Returns the number of pages. */
static int expect_segment(struct ktest *t, const pte_t *table,
    const struct elf64_phdr *ph)
{
    pte_t entry;
    uintptr va;
    int pages = 0;

    for (va = PGROUNDDW(ph->p_vaddr); va < ph->p_vaddr + ph->p_memsz;
        va += PGSIZE) {
        memset(page, 0, PGSIZE);
        for (uint64 i = 0; i < ph->p_filesz; i++) {
            if (ph->p_vaddr + i - va < PGSIZE) {
                page[ph->p_vaddr + i - va] = file[ph->p_offset + i];
            }
        }

        entry = leaf_entry(table, va);
        KTEST_EXPECT_EQ(t, rights(entry), ph->p_flags);
        KTEST_EXPECT_NE(t, entry & PTE_PXN, 0UL);
        if (rights(entry) != 0) {
            KTEST_EXPECT_MEM_EQ(t, (void *)PA_TO_KVA(PTE_ADDR(entry)), page,
                PGSIZE);
        }
        pages++;
    }

    return pages;
}

static void elf_segments(struct ktest *t)
{
    struct elf_image image = {0};
    pte_t *table;
    int pages = 0, mapped = 0;

    make_file(normal, NELEM(normal));
    table = uvmcreate();
    KTEST_ASSERT(t, table != NULL);
    dirty_pages();
    KTEST_EXPECT_EQ(t, loadelf(table, file, FILE_SIZE, &image), 0);
    KTEST_EXPECT_EQ(t, image.entry, (uintptr)ENTRY);
    KTEST_EXPECT_EQ(t, image.end, 0x35000UL);

    for (int i = 0; i < 3; i++) {
        pages += expect_segment(t, table, &normal[i]);
    }

    for (uintptr va = 0; va < image.end; va += PGSIZE) {
        mapped += leaf_entry(table, va) != 0;
    }
    KTEST_EXPECT_EQ(t, pages, 6);
    KTEST_EXPECT_EQ(t, mapped, pages);

    /* The stack */
    memset(page, 0, PGSIZE);
    KTEST_EXPECT_EQ(t, leaf_entry(table, image.end),
        KVA_TO_PA(image.stack) | PAGE_USER);
    KTEST_EXPECT_MEM_EQ(t, image.stack, page, PGSIZE);

    uvmfree(table);
}
KTEST_CASE(elf_segments);

/* The program headers end the file. The one behind them is not used. */
static void elf_unusual_segments(struct ktest *t)
{
    const struct elf64_phdr behind = LOAD(PF_R, 0, 0x40000, 0x10, 0x10);
    const uint64 phoff = FILE_SIZE - sizeof(unusual);
    struct elf_image image = {0};
    pte_t *table;

    make_file(unusual, NELEM(unusual));
    ((struct elf64_ehdr *)file)->e_phoff = phoff;
    memcpy(file + phoff, unusual, sizeof(unusual));
    memcpy(file + FILE_SIZE, &behind, sizeof(behind));

    table = uvmcreate();
    KTEST_ASSERT(t, table != NULL);
    KTEST_EXPECT_EQ(t, loadelf(table, file, FILE_SIZE, &image), 0);
    KTEST_EXPECT_EQ(t, image.end, MAXUVA - PGSIZE);

    for (uint32 i = 0; i < NELEM(unusual); i++) {
        if (unusual[i].p_type == PT_LOAD && unusual[i].p_memsz != 0) {
            expect_segment(t, table, &unusual[i]);
        }
    }
    KTEST_EXPECT_EQ(t, leaf_entry(table, behind.p_vaddr), 0UL);

    uvmfree(table);
}
KTEST_CASE(elf_unusual_segments);

/* A segment can get more rights than it asks for, but not the write right. */
static void elf_rights(struct ktest *t)
{
    static const uint32 granted[] = {
        [0] = 0,
        [PF_X] = PF_R | PF_X,
        [PF_W] = PF_R | PF_W,
        [PF_R] = PF_R,
        [PF_R | PF_X] = PF_R | PF_X,
        [PF_R | PF_W] = PF_R | PF_W,
    };
    struct elf64_phdr ph[NELEM(normal)];
    struct elf_image image;
    pte_t *table;

    memcpy(ph, normal, sizeof(ph));

    for (uint32 flags = 0; flags <= (PF_R | PF_W | PF_X); flags++) {
        bool refused = (flags & (PF_W | PF_X)) == (PF_W | PF_X);

        ph[0].p_flags = flags;
        make_file(ph, NELEM(ph));
        table = uvmcreate();
        KTEST_ASSERT(t, table != NULL);

        KTEST_EXPECT_EQ(t, loadelf(table, file, FILE_SIZE, &image),
            refused ? -1 : 0);
        KTEST_EXPECT_EQ(t, rights(leaf_entry(table, ph[0].p_vaddr)),
            refused ? 0 : granted[flags]);

        uvmfree(table);
    }
}
KTEST_CASE(elf_rights);

/*
 * loadelf() maps the whole program or nothing. This one takes 10 pages: 7 for
 * the 3 segments and the stack, and 3 for tables. The loader reserves up to 19,
 * because it counts 3 tables for each segment and for the stack.
 */
static void elf_all_or_none(struct ktest *t)
{
    struct elf_image image;
    struct kpage_resv resv;
    pte_t *table;
    uint64 n;

    n = free_count();
    make_file(normal, NELEM(normal));
    table = uvmcreate();
    KTEST_ASSERT(t, table != NULL);

    for (uint64 left = 0; left < 10; left++) {
        leave_pages(&resv, left);
        KTEST_EXPECT_EQ(t, loadelf(table, file, FILE_SIZE, &image), -1);
        KTEST_EXPECT_EQ(t, free_count(), left);
        kpage_unreserve(&resv);
    }

    leave_pages(&resv, 19);
    KTEST_EXPECT_EQ(t, loadelf(table, file, FILE_SIZE, &image), 0);
    KTEST_EXPECT_EQ(t, free_count(), 9UL);
    kpage_unreserve(&resv);

    uvmfree(table);
    KTEST_EXPECT_EQ(t, free_count(), n);
}
KTEST_CASE(elf_all_or_none);

/* A segment without rights takes no memory, so it can be very large. */
static void elf_no_rights(struct ktest *t)
{
    struct elf64_phdr ph[NELEM(normal)];
    struct elf_image image = {0};
    pte_t *table;

    memcpy(ph, normal, sizeof(ph));
    ph[3] = (struct elf64_phdr)LOAD(0, 0, 0x40000, 0, 1UL << 47);
    make_file(ph, NELEM(ph));
    table = uvmcreate();
    KTEST_ASSERT(t, table != NULL);

    KTEST_EXPECT_EQ(t, loadelf(table, file, FILE_SIZE, &image), 0);
    KTEST_EXPECT_EQ(t, image.end, 0x40000 + (1UL << 47));
    KTEST_EXPECT_EQ(t, leaf_entry(table, 0x40000), 0UL);

    uvmfree(table);
}
KTEST_CASE(elf_no_rights);

static void elf_broken_files(struct ktest *t)
{
    struct elf_image image;
    pte_t *table;
    int ret, mapped;

    for (uint32 i = 0; i < NELEM(broken); i++) {
        make_file(normal, NELEM(normal));
        for (uint64 j = 0; j < broken[i].len; j++) {
            file[broken[i].at + j] = (uchar)(broken[i].value >> (8 * j));
        }
        if (broken[i].at == offsetof(struct elf64_ehdr, e_phoff)) {
            memcpy(file + (int64)broken[i].value, normal, sizeof(normal));
        }

        table = uvmcreate();
        KTEST_ASSERT(t, table != NULL);

        ret = loadelf(table, file, FILE_SIZE, &image);
        mapped = 0;
        for (int j = 0; j < TABLE_ENTRIES; j++) {
            mapped += table[j] != 0;
        }

        if (ret != -1 || mapped != 0) {
            ktest_note(t, "not refused, or too late: %s", broken[i].what);
        }
        KTEST_EXPECT_EQ(t, ret, -1);
        KTEST_EXPECT_EQ(t, mapped, 0);

        uvmfree(table);
    }
}
KTEST_CASE(elf_broken_files);

/* Map the first len bytes of the file, so that reading more is a data abort. */
static const uchar *cut_file(uint64 len)
{
    memcpy(page + PGSIZE - len, file, len);

    return (uchar *)mapro(IMAGE_TO_PA(page), PGSIZE) + PGSIZE - len;
}

static void elf_broken_headers(struct ktest *t)
{
    const uint64 part = sizeof(struct elf64_ehdr) - 8;
    const uint64 headers = sizeof(struct elf64_ehdr) + sizeof(normal);
    struct elf_image image;

    make_file(normal, NELEM(normal));
    KTEST_EXPECT_EQ(t, loadelf(NULL, cut_file(part), part, &image), -1);

    /* PN_XNUM does not mean 65535 headers. This file has four. */
    ((struct elf64_ehdr *)file)->e_phnum = PN_XNUM;
    KTEST_EXPECT_EQ(t, loadelf(NULL, cut_file(headers), 1UL << 32, &image), -1);
}
KTEST_CASE(elf_broken_headers);
