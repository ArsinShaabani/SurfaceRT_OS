/*
 * SurfaceRT_OS - NES (MOS 6502 + 2C02 PPU) Core & Sega Genesis ROM Inspector
 *
 * Portable C99: zero host/kernel dependencies beyond <srtos/nes.h> and
 * <srtos/string.h> so it compiles identically for ARM Cortex-A15 and host tests.
 */
#include <srtos/nes.h>
#include <srtos/string.h>

/* 6502 Status Flag bits */
#define F_C 0x01u
#define F_Z 0x02u
#define F_I 0x04u
#define F_D 0x08u
#define F_B 0x10u
#define F_U 0x20u
#define F_V 0x40u
#define F_N 0x80u

/* Authentic 64-color NTSC NES 2C02 palette (0xAARRGGBB) */
static const u32 g_nes_palette[64] = {
    0xFF666666u, 0xFF002A88u, 0xFF1412A7u, 0xFF3B00A4u,
    0xFF5C007Eu, 0xFF6E0040u, 0xFF6C0600u, 0xFF561D00u,
    0xFF333500u, 0xFF0B4800u, 0xFF005200u, 0xFF004F08u,
    0xFF00404Du, 0xFF000000u, 0xFF000000u, 0xFF000000u,

    0xFFADADADu, 0xFF155FD9u, 0xFF4240FFu, 0xFF7527FEu,
    0xFFA01ACCu, 0xFFB71E7Bu, 0xFFB53120u, 0xFF994E00u,
    0xFF6B6D00u, 0xFF388700u, 0xFF0C9300u, 0xFF008F32u,
    0xFF007C8Du, 0xFF000000u, 0xFF000000u, 0xFF000000u,

    0xFFFFFEFFu, 0xFF64B0FFu, 0xFF9290FFu, 0xFFC676FFu,
    0xFFF36AFFu, 0xFFFE6ECCu, 0xFFFE8170u, 0xFFEA9E22u,
    0xFFBCBE00u, 0xFF88D800u, 0xFF5CE430u, 0xFF45E082u,
    0xFF48CDDEu, 0xFF4F4F4Fu, 0xFF000000u, 0xFF000000u,

    0xFFFFFEFFu, 0xFFC0DFFFu, 0xFFD3D2FFu, 0xFFE8C8FFu,
    0xFFFBC2FFu, 0xFFFEC4EAu, 0xFFFECCC5u, 0xFFF7D8A5u,
    0xFFE4E594u, 0xFFCFEF96u, 0xFFBDF4ABu, 0xFFB3F3CCu,
    0xFFB5EBF2u, 0xFFB8B8B8u, 0xFF000000u, 0xFF000000u,
};

static int has_ext_ci(const char *name, const char *ext)
{
    if (!name || !ext) return 0;
    size_t nl = strlen(name);
    size_t el = strlen(ext);
    if (nl < el) return 0;
    const char *p = name + (nl - el);
    for (size_t i = 0; i < el; i++) {
        char a = p[i];
        char b = ext[i];
        if (a >= 'A' && a <= 'Z') a = (char)(a + ('a' - 'A'));
        if (b >= 'A' && b <= 'Z') b = (char)(b + ('a' - 'A'));
        if (a != b) return 0;
    }
    return 1;
}

static void trim_copy(char *dst, const u8 *src, u32 n)
{
    u32 i;
    for (i = 0; i < n; i++) {
        u8 c = src[i];
        dst[i] = (c >= 32 && c < 127) ? (char)c : ' ';
    }
    dst[n] = 0;
    while (n > 0 && dst[n - 1] == ' ') {
        dst[--n] = 0;
    }
}

int sega_parse_header(const u8 *data, u32 len, struct sega_rom_info *out)
{
    if (!data || !out) return 0;
    memset(out, 0, sizeof(*out));
    out->size_bytes = len;

    /* Standard flat Mega Drive / Genesis ROM has "SEGA" at 0x100 */
    if (len >= 0x200 &&
        data[0x100] == 'S' && data[0x101] == 'E' &&
        data[0x102] == 'G' && data[0x103] == 'A') {
        out->valid = 1;
        trim_copy(out->console, data + 0x100, 16);
        trim_copy(out->title, data + 0x150, 48);
        if (!out->title[0])
            trim_copy(out->title, data + 0x120, 48);
        trim_copy(out->region, data + 0x1F0, 16);
        out->rom_start = ((u32)data[0x1A0] << 24) | ((u32)data[0x1A1] << 16) |
                         ((u32)data[0x1A2] << 8)  | (u32)data[0x1A3];
        out->rom_end   = ((u32)data[0x1A4] << 24) | ((u32)data[0x1A5] << 16) |
                         ((u32)data[0x1A6] << 8)  | (u32)data[0x1A7];
        return 1;
    }

    /* Super Magic Drive (.SMD) interleaved format: 512-byte header with 0xAA 0xBB at +8 */
    if (len >= 512 + 16384 && data[8] == 0xAA && data[9] == 0xBB) {
        out->valid = 1;
        memcpy(out->console, "SEGA SMD (Inter)", 17);
        memcpy(out->title, "Mega Drive / Genesis SMD ROM", 29);
        memcpy(out->region, "AUTO", 5);
        out->rom_start = 0;
        out->rom_end = len - 512;
        return 1;
    }
    return 0;
}

enum rom_kind rom_detect_kind(const u8 *data, u32 len, const char *filename)
{
    if (data && len >= 16 &&
        data[0] == 'N' && data[1] == 'E' && data[2] == 'S' && data[3] == 0x1A) {
        return ROM_KIND_NES;
    }
    struct sega_rom_info sinfo;
    if (data && sega_parse_header(data, len, &sinfo)) {
        return ROM_KIND_SEGA_GENESIS;
    }
    if (filename) {
        if (has_ext_ci(filename, ".nes")) return ROM_KIND_NES;
        if (has_ext_ci(filename, ".smd") || has_ext_ci(filename, ".md") ||
            has_ext_ci(filename, ".gen")) {
            return ROM_KIND_SEGA_GENESIS;
        }
        if (has_ext_ci(filename, ".ch8") || has_ext_ci(filename, ".c8")) {
            return ROM_KIND_CHIP8;
        }
    }
    if (data && len > 0 && len <= 3584) {
        return ROM_KIND_CHIP8;
    }
    return ROM_KIND_UNKNOWN;
}

