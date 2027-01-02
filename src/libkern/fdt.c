/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * Copyright (c) 2026, Arka Mondal. All rights reserved.
 * Use of this source code is governed by a BSD-style license that
 * can be found in the LICENSE file.
 */

/*
 * fdt.c - flattened device tree reader
 *
 * Layout: a header, then a structure block of nested BEGIN_NODE / PROP /
 * END_NODE tokens, then a strings block holding the property names.
 *
 * fdt_check_tag() is the only function that advances over a token, so it is the
 * only one that validates. fdt_open() uses it to check the whole tree. Every
 * other function reads through fdt_next_tag(), which panics on damage.
 */

#include <sys/fdt.h>
#include <sys/kassert.h>
#include <sys/kio.h>
#include <sys/string.h>
#include <sys/types.h>

#define FDT_MAGIC      0xD00DFEED
#define FDT_BEGIN_NODE 0x00000001
#define FDT_END_NODE   0x00000002
#define FDT_PROP       0x00000003
#define FDT_NOP        0x00000004
#define FDT_END        0x00000009

/* The first version whose header holds the size of the structure block */
#define FDT_VERSION 17

struct fdt_header {
    uint32 magic;
    uint32 totalsize;
    uint32 off_dt_struct;
    uint32 off_dt_strings;
    uint32 off_mem_rsvmap;
    uint32 version;
    uint32 last_comp_version;
    uint32 boot_cpuid_phys;
    uint32 size_dt_strings;
    uint32 size_dt_struct;
};

CTASSERT(sizeof(struct fdt_header) == FDT_HEADER_SIZE, "FDT_HEADER_SIZE");

struct fdt_tag {
    uint32 type;
    const char *name;  /* node name, or property name */
    const void *value; /* properties only */
    uint32 len;
};

/* The node a walk was at after 1, 2, 4, 8... steps, whichever came last */
struct fdt_trail {
    const uint32 *mark;
    uint32 steps;
};

struct fdt_imap {
    const uint32 *map;
    const uint32 *mask;
    uint32 mapcells;
    uint32 na;
    uint32 ni;
    uint32 key[FDT_MAX_IRQ_ARGS];
};

uint32 fdt32(uint32 v)
{
    return __builtin_bswap32(v);
}

uint64 fdt64(const uint32 *cells)
{
    return ((uint64)fdt32(cells[0]) << 32) | fdt32(cells[1]);
}

int fdt_cells(const uint32 *cells, int n, uint64 *out)
{
    uint64 v;
    int i;

    if (n < 1 || n > FDT_MAX_CELLS) {
        return 0;
    }

    v = 0;

    for (i = 0; i < n; i++) {
        if ((v >> 32) != 0) {
            return 0;
        }

        v = (v << 32) | fdt32(cells[i]);
    }

    *out = v;

    return 1;
}

/* Words that len bytes take in the structure block, with their padding */
static uint32 fdt_words(uint32 len)
{
    return len / 4 + (len % 4 != 0);
}

/*
 * The name comes from the blob, so the terminator may not be there. Returns the
 * length including the NUL, or 0 if it runs past the block.
 */
static uint32 fdt_namelen(const char *name, const char *end)
{
    const char *s = name;

    while (s < end && *s != '\0') {
        s++;
    }

    return (s < end) ? (uint32)(s - name) + 1 : 0;
}

/*
 * Advance *pp over one token and describe it. Offsets and lengths come from the
 * blob, so each is checked against what is left of its block. Returns what is
 * wrong with the token, or NULL.
 */
static const char *fdt_check_tag(const struct fdt *fdt, const uint32 **pp,
    struct fdt_tag *tag)
{
    const uint32 *p = *pp;
    uint32 nameoff, namelen, words;

    if (p >= fdt->struct_end) {
        return "structure block ends without FDT_END";
    }

    tag->type = fdt32(*p++);
    tag->name = NULL;
    tag->value = NULL;
    tag->len = 0;

