/*
 * SurfaceRT_OS - Game Boy (Sharp LR35902 + 160x144 LCD PPU) Emulator Core
 *
 * Portable C99: compiles cleanly for ARM Cortex-A15 and host C unit tests.
 */
#include <srtos/gb.h>
#include <srtos/string.h>

/* LR35902 Flag bits in F */
#define ZF 0x80u
#define NF 0x40u
#define HF 0x20u
#define CF 0x10u

/* Authentic 4-shade LCD palettes (0xAARRGGBB) */
static const u32 g_gb_pals[3][4] = {
    /* Classic Game Boy DMG Olive Green */
    { 0xFF9BBC0Fu, 0xFF8BAC0Fu, 0xFF306230u, 0xFF0F380Fu },
    /* Game Boy Pocket Crisp Grayscale */
    { 0xFFE8F0E8u, 0xFFA0B0A0u, 0xFF506050u, 0xFF141C14u },
    /* Retro Amber OLED */
    { 0xFFFFDF80u, 0xFFE09A20u, 0xFF8C4A08u, 0xFF281204u },
};

static const u8 g_nintendo_logo_head[8] = {
    0xCE, 0xED, 0x66, 0x66, 0xCC, 0x0D, 0x00, 0x0B
};

static int has_gb_ext(const char *fn)
{
    if (!fn) return 0;
    size_t n = strlen(fn);
    if (n >= 3) {
        char c1 = fn[n - 2], c2 = fn[n - 1];
        if (c1 >= 'A' && c1 <= 'Z') c1 = (char)(c1 + 32);
        if (c2 >= 'A' && c2 <= 'Z') c2 = (char)(c2 + 32);
        if (fn[n - 3] == '.' && c1 == 'g' && c2 == 'b') return 1;
    }
    if (n >= 4) {
        char c1 = fn[n - 3], c2 = fn[n - 2], c3 = fn[n - 1];
        if (c1 >= 'A' && c1 <= 'Z') c1 = (char)(c1 + 32);
        if (c2 >= 'A' && c2 <= 'Z') c2 = (char)(c2 + 32);
        if (c3 >= 'A' && c3 <= 'Z') c3 = (char)(c3 + 32);
        if (fn[n - 4] == '.' && c1 == 'g' && c2 == 'b' && c3 == 'c') return 1;
    }
    return 0;
}

int gb_is_rom(const u8 *data, u32 len, const char *filename)
{
    if (data && len >= 0x150u &&
        memcmp(data + 0x104u, g_nintendo_logo_head, sizeof(g_nintendo_logo_head)) == 0) {
        return 1;
    }
    if (filename && has_gb_ext(filename)) {
        return 1;
    }
    return 0;
}

/* ---------------- Memory Bus ---------------- */

static u8 gb_read_joypad(const struct gb_sys *gb)
{
    u8 sel = gb->io[0x00] & 0x30u;
    u8 out = (u8)(0xC0u | sel | 0x0Fu);
    if (!(sel & 0x10u)) { /* Direction keys selected (active low) */
        if (gb->joypad & GB_BTN_RIGHT) out &= (u8)~0x01u;
        if (gb->joypad & GB_BTN_LEFT)  out &= (u8)~0x02u;
        if (gb->joypad & GB_BTN_UP)    out &= (u8)~0x04u;
        if (gb->joypad & GB_BTN_DOWN)  out &= (u8)~0x08u;
    }
    if (!(sel & 0x20u)) { /* Action buttons selected (active low) */
        if (gb->joypad & GB_BTN_A)      out &= (u8)~0x01u;
        if (gb->joypad & GB_BTN_B)      out &= (u8)~0x02u;
        if (gb->joypad & GB_BTN_SELECT) out &= (u8)~0x04u;
        if (gb->joypad & GB_BTN_START)  out &= (u8)~0x08u;
    }
    return out;
}

