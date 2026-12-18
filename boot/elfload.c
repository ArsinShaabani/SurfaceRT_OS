/* Portable ELF32/ARM loader - see elfload.h */
#include "elfload.h"

#define EI_NIDENT 16
#define EM_ARM 40
#define ET_EXEC 2
#define PT_LOAD 1
#define SHT_REL 9
#define SHF_ALLOC 0x2

#define R_ARM_PC24 1
#define R_ARM_ABS32 2
#define R_ARM_REL32 3
#define R_ARM_THM_CALL 10
#define R_ARM_RELATIVE 23
#define R_ARM_CALL 28
#define R_ARM_JUMP24 29
#define R_ARM_THM_JUMP24 30
#define R_ARM_PREL31 42
#define R_ARM_MOVW_ABS_NC 43
#define R_ARM_MOVT_ABS 44
#define R_ARM_MOVW_PREL_NC 45
#define R_ARM_MOVT_PREL 46

/* Relocations that encode a PC relative branch or offset: the displacement is
 * already correct after moving the whole image, so nothing to do. */
static int is_pc_relative(uint32_t type)
{
    switch (type) {
    case R_ARM_PC24:
    case R_ARM_REL32:
    case R_ARM_THM_CALL:
    case R_ARM_CALL:
    case R_ARM_JUMP24:
    case R_ARM_THM_JUMP24:
    case R_ARM_PREL31:
    case R_ARM_MOVW_PREL_NC:
    case R_ARM_MOVT_PREL:
        return 1;
    default:
        return 0;
    }
}

typedef struct {
    uint8_t e_ident[EI_NIDENT];
    uint16_t e_type, e_machine;
    uint32_t e_version, e_entry, e_phoff, e_shoff, e_flags;
    uint16_t e_ehsize, e_phentsize, e_phnum, e_shentsize, e_shnum, e_shstrndx;
} elf32_ehdr;

typedef struct {
    uint32_t p_type, p_offset, p_vaddr, p_paddr, p_filesz, p_memsz, p_flags,
        p_align;
} elf32_phdr;

typedef struct {
    uint32_t sh_name, sh_type, sh_flags, sh_addr, sh_offset, sh_size, sh_link,
        sh_info, sh_addralign, sh_entsize;
} elf32_shdr;

typedef struct {
    uint32_t r_offset, r_info;
} elf32_rel;

void elf_memcpy(void *dst, const void *src, uintptr_t n)
{
    uint8_t *d = (uint8_t *)dst;
    const uint8_t *s = (const uint8_t *)src;
    if ((((uintptr_t)d | (uintptr_t)s) & 3u) == 0u) {
        uint32_t *dw = (uint32_t *)d;
        const uint32_t *sw = (const uint32_t *)s;
        while (n >= 16u) {
            dw[0] = sw[0]; dw[1] = sw[1]; dw[2] = sw[2]; dw[3] = sw[3];
            dw += 4; sw += 4; n -= 16u;
        }
        while (n >= 4u) {
            *dw++ = *sw++;
            n -= 4u;
        }
        d = (uint8_t *)dw;
        s = (const uint8_t *)sw;
    }
    while (n--) {
        *d++ = *s++;
    }
}

void elf_memset(void *dst, int c, uintptr_t n)
{
    uint8_t *d = (uint8_t *)dst;
    uint8_t b = (uint8_t)c;
    if ((((uintptr_t)d) & 3u) == 0u && n >= 16u) {
        uint32_t w = (uint32_t)b | ((uint32_t)b << 8) |
                     ((uint32_t)b << 16) | ((uint32_t)b << 24);
        uint32_t *dw = (uint32_t *)d;
        while (n >= 16u) {
            dw[0] = w; dw[1] = w; dw[2] = w; dw[3] = w;
            dw += 4; n -= 16u;
        }
        while (n >= 4u) {
            *dw++ = w;
            n -= 4u;
        }
        d = (uint8_t *)dw;
    }
    while (n--) {
        *d++ = b;
    }
}

static int in_range(uintptr_t v, uintptr_t base, uintptr_t size)
{
    return v >= base && v - base < size;
}

/* MOVW/MOVT immediate accessors (ARMv7 encoding). */
static uint32_t movw_imm(uint32_t insn)
{
    return (((insn >> 16) & 0xF) << 12) | (insn & 0xFFF);
}

static uint32_t movt_imm(uint32_t insn)
{
    return (((insn >> 16) & 0xF) << 12) | (insn & 0xFFF);
}

static uint32_t set_movw_imm(uint32_t insn, uint32_t imm)
{
    return (insn & 0xFFF0F000u) | (((imm >> 12) & 0xF) << 16) | (imm & 0xFFF);
}

static uint32_t set_movt_imm(uint32_t insn, uint32_t imm)
{
    return (insn & 0xFFF0F000u) | (((imm >> 12) & 0xF) << 16) | (imm & 0xFFF);
}