    switch (tag->type) {
        case FDT_BEGIN_NODE:
            tag->name = (const char *)p;
            namelen = fdt_namelen(tag->name, (const char *)fdt->struct_end);

            if (namelen == 0) {
                return "unterminated node name";
            }

            p += fdt_words(namelen);
            break;
        case FDT_PROP:
            if (fdt->struct_end - p < 2) {
                return "truncated property header";
            }

            tag->len = fdt32(*p++);
            nameoff = fdt32(*p++);

            if (nameoff >= fdt->strings_end - fdt->strings) {
                return "property name outside the strings block";
            }

            words = fdt_words(tag->len);

            if (words > fdt->struct_end - p) {
                return "property value outside the structure block";
            }

            tag->name = fdt->strings + nameoff;
            tag->value = p;
            p += words;
            break;
        case FDT_END_NODE:
        case FDT_NOP:
        case FDT_END:
            break;
        default:
            return "unknown token";
    }

    *pp = p;

    return NULL;
}

static const uint32 *fdt_next_tag(const struct fdt *fdt, const uint32 *p,
    struct fdt_tag *tag)
{
    const char *why = fdt_check_tag(fdt, &p, tag);

    if (why != NULL) {
        panic("fdt: %s", why);
    }

    return p;
}

/* Returns what is wrong with the structure block, or NULL. */
static const char *fdt_check_struct(const struct fdt *fdt)
{
    const uint32 *p = fdt->struct_start;
    struct fdt_tag tag;
    const char *why;
    int depth = 0;

    do {
        why = fdt_check_tag(fdt, &p, &tag);

        if (why != NULL) {
            return why;
        }

        if (tag.type == FDT_BEGIN_NODE) {
            depth++;
        } else if (tag.type == FDT_END_NODE) {
            depth--;
        }

        if (depth < 0) {
            return "node ends before it begins";
        }
    } while (tag.type != FDT_END);

    return (depth == 0) ? NULL : "node does not end";
}

/* The size of the blob, or 0 if this is not the header of one. */
uint32 fdt_totalsize(const void *blob)
{
    const struct fdt_header *header = blob;
    uint32 size = fdt32(header->totalsize);

    if (fdt32(header->magic) != FDT_MAGIC || size < sizeof(*header)) {
        return 0;
    }

    return size;
}

/* An entry is an address and a size, two cells each. 0, 0 ends the list. */
static bool fdt_count_reserves(struct fdt *fdt, const uint32 *limit)
{
    const uint32 *entry = fdt->reserves;
    uint32 n;

    for (n = 0; limit - entry >= 4; n++, entry += 4) {
        if (fdt64(entry) == 0 && fdt64(entry + 2) == 0) {
            fdt->nreserves = n;
            return true;
        }
    }

    return false;
}

const char *fdt_open(struct fdt *fdt, const void *blob)
{
    const struct fdt_header *header;
    uint32 totalsize, version, off_struct, off_strings, off_reserves;
    uint32 size_struct, size_strings;

    header = blob;
    totalsize = fdt_totalsize(blob);

    if (totalsize == 0) {
        return "bad magic or size";
    }

    version = fdt32(header->version);

    /* A newer format is fine if it says it can be read as version 17. */
    if (version < FDT_VERSION
        || fdt32(header->last_comp_version) > FDT_VERSION) {
        return "unsupported format version";
    }

    off_struct = fdt32(header->off_dt_struct);
    off_strings = fdt32(header->off_dt_strings);
    off_reserves = fdt32(header->off_mem_rsvmap);
    size_strings = fdt32(header->size_dt_strings);
    size_struct = fdt32(header->size_dt_struct);

    if (off_struct > totalsize
        || size_struct > totalsize - off_struct
        || off_strings > totalsize
        || size_strings > totalsize - off_strings
        || off_reserves > totalsize) {
        return "block outside the blob";
    }

    if (off_struct % 4 != 0 || size_struct % 4 != 0) {
        return "misaligned structure block";
    }

    if (off_reserves % 8 != 0) {
        return "misaligned memory reservation block";
    }

    fdt->struct_start = (const uint32 *)((const char *)blob + off_struct);
    fdt->struct_end = (const uint32 *)((const char *)blob + off_struct
        + size_struct);
    fdt->strings = (const char *)blob + off_strings;
    fdt->strings_end = fdt->strings + size_strings;
    fdt->reserves = (const uint32 *)((const char *)blob + off_reserves);

    if (!fdt_count_reserves(fdt, (const uint32 *)blob + totalsize / 4)) {
        return "memory reservation block has no end";
    }

    /* With this, no property name can run past the block. */
    if (size_strings != 0 && fdt->strings_end[-1] != '\0') {
        return "strings block does not end with a NUL";
    }

    return fdt_check_struct(fdt);
}