static u8 gb_read(struct gb_sys *gb, u16 addr)
{
    if (addr < 0x4000u) {
        return (addr < gb->rom_size) ? gb->rom[addr] : 0xFFu;
    }
    if (addr < 0x8000u) {
        u32 off = (u32)gb->rom_bank * 0x4000u + (u32)(addr - 0x4000u);
        return (gb->rom_size > 0) ? gb->rom[off % gb->rom_size] : 0xFFu;
    }
    if (addr < 0xA000u) return gb->vram[addr - 0x8000u];
    if (addr < 0xC000u) return 0xFFu; /* Ext RAM */
    if (addr < 0xE000u) return gb->wram[addr - 0xC000u];
    if (addr < 0xFE00u) return gb->wram[addr - 0xE000u];
    if (addr < 0xFEA0u) return gb->oam[addr - 0xFE00u];
    if (addr < 0xFF00u) return 0x00u;
    if (addr == 0xFF00u) return gb_read_joypad(gb);
    if (addr < 0xFF80u) return gb->io[addr - 0xFF00u];
    if (addr < 0xFFFFu) return gb->hram[addr - 0xFF80u];
    return gb->ie;
}

static void gb_write(struct gb_sys *gb, u16 addr, u8 val)
{
    if (addr < 0x2000u) return;
    if (addr < 0x4000u) {
        u8 bank = (u8)(val & 0x1Fu);
        if (bank == 0) bank = 1;
        gb->rom_bank = bank;
        return;
    }
    if (addr < 0x8000u) return;
    if (addr < 0xA000u) { gb->vram[addr - 0x8000u] = val; return; }
    if (addr < 0xC000u) return;
    if (addr < 0xE000u) { gb->wram[addr - 0xC000u] = val; return; }
    if (addr < 0xFE00u) { gb->wram[addr - 0xE000u] = val; return; }
    if (addr < 0xFEA0u) { gb->oam[addr - 0xFE00u] = val; return; }
    if (addr < 0xFF00u) return;
    if (addr == 0xFF46u) {
        /* OAM DMA: copy 160 bytes from (val << 8) to $FE00 */
        u16 base = (u16)((u16)val << 8);
        for (u16 i = 0; i < 160u; i++) {
            gb->oam[i] = gb_read(gb, (u16)(base + i));
        }
        return;
    }
    if (addr < 0xFF80u) { gb->io[addr - 0xFF00u] = val; return; }
    if (addr < 0xFFFFu) { gb->hram[addr - 0xFF80u] = val; return; }
    gb->ie = val;
}

static u16 gb_read16(struct gb_sys *gb, u16 addr)
{
    return (u16)gb_read(gb, addr) | ((u16)gb_read(gb, (u16)(addr + 1u)) << 8);
}

static void gb_push16(struct gb_sys *gb, u16 v)
{
    gb->sp -= 2u;
    gb_write(gb, (u16)(gb->sp + 1u), (u8)(v >> 8));
    gb_write(gb, gb->sp, (u8)(v & 0xFFu));
}

static u16 gb_pop16(struct gb_sys *gb)
{
    u16 v = gb_read16(gb, gb->sp);
    gb->sp += 2u;
    return v;
}

/* ---------------- Register Pair & ALU Helpers ---------------- */

static inline u16 rr_bc(const struct gb_sys *g) { return (u16)((g->b << 8) | g->c); }
static inline u16 rr_de(const struct gb_sys *g) { return (u16)((g->d << 8) | g->e); }
static inline u16 rr_hl(const struct gb_sys *g) { return (u16)((g->h << 8) | g->l); }
static inline u16 rr_af(const struct gb_sys *g) { return (u16)((g->a << 8) | (g->f & 0xF0u)); }
static inline void set_bc(struct gb_sys *g, u16 v) { g->b = (u8)(v >> 8); g->c = (u8)v; }
static inline void set_de(struct gb_sys *g, u16 v) { g->d = (u8)(v >> 8); g->e = (u8)v; }
static inline void set_hl(struct gb_sys *g, u16 v) { g->h = (u8)(v >> 8); g->l = (u8)v; }
static inline void set_af(struct gb_sys *g, u16 v) { g->a = (u8)(v >> 8); g->f = (u8)(v & 0xF0u); }