/* ---------------- PPU Memory & Register Helpers ---------------- */

static u16 ppu_nt_index(const struct nes_sys *nes, u16 addr)
{
    u16 a = (u16)(addr & 0x0FFFu);
    if (nes->mirror_vert) {
        /* Vertical mirroring: $2000/$2800 -> 0..1023, $2400/$2C00 -> 1024..2047 */
        return (u16)(a & 0x07FFu);
    }
    /* Horizontal mirroring: $2000/$2400 -> 0..1023, $2800/$2C00 -> 1024..2047 */
    return (u16)(((a & 0x0800u) >> 1) | (a & 0x03FFu));
}

static u8 ppu_pal_index(u16 addr)
{
    u8 idx = (u8)(addr & 0x1Fu);
    if (idx == 0x10 || idx == 0x14 || idx == 0x18 || idx == 0x1C)
        idx = (u8)(idx - 0x10);
    return idx;
}

static u8 ppu_read_mem(const struct nes_sys *nes, u16 addr)
{
    addr &= 0x3FFFu;
    if (addr < 0x2000u) {
        if (nes->chr_banks == 0) {
            return nes->chr_ram[addr];
        }
        u32 off = ((u32)nes->chr_bank * 8192u + addr) % nes->chr_size;
        return nes->chr[off];
    }
    if (addr < 0x3F00u) {
        return nes->vram[ppu_nt_index(nes, addr)];
    }
    return nes->pal[ppu_pal_index(addr)];
}

static void ppu_write_mem(struct nes_sys *nes, u16 addr, u8 val)
{
    addr &= 0x3FFFu;
    if (addr < 0x2000u) {
        if (nes->chr_banks == 0) {
            nes->chr_ram[addr] = val;
        }
        return;
    }
    if (addr < 0x3F00u) {
        nes->vram[ppu_nt_index(nes, addr)] = val;
        return;
    }
    nes->pal[ppu_pal_index(addr)] = (u8)(val & 0x3Fu);
}

/* ---------------- CPU Memory Bus ---------------- */

static u8 cpu_read(struct nes_sys *nes, u16 addr)
{
    if (addr < 0x2000u) {
        return nes->ram[addr & 0x07FFu];
    }
    if (addr < 0x4000u) {
        u16 reg = (u16)(0x2000u + (addr & 7u));
        switch (reg) {
        case 0x2002u: {
            u8 st = nes->ppustatus;
            nes->ppustatus &= (u8)~0x80u; /* Clear VBlank flag on read */
            nes->ppu_latch = 0;
            return st;
        }
        case 0x2004u:
            return nes->oam[nes->oamaddr];
        case 0x2007u: {
            u16 a = (u16)(nes->ppu_addr & 0x3FFFu);
            u8 ret;
            if (a >= 0x3F00u) {
                ret = ppu_read_mem(nes, a);
                nes->ppu_read_buf = ppu_read_mem(nes, (u16)(a - 0x1000u));
            } else {
                ret = nes->ppu_read_buf;
                nes->ppu_read_buf = ppu_read_mem(nes, a);
            }
            nes->ppu_addr = (u16)(nes->ppu_addr + ((nes->ppuctrl & 0x04u) ? 32u : 1u));
            return ret;
        }
        default:
            return 0;
        }
    }
    if (addr == 0x4016u) {
        u8 bit = (u8)(nes->pad1_shift & 1u);
        if (!nes->pad_strobe) {
            nes->pad1_shift = (u8)((nes->pad1_shift >> 1) | 0x80u);
        }
        return (u8)(0x40u | bit);
    }
    if (addr == 0x4017u) {
        return 0x40u;
    }
    if (addr >= 0x6000u && addr < 0x8000u) {
        return nes->sram[addr - 0x6000u];
    }
    if (addr >= 0x8000u && nes->prg && nes->prg_size > 0) {
        if (nes->mapper == 2) {
            /* UxROM: $8000-$BFFF switchable 16K, $C000-$FFFF fixed last 16K */
            u32 bank = (addr < 0xC000u)
                           ? (u32)(nes->prg_bank_lo % nes->prg_banks)
                           : (u32)(nes->prg_banks - 1u);
            return nes->prg[bank * 16384u + (u32)(addr & 0x3FFFu)];
        }
        /* Mapper 0 (NROM) & Mapper 3 (CNROM) */
        u32 off = (u32)(addr - 0x8000u);
        if (nes->prg_size <= 16384u)
            off &= 0x3FFFu;
        else
            off %= nes->prg_size;
        return nes->prg[off];
    }
    return 0;
}