int fdt_memreserve(const struct fdt *fdt, uint32 i, uint64 *addr, uint64 *size)
{
    if (i >= fdt->nreserves) {
        return 0;
    }

    *addr = fdt64(fdt->reserves + (uint64)i * 4);
    *size = fdt64(fdt->reserves + (uint64)i * 4 + 2);

    return 1;
}

int fdt_first_node(const struct fdt *fdt, struct fdt_node *node)
{
    node->props = fdt->struct_start;
    node->name = NULL;
    node->depth = -1;

    return fdt_next_node(fdt, node);
}

/* Document order, so a node's children are visited before its siblings. */
int fdt_next_node(const struct fdt *fdt, struct fdt_node *node)
{
    struct fdt_tag tag;
    const uint32 *p;

    p = node->props;

    while (true) {
        p = fdt_next_tag(fdt, p, &tag);

        switch (tag.type) {
            case FDT_BEGIN_NODE:
                node->depth++;
                node->name = tag.name;
                node->props = p;
                return 1;
            case FDT_END_NODE:
                node->depth--;
                break;
            case FDT_END:
                return 0;
            default:
                break;
        }
    }
}

int fdt_first_subnode(const struct fdt *fdt, const struct fdt_node *parent,
    struct fdt_node *child)
{
    *child = *parent;

    return fdt_next_subnode(fdt, parent, child);
}

int fdt_next_subnode(const struct fdt *fdt, const struct fdt_node *parent,
    struct fdt_node *child)
{
    while (fdt_next_node(fdt, child)) {
        /* Back at or above the parent means its subtree is done. */
        if (child->depth <= parent->depth) {
            return 0;
        }

        if (child->depth == parent->depth + 1) {
            return 1;
        }
    }

    return 0;
}

int fdt_node_is(const struct fdt_node *node, const char *name)
{
    const char *s = node->name;

    while (*name != '\0') {
        if (*s != *name) {
            return 0;
        }

        s++;
        name++;
    }

    return (*s == '\0' || *s == '@');
}

static int fdt_name_eq(const char *s, const char *name, uint32 len)
{
    uint32 i;

    for (i = 0; i < len; i++) {
        if (s[i] != name[i]) {
            return 0;
        }
    }

    return s[len] == '\0';
}

static const void *fdt_getprop_namelen(const struct fdt *fdt,
    const struct fdt_node *node, const char *name, uint32 namelen, uint32 *lenp)
{
    struct fdt_tag tag;
    const uint32 *p;

    p = node->props;

    while (true) {
        p = fdt_next_tag(fdt, p, &tag);

        if (tag.type == FDT_NOP) {
            continue;
        }

        /* Properties come before children, so anything else ends the list. */
        if (tag.type != FDT_PROP) {
            return NULL;
        }

        if (fdt_name_eq(tag.name, name, namelen)) {
            if (lenp != NULL) {
                *lenp = tag.len;
            }

            return tag.value;
        }
    }
}

const void *fdt_getprop(const struct fdt *fdt, const struct fdt_node *node,
    const char *name, uint32 *lenp)
{
    return fdt_getprop_namelen(fdt, node, name, (uint32)strlen(name), lenp);
}

int fdt_hasprop(const struct fdt *fdt, const struct fdt_node *node,
    const char *name)
{
    return fdt_getprop(fdt, node, name, NULL) != NULL;
}

int fdt_prop_u32(const struct fdt *fdt, const struct fdt_node *node,
    const char *name, uint32 *out)
{
    const uint32 *v;
    uint32 len;

    v = fdt_getprop(fdt, node, name, &len);

    if (v == NULL || len < 4) {
        return 0;
    }

    *out = fdt32(*v);

    return 1;
}

int fdt_node_by_phandle(const struct fdt *fdt, uint32 phandle,
    struct fdt_node *node)
{
    uint32 v;
    int ok;