static u8 get_r8(struct gb_sys *g, u8 idx)
{
    switch (idx & 7u) {
    case 0: return g->b;
    case 1: return g->c;
    case 2: return g->d;
    case 3: return g->e;
    case 4: return g->h;
    case 5: return g->l;
    case 6: return gb_read(g, rr_hl(g));
    default: return g->a;
    }
}

static void set_r8(struct gb_sys *g, u8 idx, u8 v)
{
    switch (idx & 7u) {
    case 0: g->b = v; break;
    case 1: g->c = v; break;
    case 2: g->d = v; break;
    case 3: g->e = v; break;
    case 4: g->h = v; break;
    case 5: g->l = v; break;
    case 6: gb_write(g, rr_hl(g), v); break;
    default: g->a = v; break;
    }
}

static void alu_op(struct gb_sys *g, u8 op, u8 v)
{
    u16 r;
    u8 c = (g->f & CF) ? 1u : 0u;
    switch (op & 7u) {
    case 0: /* ADD */
        r = (u16)g->a + v;
        g->f = (u8)((((u8)r == 0) ? ZF : 0) |
                    (((g->a & 0xFu) + (v & 0xFu) > 0xFu) ? HF : 0) |
                    ((r > 0xFFu) ? CF : 0));
        g->a = (u8)r;
        break;
    case 1: /* ADC */
        r = (u16)g->a + v + c;
        g->f = (u8)((((u8)r == 0) ? ZF : 0) |
                    (((g->a & 0xFu) + (v & 0xFu) + c > 0xFu) ? HF : 0) |
                    ((r > 0xFFu) ? CF : 0));
        g->a = (u8)r;
        break;
    case 2: /* SUB */
        r = (u16)g->a - v;
        g->f = (u8)(NF | (((u8)r == 0) ? ZF : 0) |
                    (((g->a & 0xFu) < (v & 0xFu)) ? HF : 0) |
                    ((g->a < v) ? CF : 0));
        g->a = (u8)r;
        break;
    case 3: /* SBC */
        r = (u16)g->a - v - c;
        g->f = (u8)(NF | (((u8)r == 0) ? ZF : 0) |
                    (((int)(g->a & 0xFu) - (int)(v & 0xFu) - (int)c < 0) ? HF : 0) |
                    (((int)g->a - (int)v - (int)c < 0) ? CF : 0));
        g->a = (u8)r;
        break;
    case 4: /* AND */
        g->a &= v;
        g->f = (u8)(HF | (g->a == 0 ? ZF : 0));
        break;
    case 5: /* XOR */
        g->a ^= v;
        g->f = (g->a == 0) ? ZF : 0;
        break;
    case 6: /* OR */
        g->a |= v;
        g->f = (g->a == 0) ? ZF : 0;
        break;
    case 7: /* CP */
        r = (u16)g->a - v;
        g->f = (u8)(NF | (((u8)r == 0) ? ZF : 0) |
                    (((g->a & 0xFu) < (v & 0xFu)) ? HF : 0) |
                    ((g->a < v) ? CF : 0));
        break;
    }
}

