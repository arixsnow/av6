/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * Copyright (c) 2026, Arka Mondal. All rights reserved.
 * Use of this source code is governed by a BSD-style license that
 * can be found in the LICENSE file.
 */

#ifndef _AV6_ELF_H_
#define _AV6_ELF_H_

#include <sys/types.h>

/*
 * elf.h - program files in the ELF64 format
 *
 * The names are those of the System V ABI, with the structs in lower case. Only
 * what the loader uses is here.
 */

/* Bytes of e_ident */
#define EI_MAG0    0
#define EI_MAG1    1
#define EI_MAG2    2
#define EI_MAG3    3
#define EI_CLASS   4
#define EI_DATA    5
#define EI_VERSION 6
#define EI_NIDENT  16

struct elf64_ehdr {
    uchar e_ident[EI_NIDENT];
    uint16 e_type;
    uint16 e_machine;
    uint32 e_version;
    uint64 e_entry; /* address of the first instruction */
    uint64 e_phoff; /* file offset of the program headers */
    uint64 e_shoff;
    uint32 e_flags;
    uint16 e_ehsize;
    uint16 e_phentsize; /* size of one program header */
    uint16 e_phnum;
    uint16 e_shentsize;
    uint16 e_shnum;
    uint16 e_shstrndx;
};

#define ELFMAG0     0x7F
#define ELFMAG1     'E'
#define ELFMAG2     'L'
#define ELFMAG3     'F'
#define ELFCLASS64  2
#define ELFDATA2LSB 1 /* little-endian */
#define EV_CURRENT  1
#define ET_EXEC     2 /* runs at fixed addresses */
#define EM_AARCH64  183
#define PN_XNUM     0xFFFF /* e_phnum is too small for the real number */

/* A program header. PT_LOAD describes one segment of memory. */
struct elf64_phdr {
    uint32 p_type;
    uint32 p_flags;
    uint64 p_offset; /* where its bytes start in the file */
    uint64 p_vaddr;
    uint64 p_paddr;
    uint64 p_filesz;
    uint64 p_memsz; /* the bytes after p_filesz are zero */
    uint64 p_align;
};

#define PT_LOAD   1
#define PT_INTERP 3
#define PT_STACK  0x6474E551U /* p_flags are the rights for the stack */

#define PF_X      (1U << 0)
#define PF_W      (1U << 1)
#define PF_R      (1U << 2)

/* A program in memory */
struct elf_image {
    uintptr entry;
    uintptr end; /* of the segments. The stack is the page that starts here. */
    char *stack; /* kernel address of the stack page */
};

/*
 * Map the program in file and its stack into an empty user page table. The file
 * must be aligned to 8 bytes.
 *
 * Returns -1, with nothing mapped, if the program cannot run on AV6 or if there
 * is not enough memory.
 */
int loadelf(pte_t *pagetable, const uchar *file, uint64 size,
    struct elf_image *image);

#endif /* _AV6_ELF_H_ */