    for (ok = fdt_first_node(fdt, node); ok; ok = fdt_next_node(fdt, node)) {
        if (fdt_prop_u32(fdt, node, "phandle", &v) && v == phandle) {
            return 1;
        }
    }

    return 0;
}

/* Position of string s in a property that holds a list of strings */
int fdt_string_index(const struct fdt *fdt, const struct fdt_node *node,
    const char *name, const char *s, uint32 *index)
{
    const char *p;
    uint32 len, n, i;

    p = fdt_getprop(fdt, node, name, &len);

    if (p == NULL) {
        return 0;
    }

    for (i = 0; len > 0; i++) {
        n = fdt_namelen(p, p + len);

        if (n == 0) {
            break;
        }

        if (strcmp(p, s) == 0) {
            *index = i;
            return 1;
        }

        p += n;
        len -= n;
    }

    return 0;
}

int fdt_node_is_compatible(const struct fdt *fdt, const struct fdt_node *node,
    const char *compat)
{
    uint32 i;

    return fdt_string_index(fdt, node, "compatible", compat, &i);
}

int fdt_parent(const struct fdt *fdt, const struct fdt_node *node,
    struct fdt_node *parent)
{
    struct fdt_node cur, last;
    int ok, found;

    if (node->depth <= 0) {
        return 0;
    }

    found = 0;

    for (ok = fdt_first_node(fdt, &cur); ok; ok = fdt_next_node(fdt, &cur)) {
        if (cur.props == node->props) {
            break;
        }

        if (cur.depth == node->depth - 1) {
            last = cur;
            found = 1;
        }
    }

    if (!found) {
        return 0;
    }

    *parent = last;

    return 1;
}

/* A bus that does not say has 2 address cells and 1 size cell. */
static int fdt_bus_cells(const struct fdt *fdt, const struct fdt_node *bus,
    int *acells, int *scells)
{
    uint32 na = 2, ns = 1;

    fdt_prop_u32(fdt, bus, "#address-cells", &na);
    fdt_prop_u32(fdt, bus, "#size-cells", &ns);

    if (na < 1 || na > FDT_MAX_CELLS || ns < 1 || ns > FDT_MAX_CELLS) {
        return 0;
    }

    *acells = (int)na;
    *scells = (int)ns;

    return 1;
}

static int fdt_range_up(const struct fdt *fdt, const struct fdt_node *bus,
    uint64 *addr, int na, int ns, int pna)
{
    const uint32 *ranges;
    uint64 cbase, pbase, size;
    uint32 len, one, off;

    ranges = fdt_getprop(fdt, bus, "ranges", &len);

    if (ranges == NULL) {
        return 0;
    }

    if (len == 0) {
        return 1;
    }

    one = (uint32)(na + pna + ns);
    len >>= 2;

    for (off = 0; off + one <= len; off += one) {
        if (!fdt_cells(ranges + off, na, &cbase)
            || !fdt_cells(ranges + off + na, pna, &pbase)
            || !fdt_cells(ranges + off + na + pna, ns, &size)) {
            return 0;
        }

        if (*addr >= cbase && *addr - cbase < size) {
            if (pbase + (*addr - cbase) < pbase) {
                return 0;
            }

            *addr = pbase + (*addr - cbase);
            return 1;
        }
    }

    return 0;
}

int fdt_reg_count(const struct fdt *fdt, const struct fdt_node *node)
{
    struct fdt_node bus;
    uint32 len, one;
    int na, ns;

    if (fdt_getprop(fdt, node, "reg", &len) == NULL) {
        return 0;
    }

    if (!fdt_parent(fdt, node, &bus) || !fdt_bus_cells(fdt, &bus, &na, &ns)) {
        return -1;
    }

    one = (uint32)(na + ns) * 4;

    return (len % one == 0) ? (int)(len / one) : -1;
}