static void cpu_write(struct nes_sys *nes, u16 addr, u8 val)
{
    if (addr < 0x2000u) {
        nes->ram[addr & 0x07FFu] = val;
        return;
    }
    if (addr < 0x4000u) {
        u16 reg = (u16)(0x2000u + (addr & 7u));
        switch (reg) {
        case 0x2000u:
            nes->ppuctrl = val;
            break;
        case 0x2001u:
            nes->ppumask = val;
            break;
        case 0x2003u:
            nes->oamaddr = val;
            break;
        case 0x2004u:
            nes->oam[nes->oamaddr++] = val;
            break;
        case 0x2005u:
            if (nes->ppu_latch == 0) {
                nes->scroll_x = val;
                nes->ppu_latch = 1;
            } else {
                nes->scroll_y = val;
                nes->ppu_latch = 0;
            }
            break;
        case 0x2006u:
            if (nes->ppu_latch == 0) {
                nes->ppu_addr = (u16)((nes->ppu_addr & 0x00FFu) | ((u16)(val & 0x3Fu) << 8));
                nes->ppu_latch = 1;
            } else {
                nes->ppu_addr = (u16)((nes->ppu_addr & 0xFF00u) | val);
                nes->ppu_latch = 0;
            }
            break;
        case 0x2007u:
            ppu_write_mem(nes, nes->ppu_addr, val);
            nes->ppu_addr = (u16)(nes->ppu_addr + ((nes->ppuctrl & 0x04u) ? 32u : 1u));
            break;
        default:
            break;
        }
        return;
    }
    if (addr == 0x4002u) {
        nes->apu_p1_lo = val;
        return;
    }
    if (addr == 0x4003u) {
        nes->apu_p1_hi = (u8)(val & 0x07u);
        u32 timer = (u32)nes->apu_p1_lo | ((u32)nes->apu_p1_hi << 8);
        if (timer >= 8u && timer < 2048u) {
            u32 hz = 111860u / (timer + 1u);
            if (hz < 120u) hz = 120u;
            if (hz > 2400u) hz = 2400u;
            nes->apu_beep_hz = (u16)hz;
            nes->apu_beep_pending = 1;
        }
        return;
    }
    if (addr == 0x4014u) {
        /* OAM DMA: copy 256 bytes from CPU page (val << 8) to PPU OAM */
        u16 base = (u16)((u16)val << 8);
        for (u16 i = 0; i < 256u; i++) {
            nes->oam[(u8)(nes->oamaddr + i)] = cpu_read(nes, (u16)(base + i));
        }
        nes->cycles += 513u;
        return;
    }
    if (addr == 0x4016u) {
        nes->pad_strobe = (u8)(val & 1u);
        if (nes->pad_strobe) {
            nes->pad1_shift = nes->pad1_state;
        }
        return;
    }
    if (addr >= 0x6000u && addr < 0x8000u) {
        nes->sram[addr - 0x6000u] = val;
        return;
    }
    if (addr >= 0x8000u) {
        if (nes->mapper == 2 && nes->prg_banks > 0) {
            nes->prg_bank_lo = (u8)(val % nes->prg_banks);
        } else if (nes->mapper == 3 && nes->chr_banks > 0) {
            nes->chr_bank = (u8)(val % nes->chr_banks);
        }
    }
}

static u16 cpu_read16(struct nes_sys *nes, u16 addr)
{
    u16 lo = cpu_read(nes, addr);
    u16 hi = cpu_read(nes, (u16)(addr + 1u));
    return (u16)(lo | (hi << 8));
}

/* ---------------- 6502 Stack & Flag Helpers ---------------- */

static void push(struct nes_sys *nes, u8 v)
{
    cpu_write(nes, (u16)(0x0100u | nes->sp), v);
    nes->sp--;
}

static u8 pop(struct nes_sys *nes)
{
    nes->sp++;
    return cpu_read(nes, (u16)(0x0100u | nes->sp));
}

static void set_zn(struct nes_sys *nes, u8 v)
{
    if (v == 0) nes->p |= F_Z; else nes->p &= (u8)~F_Z;
    if (v & 0x80u) nes->p |= F_N; else nes->p &= (u8)~F_N;
}

static void do_adc(struct nes_sys *nes, u8 v)
{
    u16 sum = (u16)nes->a + (u16)v + (u16)((nes->p & F_C) ? 1u : 0u);
    if (sum > 0xFFu) nes->p |= F_C; else nes->p &= (u8)~F_C;
    if ((~(nes->a ^ v) & (nes->a ^ (u8)sum) & 0x80u) != 0)
        nes->p |= F_V;
    else
        nes->p &= (u8)~F_V;
    nes->a = (u8)sum;
    set_zn(nes, nes->a);
}

static void do_cmp(struct nes_sys *nes, u8 reg, u8 v)
{
    u16 diff = (u16)reg - (u16)v;
    if (reg >= v) nes->p |= F_C; else nes->p &= (u8)~F_C;
    set_zn(nes, (u8)diff);
}

static void do_branch(struct nes_sys *nes, int cond)
{
    s8 off = (s8)cpu_read(nes, nes->pc++);
    if (cond) {
        nes->pc = (u16)(nes->pc + (s16)off);
        nes->cycles += 1u;
    }
}

/* Addressing mode fetch helpers */
static u16 am_zp(struct nes_sys *nes)  { return cpu_read(nes, nes->pc++); }
static u16 am_zpx(struct nes_sys *nes) { return (u8)(cpu_read(nes, nes->pc++) + nes->x); }
static u16 am_zpy(struct nes_sys *nes) { return (u8)(cpu_read(nes, nes->pc++) + nes->y); }
static u16 am_abs(struct nes_sys *nes) { u16 a = cpu_read16(nes, nes->pc); nes->pc += 2u; return a; }
static u16 am_abx(struct nes_sys *nes) { u16 a = cpu_read16(nes, nes->pc); nes->pc += 2u; return (u16)(a + nes->x); }
static u16 am_aby(struct nes_sys *nes) { u16 a = cpu_read16(nes, nes->pc); nes->pc += 2u; return (u16)(a + nes->y); }
static u16 am_izx(struct nes_sys *nes)
{
    u8 p = (u8)(cpu_read(nes, nes->pc++) + nes->x);
    u16 lo = cpu_read(nes, p);
    u16 hi = cpu_read(nes, (u8)(p + 1u));
    return (u16)(lo | (hi << 8));
}
static u16 am_izy(struct nes_sys *nes)
{
    u8 p = cpu_read(nes, nes->pc++);
    u16 lo = cpu_read(nes, p);
    u16 hi = cpu_read(nes, (u8)(p + 1u));
    return (u16)((lo | (hi << 8)) + nes->y);
}

static void nes_trigger_nmi(struct nes_sys *nes)
{
    push(nes, (u8)(nes->pc >> 8));
    push(nes, (u8)(nes->pc & 0xFFu));
    push(nes, (u8)((nes->p & ~F_B) | F_U));
    nes->p |= F_I;
    nes->pc = cpu_read16(nes, 0xFFFAu);
    nes->cycles += 7u;
}

/* ---------------- 6502 Instruction Step ---------------- */