static void exec_cb(struct gb_sys *g)
{
    u8 cb = gb_read(g, g->pc++);
    u8 r = cb & 7u;
    u8 bit = (cb >> 3) & 7u;
    u8 v = get_r8(g, r);
    u8 c = (g->f & CF) ? 1u : 0u;

    if (cb < 0x40u) {
        switch (bit) {
        case 0: g->f = (v & 0x80u) ? CF : 0; v = (u8)((v << 1) | (v >> 7)); break; /* RLC */
        case 1: g->f = (v & 1u) ? CF : 0; v = (u8)((v >> 1) | (v << 7)); break;    /* RRC */
        case 2: g->f = (v & 0x80u) ? CF : 0; v = (u8)((v << 1) | c); break;        /* RL */
        case 3: g->f = (v & 1u) ? CF : 0; v = (u8)((v >> 1) | (c << 7)); break;    /* RR */
        case 4: g->f = (v & 0x80u) ? CF : 0; v <<= 1; break;                       /* SLA */
        case 5: g->f = (v & 1u) ? CF : 0; v = (u8)((v >> 1) | (v & 0x80u)); break; /* SRA */
        case 6: g->f = 0; v = (u8)((v >> 4) | (v << 4)); break;                    /* SWAP */
        case 7: g->f = (v & 1u) ? CF : 0; v >>= 1; break;                          /* SRL */
        }
        if (v == 0) g->f |= ZF;
        set_r8(g, r, v);
    } else if (cb < 0x80u) { /* BIT */
        g->f = (u8)((g->f & CF) | HF | ((v & (1u << bit)) ? 0 : ZF));
    } else if (cb < 0xC0u) { /* RES */
        set_r8(g, r, (u8)(v & ~(1u << bit)));
    } else { /* SET */
        set_r8(g, r, (u8)(v | (1u << bit)));
    }
    g->cycles += (r == 6u) ? 16u : 8u;
}

/* ---------------- CPU Step ---------------- */