int fdt_translate_reg(const struct fdt *fdt, const struct fdt_node *node,
    uint32 index, uint64 *addrp, uint64 *sizep)
{
    struct fdt_node bus, up;
    const uint32 *reg;
    uint64 addr, size;
    uint32 len;
    int na, ns, pna, pns;

    reg = fdt_getprop(fdt, node, "reg", &len);

    if (reg == NULL
        || !fdt_parent(fdt, node, &bus)
        || !fdt_bus_cells(fdt, &bus, &na, &ns)) {
        return 0;
    }

    if (((uint64)index + 1) * (uint32)(na + ns) * 4 > len) {
        return 0;
    }

    reg += (uint64)index * (uint32)(na + ns);

    if (!fdt_cells(reg, na, &addr) || !fdt_cells(reg + na, ns, &size)) {
        return 0;
    }

    while (fdt_parent(fdt, &bus, &up)) {
        if (!fdt_bus_cells(fdt, &up, &pna, &pns)) {
            return 0;
        }

        if (!fdt_range_up(fdt, &bus, &addr, na, ns, pna)) {
            return 0;
        }

        na = pna;
        ns = pns;
        bus = up;
    }

    *addrp = addr;

    if (sizep != NULL) {
        *sizep = size;
    }

    return 1;
}

int fdt_node_is_available(const struct fdt *fdt, const struct fdt_node *node)
{
    const char *status;
    uint32 len;

    status = fdt_getprop(fdt, node, "status", &len);

    if (status == NULL) {
        return 1;
    }

    if (len == 0 || status[len - 1] != '\0') {
        return 0;
    }

    return (strcmp(status, "okay") == 0 || strcmp(status, "ok") == 0);
}

static int fdt_component_eq(const char *name, const char *comp, uint32 len)
{
    uint32 i;

    for (i = 0; i < len; i++) {
        if (name[i] != comp[i]) {
            return 0;
        }
    }

    if (name[len] == '\0') {
        return 1;
    }

    if (name[len] != '@') {
        return 0;
    }

    for (i = 0; i < len; i++) {
        if (comp[i] == '@') {
            return 0;
        }
    }

    return 1;
}

static int fdt_walk_path(const struct fdt *fdt, struct fdt_node *node,
    const char *p, const char *end)
{
    struct fdt_node child;
    const char *q;
    int ok;

    while (p < end) {
        while (p < end && *p == '/') {
            p++;
        }

        if (p == end) {
            break;
        }

        for (q = p; q < end && *q != '/'; q++) {
            continue;
        }

        for (ok = fdt_first_subnode(fdt, node, &child); ok;
            ok = fdt_next_subnode(fdt, node, &child)) {
            if (fdt_component_eq(child.name, p, (uint32)(q - p))) {
                break;
            }
        }

        if (!ok) {
            return 0;
        }

        *node = child;
        p = q;
    }

    return 1;
}

static const char fdt_aliases[] = "aliases";

int fdt_find_path(const struct fdt *fdt, const char *path, uint32 len,
    struct fdt_node *node)
{
    struct fdt_node aliases;
    const char *end, *q, *target;
    uint32 tlen;

    end = path + len;

    if (len == 0 || !fdt_first_node(fdt, node)) {
        return 0;
    }

    if (len > 0 && path[0] != '/') {
        for (q = path; q < end && *q != '/'; q++) {
            continue;
        }

        aliases = *node;

        if (!fdt_walk_path(fdt, &aliases, fdt_aliases,
                fdt_aliases + sizeof(fdt_aliases) - 1)) {
            return 0;
        }

        target = fdt_getprop_namelen(fdt, &aliases, path, (uint32)(q - path),
            &tlen);

        if (target == NULL
            || tlen < 2
            || target[0] != '/'
            || target[tlen - 1] != '\0') {
            return 0;
        }

        if (!fdt_walk_path(fdt, node, target, target + tlen - 1)) {
            return 0;
        }

        path = q;
    }

    return fdt_walk_path(fdt, node, path, end);
}

/*
 * Call for each node of a walk through the interrupt tree. Returns 1 if the
 * tree is damaged and the walk goes round in a loop.
 */
static int fdt_walk_loops(struct fdt_trail *trail, const struct fdt_node *node)
{
    if (node->props == trail->mark) {
        return 1;
    }

    trail->steps++;
    if ((trail->steps & (trail->steps - 1)) == 0) {
        trail->mark = node->props;
    }

    return 0;
}

static int fdt_irq_parent(const struct fdt *fdt, const struct fdt_node *node,
    struct fdt_node *parent)
{
    struct fdt_trail trail = {NULL, 0};
    struct fdt_node cur, next;
    uint32 ph, v;