u32 nes_step_cpu(struct nes_sys *nes)
{
    if (!nes || !nes->loaded) return 0;
    u32 start_cyc = nes->cycles;
    u8 op = cpu_read(nes, nes->pc++);
    u16 addr;
    u8 v;

    switch (op) {
    /* LDA */
    case 0xA9: nes->a = cpu_read(nes, nes->pc++); set_zn(nes, nes->a); nes->cycles += 2; break;
    case 0xA5: nes->a = cpu_read(nes, am_zp(nes)); set_zn(nes, nes->a); nes->cycles += 3; break;
    case 0xB5: nes->a = cpu_read(nes, am_zpx(nes)); set_zn(nes, nes->a); nes->cycles += 4; break;
    case 0xAD: nes->a = cpu_read(nes, am_abs(nes)); set_zn(nes, nes->a); nes->cycles += 4; break;
    case 0xBD: nes->a = cpu_read(nes, am_abx(nes)); set_zn(nes, nes->a); nes->cycles += 4; break;
    case 0xB9: nes->a = cpu_read(nes, am_aby(nes)); set_zn(nes, nes->a); nes->cycles += 4; break;
    case 0xA1: nes->a = cpu_read(nes, am_izx(nes)); set_zn(nes, nes->a); nes->cycles += 6; break;
    case 0xB1: nes->a = cpu_read(nes, am_izy(nes)); set_zn(nes, nes->a); nes->cycles += 5; break;

    /* LDX */
    case 0xA2: nes->x = cpu_read(nes, nes->pc++); set_zn(nes, nes->x); nes->cycles += 2; break;
    case 0xA6: nes->x = cpu_read(nes, am_zp(nes)); set_zn(nes, nes->x); nes->cycles += 3; break;
    case 0xB6: nes->x = cpu_read(nes, am_zpy(nes)); set_zn(nes, nes->x); nes->cycles += 4; break;
    case 0xAE: nes->x = cpu_read(nes, am_abs(nes)); set_zn(nes, nes->x); nes->cycles += 4; break;
    case 0xBE: nes->x = cpu_read(nes, am_aby(nes)); set_zn(nes, nes->x); nes->cycles += 4; break;

    /* LDY */
    case 0xA0: nes->y = cpu_read(nes, nes->pc++); set_zn(nes, nes->y); nes->cycles += 2; break;
    case 0xA4: nes->y = cpu_read(nes, am_zp(nes)); set_zn(nes, nes->y); nes->cycles += 3; break;
    case 0xB4: nes->y = cpu_read(nes, am_zpx(nes)); set_zn(nes, nes->y); nes->cycles += 4; break;
    case 0xAC: nes->y = cpu_read(nes, am_abs(nes)); set_zn(nes, nes->y); nes->cycles += 4; break;
    case 0xBC: nes->y = cpu_read(nes, am_abx(nes)); set_zn(nes, nes->y); nes->cycles += 4; break;

    /* STA */
    case 0x85: cpu_write(nes, am_zp(nes), nes->a); nes->cycles += 3; break;
    case 0x95: cpu_write(nes, am_zpx(nes), nes->a); nes->cycles += 4; break;
    case 0x8D: cpu_write(nes, am_abs(nes), nes->a); nes->cycles += 4; break;
    case 0x9D: cpu_write(nes, am_abx(nes), nes->a); nes->cycles += 5; break;
    case 0x99: cpu_write(nes, am_aby(nes), nes->a); nes->cycles += 5; break;
    case 0x81: cpu_write(nes, am_izx(nes), nes->a); nes->cycles += 6; break;
    case 0x91: cpu_write(nes, am_izy(nes), nes->a); nes->cycles += 6; break;

    /* STX */
    case 0x86: cpu_write(nes, am_zp(nes), nes->x); nes->cycles += 3; break;
    case 0x96: cpu_write(nes, am_zpy(nes), nes->x); nes->cycles += 4; break;
    case 0x8E: cpu_write(nes, am_abs(nes), nes->x); nes->cycles += 4; break;

    /* STY */
    case 0x84: cpu_write(nes, am_zp(nes), nes->y); nes->cycles += 3; break;
    case 0x94: cpu_write(nes, am_zpx(nes), nes->y); nes->cycles += 4; break;
    case 0x8C: cpu_write(nes, am_abs(nes), nes->y); nes->cycles += 4; break;

    /* Register Transfers */
    case 0xAA: nes->x = nes->a; set_zn(nes, nes->x); nes->cycles += 2; break;
    case 0xA8: nes->y = nes->a; set_zn(nes, nes->y); nes->cycles += 2; break;
    case 0xBA: nes->x = nes->sp; set_zn(nes, nes->x); nes->cycles += 2; break;
    case 0x8A: nes->a = nes->x; set_zn(nes, nes->a); nes->cycles += 2; break;
    case 0x9A: nes->sp = nes->x; nes->cycles += 2; break;
    case 0x98: nes->a = nes->y; set_zn(nes, nes->a); nes->cycles += 2; break;

    /* Stack */
    case 0x48: push(nes, nes->a); nes->cycles += 3; break;
    case 0x08: push(nes, (u8)(nes->p | F_B | F_U)); nes->cycles += 3; break;
    case 0x68: nes->a = pop(nes); set_zn(nes, nes->a); nes->cycles += 4; break;
    case 0x28: nes->p = (u8)((pop(nes) & ~F_B) | F_U); nes->cycles += 4; break;

    /* AND */
    case 0x29: nes->a &= cpu_read(nes, nes->pc++); set_zn(nes, nes->a); nes->cycles += 2; break;
    case 0x25: nes->a &= cpu_read(nes, am_zp(nes)); set_zn(nes, nes->a); nes->cycles += 3; break;
    case 0x35: nes->a &= cpu_read(nes, am_zpx(nes)); set_zn(nes, nes->a); nes->cycles += 4; break;
    case 0x2D: nes->a &= cpu_read(nes, am_abs(nes)); set_zn(nes, nes->a); nes->cycles += 4; break;
    case 0x3D: nes->a &= cpu_read(nes, am_abx(nes)); set_zn(nes, nes->a); nes->cycles += 4; break;
    case 0x39: nes->a &= cpu_read(nes, am_aby(nes)); set_zn(nes, nes->a); nes->cycles += 4; break;
    case 0x21: nes->a &= cpu_read(nes, am_izx(nes)); set_zn(nes, nes->a); nes->cycles += 6; break;
    case 0x31: nes->a &= cpu_read(nes, am_izy(nes)); set_zn(nes, nes->a); nes->cycles += 5; break;

    /* ORA */
    case 0x09: nes->a |= cpu_read(nes, nes->pc++); set_zn(nes, nes->a); nes->cycles += 2; break;
    case 0x05: nes->a |= cpu_read(nes, am_zp(nes)); set_zn(nes, nes->a); nes->cycles += 3; break;
    case 0x15: nes->a |= cpu_read(nes, am_zpx(nes)); set_zn(nes, nes->a); nes->cycles += 4; break;
    case 0x0D: nes->a |= cpu_read(nes, am_abs(nes)); set_zn(nes, nes->a); nes->cycles += 4; break;
    case 0x1D: nes->a |= cpu_read(nes, am_abx(nes)); set_zn(nes, nes->a); nes->cycles += 4; break;
    case 0x19: nes->a |= cpu_read(nes, am_aby(nes)); set_zn(nes, nes->a); nes->cycles += 4; break;
    case 0x01: nes->a |= cpu_read(nes, am_izx(nes)); set_zn(nes, nes->a); nes->cycles += 6; break;
    case 0x11: nes->a |= cpu_read(nes, am_izy(nes)); set_zn(nes, nes->a); nes->cycles += 5; break;

    /* EOR */
    case 0x49: nes->a ^= cpu_read(nes, nes->pc++); set_zn(nes, nes->a); nes->cycles += 2; break;
    case 0x45: nes->a ^= cpu_read(nes, am_zp(nes)); set_zn(nes, nes->a); nes->cycles += 3; break;
    case 0x55: nes->a ^= cpu_read(nes, am_zpx(nes)); set_zn(nes, nes->a); nes->cycles += 4; break;
    case 0x4D: nes->a ^= cpu_read(nes, am_abs(nes)); set_zn(nes, nes->a); nes->cycles += 4; break;
    case 0x5D: nes->a ^= cpu_read(nes, am_abx(nes)); set_zn(nes, nes->a); nes->cycles += 4; break;
    case 0x59: nes->a ^= cpu_read(nes, am_aby(nes)); set_zn(nes, nes->a); nes->cycles += 4; break;
    case 0x41: nes->a ^= cpu_read(nes, am_izx(nes)); set_zn(nes, nes->a); nes->cycles += 6; break;
    case 0x51: nes->a ^= cpu_read(nes, am_izy(nes)); set_zn(nes, nes->a); nes->cycles += 5; break;

    /* BIT */
    case 0x24: case 0x2C:
        addr = (op == 0x24) ? am_zp(nes) : am_abs(nes);
        v = cpu_read(nes, addr);
        if ((nes->a & v) == 0) nes->p |= F_Z; else nes->p &= (u8)~F_Z;
        nes->p = (u8)((nes->p & ~(F_N | F_V)) | (v & (F_N | F_V)));
        nes->cycles += (op == 0x24) ? 3u : 4u;
        break;

    /* ADC */
    case 0x69: do_adc(nes, cpu_read(nes, nes->pc++)); nes->cycles += 2; break;
    case 0x65: do_adc(nes, cpu_read(nes, am_zp(nes))); nes->cycles += 3; break;
    case 0x75: do_adc(nes, cpu_read(nes, am_zpx(nes))); nes->cycles += 4; break;
    case 0x6D: do_adc(nes, cpu_read(nes, am_abs(nes))); nes->cycles += 4; break;
    case 0x7D: do_adc(nes, cpu_read(nes, am_abx(nes))); nes->cycles += 4; break;
    case 0x79: do_adc(nes, cpu_read(nes, am_aby(nes))); nes->cycles += 4; break;
    case 0x61: do_adc(nes, cpu_read(nes, am_izx(nes))); nes->cycles += 6; break;
    case 0x71: do_adc(nes, cpu_read(nes, am_izy(nes))); nes->cycles += 5; break;

    /* SBC */
    case 0xE9: do_adc(nes, (u8)~cpu_read(nes, nes->pc++)); nes->cycles += 2; break;
    case 0xE5: do_adc(nes, (u8)~cpu_read(nes, am_zp(nes))); nes->cycles += 3; break;
    case 0xF5: do_adc(nes, (u8)~cpu_read(nes, am_zpx(nes))); nes->cycles += 4; break;
    case 0xED: do_adc(nes, (u8)~cpu_read(nes, am_abs(nes))); nes->cycles += 4; break;
    case 0xFD: do_adc(nes, (u8)~cpu_read(nes, am_abx(nes))); nes->cycles += 4; break;
    case 0xF9: do_adc(nes, (u8)~cpu_read(nes, am_aby(nes))); nes->cycles += 4; break;
    case 0xE1: do_adc(nes, (u8)~cpu_read(nes, am_izx(nes))); nes->cycles += 6; break;
    case 0xF1: do_adc(nes, (u8)~cpu_read(nes, am_izy(nes))); nes->cycles += 5; break;

    /* CMP */
    case 0xC9: do_cmp(nes, nes->a, cpu_read(nes, nes->pc++)); nes->cycles += 2; break;
    case 0xC5: do_cmp(nes, nes->a, cpu_read(nes, am_zp(nes))); nes->cycles += 3; break;
    case 0xD5: do_cmp(nes, nes->a, cpu_read(nes, am_zpx(nes))); nes->cycles += 4; break;
    case 0xCD: do_cmp(nes, nes->a, cpu_read(nes, am_abs(nes))); nes->cycles += 4; break;
    case 0xDD: do_cmp(nes, nes->a, cpu_read(nes, am_abx(nes))); nes->cycles += 4; break;
    case 0xD9: do_cmp(nes, nes->a, cpu_read(nes, am_aby(nes))); nes->cycles += 4; break;
    case 0xC1: do_cmp(nes, nes->a, cpu_read(nes, am_izx(nes))); nes->cycles += 6; break;
    case 0xD1: do_cmp(nes, nes->a, cpu_read(nes, am_izy(nes))); nes->cycles += 5; break;

    /* CPX / CPY */
    case 0xE0: do_cmp(nes, nes->x, cpu_read(nes, nes->pc++)); nes->cycles += 2; break;
    case 0xE4: do_cmp(nes, nes->x, cpu_read(nes, am_zp(nes))); nes->cycles += 3; break;
    case 0xEC: do_cmp(nes, nes->x, cpu_read(nes, am_abs(nes))); nes->cycles += 4; break;
    case 0xC0: do_cmp(nes, nes->y, cpu_read(nes, nes->pc++)); nes->cycles += 2; break;
    case 0xC4: do_cmp(nes, nes->y, cpu_read(nes, am_zp(nes))); nes->cycles += 3; break;
    case 0xCC: do_cmp(nes, nes->y, cpu_read(nes, am_abs(nes))); nes->cycles += 4; break;

    /* INC / DEC / INX / DEX / INY / DEY */
    case 0xE6: addr = am_zp(nes); v = (u8)(cpu_read(nes, addr) + 1u); cpu_write(nes, addr, v); set_zn(nes, v); nes->cycles += 5; break;
    case 0xF6: addr = am_zpx(nes); v = (u8)(cpu_read(nes, addr) + 1u); cpu_write(nes, addr, v); set_zn(nes, v); nes->cycles += 6; break;
    case 0xEE: addr = am_abs(nes); v = (u8)(cpu_read(nes, addr) + 1u); cpu_write(nes, addr, v); set_zn(nes, v); nes->cycles += 6; break;
    case 0xFE: addr = am_abx(nes); v = (u8)(cpu_read(nes, addr) + 1u); cpu_write(nes, addr, v); set_zn(nes, v); nes->cycles += 7; break;

    case 0xC6: addr = am_zp(nes); v = (u8)(cpu_read(nes, addr) - 1u); cpu_write(nes, addr, v); set_zn(nes, v); nes->cycles += 5; break;
    case 0xD6: addr = am_zpx(nes); v = (u8)(cpu_read(nes, addr) - 1u); cpu_write(nes, addr, v); set_zn(nes, v); nes->cycles += 6; break;
    case 0xCE: addr = am_abs(nes); v = (u8)(cpu_read(nes, addr) - 1u); cpu_write(nes, addr, v); set_zn(nes, v); nes->cycles += 6; break;
    case 0xDE: addr = am_abx(nes); v = (u8)(cpu_read(nes, addr) - 1u); cpu_write(nes, addr, v); set_zn(nes, v); nes->cycles += 7; break;

    case 0xE8: nes->x++; set_zn(nes, nes->x); nes->cycles += 2; break;
    case 0xCA: nes->x--; set_zn(nes, nes->x); nes->cycles += 2; break;
    case 0xC8: nes->y++; set_zn(nes, nes->y); nes->cycles += 2; break;
    case 0x88: nes->y--; set_zn(nes, nes->y); nes->cycles += 2; break;

    /* ASL */
    case 0x0A:
        if (nes->a & 0x80u) nes->p |= F_C; else nes->p &= (u8)~F_C;
        nes->a <<= 1; set_zn(nes, nes->a); nes->cycles += 2;
        break;
    case 0x06: case 0x16: case 0x0E: case 0x1E:
        addr = (op == 0x06) ? am_zp(nes) : (op == 0x16) ? am_zpx(nes) :
               (op == 0x0E) ? am_abs(nes) : am_abx(nes);
        v = cpu_read(nes, addr);
        if (v & 0x80u) nes->p |= F_C; else nes->p &= (u8)~F_C;
        v <<= 1; cpu_write(nes, addr, v); set_zn(nes, v);
        nes->cycles += (op == 0x06) ? 5u : (op == 0x1E) ? 7u : 6u;
        break;

    /* LSR */
    case 0x4A:
        if (nes->a & 1u) nes->p |= F_C; else nes->p &= (u8)~F_C;
        nes->a >>= 1; set_zn(nes, nes->a); nes->cycles += 2;
        break;
    case 0x46: case 0x56: case 0x4E: case 0x5E:
        addr = (op == 0x46) ? am_zp(nes) : (op == 0x56) ? am_zpx(nes) :
               (op == 0x4E) ? am_abs(nes) : am_abx(nes);
        v = cpu_read(nes, addr);
        if (v & 1u) nes->p |= F_C; else nes->p &= (u8)~F_C;
        v >>= 1; cpu_write(nes, addr, v); set_zn(nes, v);
        nes->cycles += (op == 0x46) ? 5u : (op == 0x5E) ? 7u : 6u;
        break;

    /* ROL */
    case 0x2A: {
        u8 c = (nes->p & F_C) ? 1u : 0u;
        if (nes->a & 0x80u) nes->p |= F_C; else nes->p &= (u8)~F_C;
        nes->a = (u8)((nes->a << 1) | c); set_zn(nes, nes->a); nes->cycles += 2;
        break;
    }
    case 0x26: case 0x36: case 0x2E: case 0x3E: {
        u8 c = (nes->p & F_C) ? 1u : 0u;
        addr = (op == 0x26) ? am_zp(nes) : (op == 0x36) ? am_zpx(nes) :
               (op == 0x2E) ? am_abs(nes) : am_abx(nes);
        v = cpu_read(nes, addr);
        if (v & 0x80u) nes->p |= F_C; else nes->p &= (u8)~F_C;
        v = (u8)((v << 1) | c); cpu_write(nes, addr, v); set_zn(nes, v);
        nes->cycles += (op == 0x26) ? 5u : (op == 0x3E) ? 7u : 6u;
        break;
    }

    /* ROR */
    case 0x6A: {
        u8 c = (nes->p & F_C) ? 0x80u : 0u;
        if (nes->a & 1u) nes->p |= F_C; else nes->p &= (u8)~F_C;
        nes->a = (u8)((nes->a >> 1) | c); set_zn(nes, nes->a); nes->cycles += 2;
        break;
    }
    case 0x66: case 0x76: case 0x6E: case 0x7E: {
        u8 c = (nes->p & F_C) ? 0x80u : 0u;
        addr = (op == 0x66) ? am_zp(nes) : (op == 0x76) ? am_zpx(nes) :
               (op == 0x6E) ? am_abs(nes) : am_abx(nes);
        v = cpu_read(nes, addr);
        if (v & 1u) nes->p |= F_C; else nes->p &= (u8)~F_C;
        v = (u8)((v >> 1) | c); cpu_write(nes, addr, v); set_zn(nes, v);
        nes->cycles += (op == 0x66) ? 5u : (op == 0x7E) ? 7u : 6u;
        break;
    }

    /* Branches */
    case 0x10: do_branch(nes, !(nes->p & F_N)); nes->cycles += 2; break; /* BPL */
    case 0x30: do_branch(nes,  (nes->p & F_N)); nes->cycles += 2; break; /* BMI */
    case 0x50: do_branch(nes, !(nes->p & F_V)); nes->cycles += 2; break; /* BVC */
    case 0x70: do_branch(nes,  (nes->p & F_V)); nes->cycles += 2; break; /* BVS */
    case 0x90: do_branch(nes, !(nes->p & F_C)); nes->cycles += 2; break; /* BCC */
    case 0xB0: do_branch(nes,  (nes->p & F_C)); nes->cycles += 2; break; /* BCS */
    case 0xD0: do_branch(nes, !(nes->p & F_Z)); nes->cycles += 2; break; /* BNE */
    case 0xF0: do_branch(nes,  (nes->p & F_Z)); nes->cycles += 2; break; /* BEQ */

    /* Jumps & Subroutines */
    case 0x4C: nes->pc = cpu_read16(nes, nes->pc); nes->cycles += 3; break; /* JMP abs */
    case 0x6C: { /* JMP (ind) with 6502 page-wrap quirk */
        u16 ptr = cpu_read16(nes, nes->pc);
        u16 lo = cpu_read(nes, ptr);
        u16 hi = cpu_read(nes, (u16)((ptr & 0xFF00u) | ((ptr + 1u) & 0x00FFu)));
        nes->pc = (u16)(lo | (hi << 8));
        nes->cycles += 5;
        break;
    }
    case 0x20: { /* JSR */
        u16 dst = cpu_read16(nes, nes->pc);
        u16 ret = (u16)(nes->pc + 1u);
        push(nes, (u8)(ret >> 8));
        push(nes, (u8)(ret & 0xFFu));
        nes->pc = dst;
        nes->cycles += 6;
        break;
    }
    case 0x60: { /* RTS */
        u16 lo = pop(nes);
        u16 hi = pop(nes);
        nes->pc = (u16)(((hi << 8) | lo) + 1u);
        nes->cycles += 6;
        break;
    }
    case 0x40: { /* RTI */
        nes->p = (u8)((pop(nes) & ~F_B) | F_U);
        u16 lo = pop(nes);
        u16 hi = pop(nes);
        nes->pc = (u16)((hi << 8) | lo);
        nes->cycles += 6;
        break;
    }
    case 0x00: { /* BRK */
        nes->pc++;
        push(nes, (u8)(nes->pc >> 8));
        push(nes, (u8)(nes->pc & 0xFFu));
        push(nes, (u8)(nes->p | F_B | F_U));
        nes->p |= F_I;
        nes->pc = cpu_read16(nes, 0xFFFEu);
        nes->cycles += 7;
        break;
    }

    /* Status Flags */
    case 0x18: nes->p &= (u8)~F_C; nes->cycles += 2; break; /* CLC */
    case 0x38: nes->p |= F_C; nes->cycles += 2; break;      /* SEC */
    case 0x58: nes->p &= (u8)~F_I; nes->cycles += 2; break; /* CLI */
    case 0x78: nes->p |= F_I; nes->cycles += 2; break;      /* SEI */
    case 0xB8: nes->p &= (u8)~F_V; nes->cycles += 2; break; /* CLV */
    case 0xD8: nes->p &= (u8)~F_D; nes->cycles += 2; break; /* CLD */
    case 0xF8: nes->p |= F_D; nes->cycles += 2; break;      /* SED */

    /* NOP & common unofficial NOPs */
    case 0xEA: case 0x1A: case 0x3A: case 0x5A: case 0x7A: case 0xDA: case 0xFA:
        nes->cycles += 2;
        break;
    default:
        nes->cycles += 2;
        break;
    }

    return nes->cycles - start_cyc;
}