u32 gb_step_cpu(struct gb_sys *g)
{
    if (!g || !g->loaded) return 0;
    u32 start_cyc = g->cycles;

    /* Handle pending interrupts (IF & IE) */
    u8 pending = g->io[0x0F] & g->ie & 0x1Fu;
    if (pending) {
        g->halted = 0;
        if (g->ime) {
            for (u8 i = 0; i < 5u; i++) {
                if (pending & (1u << i)) {
                    g->ime = 0;
                    g->io[0x0F] &= (u8)~(1u << i);
                    gb_push16(g, g->pc);
                    g->pc = (u16)(0x0040u + i * 8u);
                    g->cycles += 20u;
                    return 20u;
                }
            }
        }
    }

    if (g->halted) {
        g->cycles += 4u;
        return 4u;
    }

    u8 op = gb_read(g, g->pc++);

    /* 0x40..0x7F: LD r, r' (except 0x76 = HALT) */
    if (op >= 0x40u && op <= 0x7Fu) {
        if (op == 0x76u) {
            g->halted = 1;
            g->cycles += 4u;
        } else {
            u8 dst = (op >> 3) & 7u, src = op & 7u;
            set_r8(g, dst, get_r8(g, src));
            g->cycles += (dst == 6u || src == 6u) ? 8u : 4u;
        }
        return g->cycles - start_cyc;
    }

    /* 0x80..0xBF: ALU A, r */
    if (op >= 0x80u && op <= 0xBFu) {
        u8 src = op & 7u;
        alu_op(g, (op >> 3) & 7u, get_r8(g, src));
        g->cycles += (src == 6u) ? 8u : 4u;
        return g->cycles - start_cyc;
    }

    switch (op) {
    case 0x00: g->cycles += 4; break; /* NOP */
    case 0x01: set_bc(g, gb_read16(g, g->pc)); g->pc += 2; g->cycles += 12; break;
    case 0x11: set_de(g, gb_read16(g, g->pc)); g->pc += 2; g->cycles += 12; break;
    case 0x21: set_hl(g, gb_read16(g, g->pc)); g->pc += 2; g->cycles += 12; break;
    case 0x31: g->sp = gb_read16(g, g->pc); g->pc += 2; g->cycles += 12; break;

    case 0x02: gb_write(g, rr_bc(g), g->a); g->cycles += 8; break;
    case 0x12: gb_write(g, rr_de(g), g->a); g->cycles += 8; break;
    case 0x22: { u16 hl = rr_hl(g); gb_write(g, hl, g->a); set_hl(g, (u16)(hl + 1u)); g->cycles += 8; break; }
    case 0x32: { u16 hl = rr_hl(g); gb_write(g, hl, g->a); set_hl(g, (u16)(hl - 1u)); g->cycles += 8; break; }

    case 0x0A: g->a = gb_read(g, rr_bc(g)); g->cycles += 8; break;
    case 0x1A: g->a = gb_read(g, rr_de(g)); g->cycles += 8; break;
    case 0x2A: { u16 hl = rr_hl(g); g->a = gb_read(g, hl); set_hl(g, (u16)(hl + 1u)); g->cycles += 8; break; }
    case 0x3A: { u16 hl = rr_hl(g); g->a = gb_read(g, hl); set_hl(g, (u16)(hl - 1u)); g->cycles += 8; break; }

    case 0x03: set_bc(g, (u16)(rr_bc(g) + 1u)); g->cycles += 8; break;
    case 0x13: set_de(g, (u16)(rr_de(g) + 1u)); g->cycles += 8; break;
    case 0x23: set_hl(g, (u16)(rr_hl(g) + 1u)); g->cycles += 8; break;
    case 0x33: g->sp++; g->cycles += 8; break;

    case 0x0B: set_bc(g, (u16)(rr_bc(g) - 1u)); g->cycles += 8; break;
    case 0x1B: set_de(g, (u16)(rr_de(g) - 1u)); g->cycles += 8; break;
    case 0x2B: set_hl(g, (u16)(rr_hl(g) - 1u)); g->cycles += 8; break;
    case 0x3B: g->sp--; g->cycles += 8; break;

    /* INC r8 */
    case 0x04: case 0x0C: case 0x14: case 0x1C: case 0x24: case 0x2C: case 0x34: case 0x3C: {
        u8 idx = (op >> 3) & 7u;
        u8 v = (u8)(get_r8(g, idx) + 1u);
        set_r8(g, idx, v);
        g->f = (u8)((g->f & CF) | (v == 0 ? ZF : 0) | ((v & 0xFu) == 0 ? HF : 0));
        g->cycles += (idx == 6u) ? 12u : 4u;
        break;
    }
    /* DEC r8 */
    case 0x05: case 0x0D: case 0x15: case 0x1D: case 0x25: case 0x2D: case 0x35: case 0x3D: {
        u8 idx = (op >> 3) & 7u;
        u8 v = (u8)(get_r8(g, idx) - 1u);
        set_r8(g, idx, v);
        g->f = (u8)((g->f & CF) | NF | (v == 0 ? ZF : 0) | ((v & 0xFu) == 0xFu ? HF : 0));
        g->cycles += (idx == 6u) ? 12u : 4u;
        break;
    }
    /* LD r8, d8 */
    case 0x06: case 0x0E: case 0x16: case 0x1E: case 0x26: case 0x2E: case 0x36: case 0x3E: {
        u8 idx = (op >> 3) & 7u;
        set_r8(g, idx, gb_read(g, g->pc++));
        g->cycles += (idx == 6u) ? 12u : 8u;
        break;
    }

    /* ADD HL, rr */
    case 0x09: case 0x19: case 0x29: case 0x39: {
        u16 hl = rr_hl(g);
        u16 rr = (op == 0x09) ? rr_bc(g) : (op == 0x19) ? rr_de(g) : (op == 0x29) ? hl : g->sp;
        u32 sum = (u32)hl + (u32)rr;
        g->f = (u8)((g->f & ZF) | (((hl & 0xFFFu) + (rr & 0xFFFu) > 0xFFFu) ? HF : 0) |
                    ((sum > 0xFFFFu) ? CF : 0));
        set_hl(g, (u16)sum);
        g->cycles += 8;
        break;
    }

    /* Rotate A */
    case 0x07: g->f = (g->a & 0x80u) ? CF : 0; g->a = (u8)((g->a << 1) | (g->a >> 7)); g->cycles += 4; break;
    case 0x0F: g->f = (g->a & 1u) ? CF : 0; g->a = (u8)((g->a >> 1) | (g->a << 7)); g->cycles += 4; break;
    case 0x17: { u8 c = (g->f & CF) ? 1u : 0u; g->f = (g->a & 0x80u) ? CF : 0; g->a = (u8)((g->a << 1) | c); g->cycles += 4; break; }
    case 0x1F: { u8 c = (g->f & CF) ? 0x80u : 0u; g->f = (g->a & 1u) ? CF : 0; g->a = (u8)((g->a >> 1) | c); g->cycles += 4; break; }

    case 0x2F: g->a = (u8)~g->a; g->f |= (NF | HF); g->cycles += 4; break; /* CPL */
    case 0x37: g->f = (u8)((g->f & ZF) | CF); g->cycles += 4; break;       /* SCF */
    case 0x3F: g->f = (u8)((g->f & ZF) | ((g->f & CF) ? 0 : CF)); g->cycles += 4; break; /* CCF */

    /* JR */
    case 0x18: { s8 off = (s8)gb_read(g, g->pc++); g->pc = (u16)(g->pc + (s16)off); g->cycles += 12; break; }
    case 0x20: case 0x28: case 0x30: case 0x38: {
        s8 off = (s8)gb_read(g, g->pc++);
        int cond = (op == 0x20) ? !(g->f & ZF) : (op == 0x28) ? (g->f & ZF) :
                   (op == 0x30) ? !(g->f & CF) : (g->f & CF);
        if (cond) { g->pc = (u16)(g->pc + (s16)off); g->cycles += 12; }
        else { g->cycles += 8; }
        break;
    }

    /* ALU A, d8 */
    case 0xC6: case 0xCE: case 0xD6: case 0xDE: case 0xE6: case 0xEE: case 0xF6: case 0xFE:
        alu_op(g, (op >> 3) & 7u, gb_read(g, g->pc++));
        g->cycles += 8;
        break;

    /* POP / PUSH */
    case 0xC1: set_bc(g, gb_pop16(g)); g->cycles += 12; break;
    case 0xD1: set_de(g, gb_pop16(g)); g->cycles += 12; break;
    case 0xE1: set_hl(g, gb_pop16(g)); g->cycles += 12; break;
    case 0xF1: set_af(g, gb_pop16(g)); g->cycles += 12; break;
    case 0xC5: gb_push16(g, rr_bc(g)); g->cycles += 16; break;
    case 0xD5: gb_push16(g, rr_de(g)); g->cycles += 16; break;
    case 0xE5: gb_push16(g, rr_hl(g)); g->cycles += 16; break;
    case 0xF5: gb_push16(g, rr_af(g)); g->cycles += 16; break;

    /* JP / CALL / RET / RETI */
    case 0xC3: g->pc = gb_read16(g, g->pc); g->cycles += 16; break;
    case 0xE9: g->pc = rr_hl(g); g->cycles += 4; break;
    case 0xC2: case 0xCA: case 0xD2: case 0xDA: {
        u16 a = gb_read16(g, g->pc); g->pc += 2;
        int cond = (op == 0xC2) ? !(g->f & ZF) : (op == 0xCA) ? (g->f & ZF) :
                   (op == 0xD2) ? !(g->f & CF) : (g->f & CF);
        if (cond) { g->pc = a; g->cycles += 16; } else { g->cycles += 12; }
        break;
    }
    case 0xCD: { u16 a = gb_read16(g, g->pc); g->pc += 2; gb_push16(g, g->pc); g->pc = a; g->cycles += 24; break; }
    case 0xC4: case 0xCC: case 0xD4: case 0xDC: {
        u16 a = gb_read16(g, g->pc); g->pc += 2;
        int cond = (op == 0xC4) ? !(g->f & ZF) : (op == 0xCC) ? (g->f & ZF) :
                   (op == 0xD4) ? !(g->f & CF) : (g->f & CF);
        if (cond) { gb_push16(g, g->pc); g->pc = a; g->cycles += 24; } else { g->cycles += 12; }
        break;
    }
    case 0xC9: g->pc = gb_pop16(g); g->cycles += 16; break;
    case 0xD9: g->pc = gb_pop16(g); g->ime = 1; g->cycles += 16; break;
    case 0xC0: case 0xC8: case 0xD0: case 0xD8: {
        int cond = (op == 0xC0) ? !(g->f & ZF) : (op == 0xC8) ? (g->f & ZF) :
                   (op == 0xD0) ? !(g->f & CF) : (g->f & CF);
        if (cond) { g->pc = gb_pop16(g); g->cycles += 20; } else { g->cycles += 8; }
        break;
    }

    /* High-RAM / IO loads */
    case 0xE0: gb_write(g, (u16)(0xFF00u + gb_read(g, g->pc++)), g->a); g->cycles += 12; break;
    case 0xF0: g->a = gb_read(g, (u16)(0xFF00u + gb_read(g, g->pc++))); g->cycles += 12; break;
    case 0xE2: gb_write(g, (u16)(0xFF00u + g->c), g->a); g->cycles += 8; break;
    case 0xF2: g->a = gb_read(g, (u16)(0xFF00u + g->c)); g->cycles += 8; break;
    case 0xEA: { u16 a = gb_read16(g, g->pc); g->pc += 2; gb_write(g, a, g->a); g->cycles += 16; break; }
    case 0xFA: { u16 a = gb_read16(g, g->pc); g->pc += 2; g->a = gb_read(g, a); g->cycles += 16; break; }

    case 0xF3: g->ime = 0; g->cycles += 4; break; /* DI */
    case 0xFB: g->ime = 1; g->cycles += 4; break; /* EI */
    case 0xCB: exec_cb(g); break;

    /* RST */
    case 0xC7: case 0xCF: case 0xD7: case 0xDF: case 0xE7: case 0xEF: case 0xF7: case 0xFF:
        gb_push16(g, g->pc);
        g->pc = (u16)(op & 0x38u);
        g->cycles += 16;
        break;

    default:
        g->cycles += 4;
        break;
    }
    return g->cycles - start_cyc;
}