    cur = *node;

    while (!fdt_walk_loops(&trail, &cur)) {
        if (fdt_prop_u32(fdt, &cur, "interrupt-parent", &ph)) {
            if (!fdt_node_by_phandle(fdt, ph, &next)) {
                return 0;
            }
        } else if (!fdt_parent(fdt, &cur, &next)) {
            return 0;
        }

        if (fdt_prop_u32(fdt, &next, "#interrupt-cells", &v)) {
            *parent = next;
            return 1;
        }

        cur = next;
    }

    return 0;
}

static int fdt_irq_spec(const struct fdt *fdt, const struct fdt_node *node,
    uint32 index, struct fdt_node *parent, struct fdt_irq *irq)
{
    const uint32 *p;
    uint32 len, off, n, i;

    p = fdt_getprop(fdt, node, "interrupts-extended", &len);

    if (p != NULL) {
        len >>= 2;

        for (off = 0, i = 0; off < len; off += 1 + n, i++) {
            if (!fdt_node_by_phandle(fdt, fdt32(p[off]), parent)
                || !fdt_prop_u32(fdt, parent, "#interrupt-cells", &n)
                || n < 1
                || n > FDT_MAX_IRQ_ARGS
                || n > len - off - 1) {
                return 0;
            }

            if (i == index) {
                break;
            }
        }

        if (off >= len) {
            return 0;
        }

        p += off + 1;
    } else {
        p = fdt_getprop(fdt, node, "interrupts", &len);

        if (p == NULL
            || !fdt_irq_parent(fdt, node, parent)
            || !fdt_prop_u32(fdt, parent, "#interrupt-cells", &n)
            || n < 1
            || n > FDT_MAX_IRQ_ARGS
            || ((uint64)index + 1) * n * 4 > len) {
            return 0;
        }

        p += (uint64)index * n;
    }

    irq->ncells = n;

    for (i = 0; i < n; i++) {
        irq->cells[i] = fdt32(p[i]);
    }

    return 1;
}

static uint32 fdt_irq_unit(const struct fdt *fdt, const struct fdt_node *node,
    uint32 *addr)
{
    struct fdt_node bus;
    const uint32 *reg;
    uint32 len, na = 2, i;

    reg = fdt_getprop(fdt, node, "reg", &len);

    if (reg == NULL || !fdt_parent(fdt, node, &bus)) {
        return 0;
    }

    fdt_prop_u32(fdt, &bus, "#address-cells", &na);

    if (na > FDT_MAX_CELLS || na * 4 > len) {
        return 0;
    }

    for (i = 0; i < na; i++) {
        addr[i] = fdt32(reg[i]);
    }

    return na;
}

static uint32 fdt_imap_mask(const struct fdt_imap *im, uint32 i)
{
    return (im->mask != NULL) ? fdt32(im->mask[i]) : ~0U;
}

static int fdt_imap_key(const struct fdt *fdt, const struct fdt_node *nexus,
    const uint32 *addr, uint32 naddr, const struct fdt_irq *irq,
    struct fdt_imap *im)
{
    uint32 len, mlen, m, i;

    im->map = fdt_getprop(fdt, nexus, "interrupt-map", &len);
    im->mask = fdt_getprop(fdt, nexus, "interrupt-map-mask", &mlen);

    if (!fdt_prop_u32(fdt, nexus, "#address-cells", &im->na)) {
        im->na = 2;
    }

    im->ni = irq->ncells;

    if (im->map == NULL
        || im->na > FDT_MAX_CELLS
        || im->na + im->ni > FDT_MAX_IRQ_ARGS
        || (im->mask != NULL && mlen != (im->na + im->ni) * 4)) {
        return 0;
    }

    for (i = 0; i < im->na + im->ni; i++) {
        m = fdt_imap_mask(im, i);

        if (i < im->na && i >= naddr && m != 0) {
            return 0;
        }

        if (i < im->na) {
            im->key[i] = (i < naddr) ? addr[i] & m : 0;
        } else {
            im->key[i] = irq->cells[i - im->na] & m;
        }
    }

    im->mapcells = len >> 2;

    return 1;
}