/* ---------------- PPU 256x240 Frame Renderer ---------------- */

void nes_render_frame(struct nes_sys *nes)
{
    if (!nes || !nes->loaded) return;

    u32 bg_col = g_nes_palette[nes->pal[0] & 0x3Fu];
    for (u32 i = 0; i < NES_FB_W * NES_FB_H; i++) {
        nes->fb[i] = bg_col;
    }

    /* 1. Background Nametable Rendering */
    if (nes->ppumask & 0x08u) {
        u16 bg_pat_base = (nes->ppuctrl & 0x10u) ? 0x1000u : 0x0000u;
        u16 base_nt_x = (nes->ppuctrl & 0x01u) ? 256u : 0u;
        u16 base_nt_y = (nes->ppuctrl & 0x02u) ? 240u : 0u;

        for (u32 sy = 0; sy < NES_FB_H; sy++) {
            u32 wy = (sy + (u32)nes->scroll_y + base_nt_y) % 480u;
            u32 nt_y = (wy >= 240u) ? 1u : 0u;
            u32 ty = (wy % 240u) >> 3;
            u32 fy = wy & 7u;

            for (u32 sx = 0; sx < NES_FB_W; sx++) {
                u32 wx = (sx + (u32)nes->scroll_x + base_nt_x) % 512u;
                u32 nt_x = (wx >= 256u) ? 1u : 0u;
                u32 tx = (wx % 256u) >> 3;
                u32 fx = wx & 7u;

                u16 nt_base = (u16)(0x2000u + (nt_y * 2u + nt_x) * 0x0400u);
                u8 tile = ppu_read_mem(nes, (u16)(nt_base + ty * 32u + tx));

                u16 paddr = (u16)(bg_pat_base + (u16)tile * 16u + fy);
                u8 p0 = ppu_read_mem(nes, paddr);
                u8 p1 = ppu_read_mem(nes, (u16)(paddr + 8u));
                u8 bit = (u8)(7u - fx);
                u8 cidx = (u8)(((p0 >> bit) & 1u) | (((p1 >> bit) & 1u) << 1));
                if (cidx == 0) continue;

                /* Attribute table (2 bits per 2x2 tile quadrant) */
                u16 attr_addr = (u16)(nt_base + 0x03C0u + (ty >> 2) * 8u + (tx >> 2));
                u8 attr = ppu_read_mem(nes, attr_addr);
                u8 shift = (u8)(((ty & 2u) ? 4u : 0u) + ((tx & 2u) ? 2u : 0u));
                u8 pal_id = (u8)((attr >> shift) & 3u);
                u8 nes_col = nes->pal[pal_id * 4u + cidx] & 0x3Fu;
                nes->fb[sy * NES_FB_W + sx] = g_nes_palette[nes_col];
            }
        }
    }

    /* 2. OAM Sprites (64 sprites, drawn back-to-front so sprite 0 wins) */
    if (nes->ppumask & 0x10u) {
        int tall = (nes->ppuctrl & 0x20u) ? 1 : 0;
        u16 sp_pat_base = (nes->ppuctrl & 0x08u) ? 0x1000u : 0x0000u;

        for (int i = 63; i >= 0; i--) {
            u8 sy = nes->oam[i * 4 + 0];
            u8 tile = nes->oam[i * 4 + 1];
            u8 attr = nes->oam[i * 4 + 2];
            u8 sx = nes->oam[i * 4 + 3];
            if (sy >= 239u) continue;
            u32 y0 = (u32)sy + 1u;
            u32 h = tall ? 16u : 8u;
            int flip_h = (attr & 0x40u) ? 1 : 0;
            int flip_v = (attr & 0x80u) ? 1 : 0;
            u8 pal_id = (u8)(attr & 3u);

            for (u32 row = 0; row < h; row++) {
                u32 py = y0 + row;
                if (py >= NES_FB_H) break;
                u32 src_row = flip_v ? (h - 1u - row) : row;
                u16 paddr;
                if (tall) {
                    u16 bank = (tile & 1u) ? 0x1000u : 0x0000u;
                    u8 tnum = (u8)((tile & 0xFEu) + (src_row >= 8u ? 1u : 0u));
                    paddr = (u16)(bank + (u16)tnum * 16u + (src_row & 7u));
                } else {
                    paddr = (u16)(sp_pat_base + (u16)tile * 16u + src_row);
                }
                u8 p0 = ppu_read_mem(nes, paddr);
                u8 p1 = ppu_read_mem(nes, (u16)(paddr + 8u));
                for (u32 col = 0; col < 8u; col++) {
                    u32 px = (u32)sx + col;
                    if (px >= NES_FB_W) break;
                    u8 bit = (u8)(flip_h ? col : (7u - col));
                    u8 cidx = (u8)(((p0 >> bit) & 1u) | (((p1 >> bit) & 1u) << 1));
                    if (cidx == 0) continue;
                    u8 nes_col = nes->pal[16u + pal_id * 4u + cidx] & 0x3Fu;
                    nes->fb[py * NES_FB_W + px] = g_nes_palette[nes_col];
                }
            }
        }
    }
}