/* ---------------- PPU 160x144 Renderer ---------------- */

void gb_render_frame(struct gb_sys *gb)
{
    if (!gb || !gb->loaded) return;
    const u32 *pal = g_gb_pals[gb->palette_mode % 3u];
    u8 lcdc = gb->io[0x40];
    u8 scy  = gb->io[0x42];
    u8 scx  = gb->io[0x43];
    u8 bgp  = gb->io[0x47];
    u8 obp0 = gb->io[0x48];
    u8 obp1 = gb->io[0x49];

    if (!(lcdc & 0x80u)) {
        for (u32 i = 0; i < GB_FB_W * GB_FB_H; i++) gb->fb[i] = pal[0];
        return;
    }

    /* 1. Background */
    u16 map_base = (lcdc & 0x08u) ? 0x1C00u : 0x1800u;
    int unsig_tiles = (lcdc & 0x10u) ? 1 : 0;

    for (u32 sy = 0; sy < GB_FB_H; sy++) {
        u32 wy = (sy + scy) & 0xFFu;
        u32 ty = wy >> 3;
        u32 fy = wy & 7u;
        for (u32 sx = 0; sx < GB_FB_W; sx++) {
            u32 wx = (sx + scx) & 0xFFu;
            u32 tx = wx >> 3;
            u32 fx = wx & 7u;
            u8 tidx = gb->vram[map_base + ty * 32u + tx];
            u16 taddr = unsig_tiles
                            ? (u16)((u16)tidx * 16u + fy * 2u)
                            : (u16)(0x1000 + (s16)(s8)tidx * 16 + (s16)(fy * 2u));
            u8 lo = gb->vram[taddr & 0x1FFFu];
            u8 hi = gb->vram[(taddr + 1u) & 0x1FFFu];
            u8 bit = (u8)(7u - fx);
            u8 ci = (u8)(((lo >> bit) & 1u) | (((hi >> bit) & 1u) << 1));
            u8 shade = (u8)((bgp >> (ci * 2u)) & 3u);
            gb->fb[sy * GB_FB_W + sx] = pal[shade];
        }
    }

    /* 2. OAM Sprites (40 sprites) */
    if (lcdc & 0x02u) {
        u32 sh = (lcdc & 0x04u) ? 16u : 8u;
        for (int i = 39; i >= 0; i--) {
            int sy = (int)gb->oam[i * 4 + 0] - 16;
            int sx = (int)gb->oam[i * 4 + 1] - 8;
            u8 tile = gb->oam[i * 4 + 2];
            u8 attr = gb->oam[i * 4 + 3];
            u8 obp = (attr & 0x10u) ? obp1 : obp0;
            int flip_x = (attr & 0x20u) ? 1 : 0;
            int flip_y = (attr & 0x40u) ? 1 : 0;
            if (sh == 16u) tile &= 0xFEu;

            for (u32 row = 0; row < sh; row++) {
                int py = sy + (int)row;
                if (py < 0 || py >= GB_FB_H) continue;
                u32 sr = flip_y ? (sh - 1u - row) : row;
                u16 taddr = (u16)((u16)tile * 16u + sr * 2u);
                u8 lo = gb->vram[taddr & 0x1FFFu];
                u8 hi = gb->vram[(taddr + 1u) & 0x1FFFu];
                for (u32 col = 0; col < 8u; col++) {
                    int px = sx + (int)col;
                    if (px < 0 || px >= GB_FB_W) continue;
                    u8 bit = (u8)(flip_x ? col : (7u - col));
                    u8 ci = (u8)(((lo >> bit) & 1u) | (((hi >> bit) & 1u) << 1));
                    if (ci == 0) continue; /* Transparent */
                    u8 shade = (u8)((obp >> (ci * 2u)) & 3u);
                    gb->fb[(u32)py * GB_FB_W + (u32)px] = pal[shade];
                }
            }
        }
    }
}