int elf_load_image(const void *file, uintptr_t file_size, uintptr_t want_base,
                   elf_alloc_fn alloc, void *ctx, struct elf_image *out)
{
    const uint8_t *base = (const uint8_t *)file;
    const elf32_ehdr *eh;
    uintptr_t span_end, span_start;
    uintptr_t got = 0;
    intptr_t bias;
    uint32_t i, reloc_count = 0;
    int rc;

    if (!file || !out) {
        return ELF_E_TOO_SMALL;
    }
    if (file_size < sizeof(elf32_ehdr)) {
        return ELF_E_TOO_SMALL;
    }
    eh = (const elf32_ehdr *)base;
    if (eh->e_ident[0] != 0x7f || eh->e_ident[1] != 'E' || eh->e_ident[2] != 'L' ||
        eh->e_ident[3] != 'F') {
        return ELF_E_BAD_MAGIC;
    }
    if (eh->e_ident[4] != 1 || eh->e_ident[5] != 1) {
        return ELF_E_BAD_CLASS; /* only ELF32 little endian */
    }
    if (eh->e_machine != EM_ARM) {
        return ELF_E_NOT_ARM;
    }
    if (eh->e_type != ET_EXEC) {
        return ELF_E_NOT_EXEC;
    }
    if (!eh->e_phnum || eh->e_phentsize != sizeof(elf32_phdr) ||
        eh->e_phoff + (uintptr_t)eh->e_phnum * sizeof(elf32_phdr) > file_size) {
        return ELF_E_NO_SEGMENTS;
    }

    /* Find the address span covered by all loadable segments. */
    span_start = ~(uintptr_t)0;
    span_end = 0;
    for (i = 0; i < eh->e_phnum; i++) {
        const elf32_phdr *ph = (const elf32_phdr *)(base + eh->e_phoff +
                                                   i * sizeof(elf32_phdr));
        if (ph->p_type != PT_LOAD || !ph->p_memsz) {
            continue;
        }
        if (ph->p_offset + (uintptr_t)ph->p_filesz > file_size) {
            return ELF_E_TRUNCATED;
        }
        if (ph->p_vaddr < span_start) {
            span_start = ph->p_vaddr;
        }
        if (ph->p_vaddr + ph->p_memsz > span_end) {
            span_end = ph->p_vaddr + ph->p_memsz;
        }
    }
    if (span_start >= span_end) {
        return ELF_E_NO_SEGMENTS;
    }
    span_start &= ~(uintptr_t)0xFFFu;
    span_end = (span_end + 0xFFFu) & ~(uintptr_t)0xFFFu;

    if (!want_base) {
        want_base = span_start;
    }
    want_base &= ~(uintptr_t)0xFFFu;
    rc = alloc(want_base, span_end - span_start, &got, ctx);
    if (rc != 0 || !got) {
        return ELF_E_ALLOC;
    }
    bias = (intptr_t)got - (intptr_t)span_start;
    out->relocations = 0;

    for (i = 0; i < eh->e_phnum; i++) {
        const elf32_phdr *ph = (const elf32_phdr *)(base + eh->e_phoff +
                                                   i * sizeof(elf32_phdr));
        uint8_t *dst;
        if (ph->p_type != PT_LOAD || !ph->p_memsz) {
            continue;
        }
        dst = (uint8_t *)(uintptr_t)(ph->p_vaddr + bias);
        if (ph->p_filesz) {
            elf_memcpy(dst, base + ph->p_offset, ph->p_filesz);
        }
        if (ph->p_memsz > ph->p_filesz) {
            elf_memset(dst + ph->p_filesz, 0, ph->p_memsz - ph->p_filesz);
        }
    }

    /* Apply absolute relocations so the image runs at its new address.
     *
     * Two passes guarantee correct carry propagation for separated MOVW/MOVT
     * pairs: Pass 1 updates every R_ARM_MOVT_ABS while paired MOVW instructions
     * still hold their original low-16 bits; Pass 2 updates R_ARM_ABS32,
     * R_ARM_RELATIVE and R_ARM_MOVW_ABS_NC. */
    if (bias != 0 && eh->e_shoff && eh->e_shnum) {
        const elf32_shdr *sh;
        int pass;
        if (eh->e_shoff + (uintptr_t)eh->e_shnum * sizeof(elf32_shdr) > file_size) {
            return ELF_E_TRUNCATED;
        }
        sh = (const elf32_shdr *)(base + eh->e_shoff);
        for (pass = 0; pass < 2; pass++) {
            for (i = 0; i < eh->e_shnum; i++) {
                const elf32_rel *rels;
                uint32_t j, n;
                if (sh[i].sh_type != SHT_REL || !sh[i].sh_size) {
                    continue;
                }
                if (sh[i].sh_info >= eh->e_shnum ||
                    (sh[i].sh_info != 0 && !(sh[sh[i].sh_info].sh_flags & SHF_ALLOC))) {
                    continue;
                }
                if (sh[i].sh_offset + (uintptr_t)sh[i].sh_size > file_size) {
                    return ELF_E_TRUNCATED;
                }
                rels = (const elf32_rel *)(base + sh[i].sh_offset);
                n = sh[i].sh_size / sizeof(elf32_rel);
                for (j = 0; j < n; j++) {
                    uint32_t type = rels[j].r_info & 0xFFu;
                    uint32_t sym = rels[j].r_info >> 8;
                    uintptr_t target = (uintptr_t)(rels[j].r_offset + bias);

                    if (is_pc_relative(type)) {
                        continue;
                    }
                    if (!in_range(target, got, span_end - span_start)) {
                        return ELF_E_BAD_RANGE;
                    }
                    if (pass == 0) {
                        if (type != R_ARM_MOVT_ABS) {
                            continue;
                        }
                        {
                            uint32_t insn = *(uint32_t *)(uintptr_t)target;
                            uint32_t hi_imm = movt_imm(insn);
                            uint32_t rd = (insn >> 12) & 0xFu;
                            uint32_t new_hi;

                            if (((uint32_t)bias & 0xFFFFu) == 0u) {
                                new_hi = (hi_imm + ((uint32_t)bias >> 16)) & 0xFFFFu;
                            } else {
                                /* Find the matching R_ARM_MOVW_ABS_NC in this section
                                 * (backward first, then forward within 128 bytes) to
                                 * capture any low-16 carry into bit 16. */
                                uint32_t lo_imm = 0;
                                int found = 0;
                                uint32_t m;
                                for (m = j; m > 0; m--) {
                                    uint32_t idx = m - 1u;
                                    uint32_t t2_off = rels[idx].r_offset;
                                    if (rels[j].r_offset >= t2_off &&
                                        rels[j].r_offset - t2_off > 128u) {
                                        break;
                                    }
                                    if ((rels[idx].r_info & 0xFFu) == R_ARM_MOVW_ABS_NC &&
                                        (rels[idx].r_info >> 8) == sym) {
                                        uintptr_t t2 = (uintptr_t)(t2_off + bias);
                                        if (in_range(t2, got, span_end - span_start)) {
                                            uint32_t w_insn = *(uint32_t *)(uintptr_t)t2;
                                            if (((w_insn >> 12) & 0xFu) == rd) {
                                                lo_imm = movw_imm(w_insn);
                                                found = 1;
                                                break;
                                            }
                                        }
                                    }
                                }
                                if (!found) {
                                    for (m = j + 1u; m < n; m++) {
                                        uint32_t t2_off = rels[m].r_offset;
                                        if (t2_off >= rels[j].r_offset &&
                                            t2_off - rels[j].r_offset > 128u) {
                                            break;
                                        }
                                        if ((rels[m].r_info & 0xFFu) == R_ARM_MOVW_ABS_NC &&
                                            (rels[m].r_info >> 8) == sym) {
                                            uintptr_t t2 = (uintptr_t)(t2_off + bias);
                                            if (in_range(t2, got, span_end - span_start)) {
                                                uint32_t w_insn = *(uint32_t *)(uintptr_t)t2;
                                                if (((w_insn >> 12) & 0xFu) == rd) {
                                                    lo_imm = movw_imm(w_insn);
                                                    found = 1;
                                                    break;
                                                }
                                            }
                                        }
                                    }
                                }
                                if (found) {
                                    uint32_t full = ((hi_imm << 16) | lo_imm) + (uint32_t)bias;
                                    new_hi = (full >> 16) & 0xFFFFu;
                                } else {
                                    new_hi = (hi_imm + ((uint32_t)bias >> 16)) & 0xFFFFu;
                                }
                            }
                            *(uint32_t *)(uintptr_t)target = set_movt_imm(insn, new_hi);
                            reloc_count++;
                        }
                        continue;
                    }

                    switch (type) {
                    case R_ARM_ABS32:
                    case R_ARM_RELATIVE:
                        *(uint32_t *)(uintptr_t)target += (uint32_t)bias;
                        reloc_count++;
                        break;
                    case R_ARM_MOVW_ABS_NC: {
                        uint32_t insn = *(uint32_t *)(uintptr_t)target;
                        uint32_t new_lo = (movw_imm(insn) + ((uint32_t)bias & 0xFFFFu)) & 0xFFFFu;
                        *(uint32_t *)(uintptr_t)target = set_movw_imm(insn, new_lo);
                        reloc_count++;
                        break;
                    }
                    case R_ARM_MOVT_ABS:
                        /* already updated in pass 0 */
                        break;
                    default:
                        return ELF_E_RELOC_UNSUPPORTED;
                    }
                }
            }
        }
    }

    out->entry = (uintptr_t)(eh->e_entry + bias);
    out->load_base = got;
    out->link_base = span_start;
    out->span = span_end - span_start;
    out->file_size = file_size;
    out->relocations = reloc_count;
    return ELF_OK;
}