/* ---------------- Public Lifecycle ---------------- */

int nes_load_rom(struct nes_sys *nes, const u8 *ines_data, u32 len)
{
    if (!nes || !ines_data || len < 16u) return -1;
    if (ines_data[0] != 'N' || ines_data[1] != 'E' ||
        ines_data[2] != 'S' || ines_data[3] != 0x1Au) {
        return -1;
    }

    u8 prg_banks = ines_data[4];
    u8 chr_banks = ines_data[5];
    u8 flags6 = ines_data[6];
    u8 flags7 = ines_data[7];
    u8 mapper = (u8)((flags6 >> 4) | (flags7 & 0xF0u));
    u32 trainer = (flags6 & 0x04u) ? 512u : 0u;
    u32 prg_size = (u32)prg_banks * 16384u;
    u32 chr_size = (u32)chr_banks * 8192u;

    if (prg_banks == 0 || 16u + trainer + prg_size + chr_size > len) {
        return -1;
    }
    if (mapper != 0 && mapper != 2 && mapper != 3) {
        return -2; /* Unsupported mapper */
    }

    memset(nes, 0, sizeof(*nes));
    nes->mapper = mapper;
    nes->mirror_vert = (u8)(flags6 & 1u);
    nes->prg_banks = prg_banks;
    nes->chr_banks = chr_banks;
    nes->prg = ines_data + 16u + trainer;
    nes->prg_size = prg_size;
    nes->chr = (chr_banks > 0) ? (nes->prg + prg_size) : nes->chr_ram;
    nes->chr_size = (chr_banks > 0) ? chr_size : 8192u;
    nes->loaded = 1;

    nes_reset(nes);
    return 0;
}