/* ---------------- Public Lifecycle ---------------- */

int gb_load_rom(struct gb_sys *gb, const u8 *rom_data, u32 len)
{
    if (!gb || !rom_data || len < 0x150u) return -1;
    memset(gb, 0, sizeof(*gb));
    gb->rom = rom_data;
    gb->rom_size = len;
    gb->rom_bank = 1;
    gb->loaded = 1;

    for (u32 i = 0; i < 16u; i++) {
        u8 ch = rom_data[0x134u + i];
        gb->title[i] = (ch >= 32u && ch < 127u) ? (char)ch : 0;
        if (!gb->title[i]) break;
    }
    gb->title[16] = 0;
    gb_reset(gb);
    return 0;
}

void gb_reset(struct gb_sys *gb)
{
    if (!gb || !gb->loaded) return;
    /* Standard post-DMG boot ROM state */
    gb->a = 0x01; gb->f = 0xB0;
    gb->b = 0x00; gb->c = 0x13;
    gb->d = 0x00; gb->e = 0xD8;
    gb->h = 0x01; gb->l = 0x4D;
    gb->sp = 0xFFFE;
    gb->pc = 0x0100;
    gb->ime = 0;
    gb->halted = 0;
    gb->rom_bank = 1;
    gb->cycles = 0;
    gb->frames = 0;
    gb->io[0x40] = 0x91; /* LCDC: LCD on, BG on */
    gb->io[0x47] = 0xFC; /* BGP */
    gb->io[0x48] = 0xFF; /* OBP0 */
    gb->io[0x49] = 0xFF; /* OBP1 */
}

void gb_set_buttons(struct gb_sys *gb, u8 buttons)
{
    if (gb) gb->joypad = buttons;
}

void gb_run_frame(struct gb_sys *gb)
{
    if (!gb || !gb->loaded) return;

    /* 144 visible scanlines (~456 cycles each) */
    for (u8 ly = 0; ly < 144u; ly++) {
        gb->io[0x44] = ly;
        u32 end = gb->cycles + 456u;
        while ((s32)(end - gb->cycles) > 0) {
            gb_step_cpu(gb);
        }
    }

    gb_render_frame(gb);

    /* VBlank scanlines 144..153 + trigger VBlank interrupt (IF bit 0) */
    gb->io[0x0F] |= 0x01u;
    for (u8 ly = 144u; ly < 154u; ly++) {
        gb->io[0x44] = ly;
        u32 end = gb->cycles + 456u;
        while ((s32)(end - gb->cycles) > 0) {
            gb_step_cpu(gb);
        }
    }
    gb->frames++;
}