static int fdt_imap_parent(const struct fdt *fdt, uint32 ph,
    struct fdt_node *pnode, uint32 *pa, uint32 *pi)
{
    if (!fdt_node_by_phandle(fdt, ph, pnode)
        || !fdt_prop_u32(fdt, pnode, "#interrupt-cells", pi)) {
        return 0;
    }

    if (!fdt_prop_u32(fdt, pnode, "#address-cells", pa)) {
        *pa = 0;
    }

    return (*pi >= 1 && *pa <= FDT_MAX_CELLS && *pa + *pi <= FDT_MAX_IRQ_ARGS);
}

static int fdt_imap_match(const struct fdt_imap *im, const uint32 *entry)
{
    for (uint32 i = 0; i < im->na + im->ni; i++) {
        if ((fdt32(entry[i]) & fdt_imap_mask(im, i)) != im->key[i]) {
            return 0;
        }
    }

    return 1;
}

static void fdt_imap_take(const uint32 *out, uint32 pa, uint32 pi, uint32 *addr,
    uint32 *naddr, struct fdt_irq *irq)
{
    for (uint32 i = 0; i < pa; i++) {
        addr[i] = fdt32(out[i]);
    }

    for (uint32 i = 0; i < pi; i++) {
        irq->cells[i] = fdt32(out[pa + i]);
    }

    *naddr = pa;
    irq->ncells = pi;
}

/* 0: no usable entry. 1: move on to *parent. 2: the nexus maps to itself. */
static int fdt_irq_map(const struct fdt *fdt, const struct fdt_node *nexus,
    uint32 *addr, uint32 *naddr, struct fdt_irq *irq, struct fdt_node *parent)
{
    struct fdt_imap im;
    struct fdt_node pnode;
    const uint32 *entry;
    uint32 child, pa, pi, ph, seen, off, one;

    if (!fdt_imap_key(fdt, nexus, addr, *naddr, irq, &im)) {
        return 0;
    }

    child = im.na + im.ni;
    seen = 0;
    pa = pi = 0;

    for (off = 0; off + child < im.mapcells; off += one) {
        entry = im.map + off;
        ph = fdt32(entry[child]);

        if (ph == 0 || ph == ~0U) {
            return 0;
        }

        if (ph != seen) {
            if (!fdt_imap_parent(fdt, ph, &pnode, &pa, &pi)) {
                return 0;
            }

            seen = ph;
        }

        one = child + 1 + pa + pi;

        if (one > im.mapcells - off) {
            return 0;
        }

        if (fdt_imap_match(&im, entry) && fdt_node_is_available(fdt, &pnode)) {
            fdt_imap_take(entry + child + 1, pa, pi, addr, naddr, irq);
            *parent = pnode;

            return (pnode.props == nexus->props) ? 2 : 1;
        }
    }

    return 0;
}

static int fdt_irq_walk(const struct fdt *fdt, struct fdt_node cur,
    uint32 *addr, uint32 naddr, struct fdt_irq *irq)
{
    struct fdt_trail trail = {NULL, 0};
    struct fdt_node next;
    uint32 v;
    int r;

    while (!fdt_walk_loops(&trail, &cur)) {
        if (fdt_hasprop(fdt, &cur, "interrupt-map")) {
            r = fdt_irq_map(fdt, &cur, addr, &naddr, irq, &next);

            if (r == 0) {
                return 0;
            }

            if (r == 2) {
                irq->ctrl = next;
                return 1;
            }
        } else if (fdt_hasprop(fdt, &cur, "interrupt-controller")) {
            irq->ctrl = cur;
            return 1;
        } else if (!fdt_irq_parent(fdt, &cur, &next)
            || !fdt_prop_u32(fdt, &next, "#interrupt-cells", &v)
            || v != irq->ncells) {
            return 0;
        }

        cur = next;
    }

    return 0;
}

int fdt_irq(const struct fdt *fdt, const struct fdt_node *node, uint32 index,
    struct fdt_irq *irq)
{
    struct fdt_node parent;
    uint32 addr[FDT_MAX_CELLS];
    uint32 naddr;

    if (!fdt_irq_spec(fdt, node, index, &parent, irq)) {
        return 0;
    }

    naddr = fdt_irq_unit(fdt, node, addr);

    return fdt_irq_walk(fdt, parent, addr, naddr, irq);
}