void nes_reset(struct nes_sys *nes)
{
    if (!nes || !nes->loaded) return;
    nes->a = 0;
    nes->x = 0;
    nes->y = 0;
    nes->sp = 0xFDu;
    nes->p = F_I | F_U;
    nes->pc = cpu_read16(nes, 0xFFFCu);
    nes->cycles = 0;
    nes->frames = 0;
    nes->ppuctrl = 0;
    nes->ppumask = 0;
    nes->ppustatus = 0;
    nes->oamaddr = 0;
    nes->scroll_x = 0;
    nes->scroll_y = 0;
    nes->ppu_latch = 0;
    nes->ppu_addr = 0;
    nes->prg_bank_lo = 0;
    nes->chr_bank = 0;
    nes->apu_beep_pending = 0;
}

void nes_set_buttons(struct nes_sys *nes, u8 buttons)
{
    if (!nes) return;
    nes->pad1_state = buttons;
    if (nes->pad_strobe) {
        nes->pad1_shift = buttons;
    }
}

void nes_run_frame(struct nes_sys *nes)
{
    if (!nes || !nes->loaded) return;

    /* Clear VBlank + Sprite0 hit at start of visible frame */
    nes->ppustatus &= (u8)~(0x80u | 0x40u);

    /* Visible scanlines 0..239 (~27,200 CPU cycles) */
    u32 target = nes->cycles + 27200u;
    while ((s32)(target - nes->cycles) > 0) {
        nes_step_cpu(nes);
    }

    /* Render visible 256x240 frame */
    nes_render_frame(nes);

    /* Enter VBlank (scanline 241): set VBlank flag & fire NMI if enabled */
    nes->ppustatus |= 0x80u;
    if (nes->ppuctrl & 0x80u) {
        nes_trigger_nmi(nes);
    }

    /* VBlank period (~2,580 CPU cycles) */
    u32 vblank_end = nes->cycles + 2580u;
    while ((s32)(vblank_end - nes->cycles) > 0) {
        nes_step_cpu(nes);
    }

    nes->frames++;
}
