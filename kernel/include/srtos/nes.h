/*
 * SurfaceRT_OS - NES (6502 + PPU) Emulator Core & Sega Genesis ROM Inspector
 *
 * Portable C99 (runs both on ARM Cortex-A15 Surface 2 and in host unit tests).
 * Supports:
 *   - iNES 1.0 (.nes / .rom) with Mapper 0 (NROM), Mapper 2 (UxROM), Mapper 3 (CNROM)
 *   - Full standard MOS 6502 CPU instruction set (official opcodes + NMI/IRQ/RESET)
 *   - 256x240 32-bit ARGB PPU renderer (background nametables, attributes, 8x8/8x16 sprites)
 *   - Standard NES Controller 1 ($4016) shift register
 *   - Sega Genesis / Mega Drive cartridge header parser (.smd / .md / .bin / .rom)
 */
#ifndef SRTOS_NES_H
#define SRTOS_NES_H

#include <srtos/types.h>

#define NES_FB_W 256
#define NES_FB_H 240

/* Standard NES Controller 1 bitmask (matches $4016 shift order) */
#define NES_BTN_A       (1u << 0)
#define NES_BTN_B       (1u << 1)
#define NES_BTN_SELECT  (1u << 2)
#define NES_BTN_START   (1u << 3)
#define NES_BTN_UP      (1u << 4)
#define NES_BTN_DOWN    (1u << 5)
#define NES_BTN_LEFT    (1u << 6)
#define NES_BTN_RIGHT   (1u << 7)

/* Maximum ROM sizes supported in static/arena memory */
#define NES_MAX_PRG_SIZE  (256u * 1024u)
#define NES_MAX_CHR_SIZE  (128u * 1024u)

enum rom_kind {
    ROM_KIND_UNKNOWN = 0,
    ROM_KIND_NES,
    ROM_KIND_SEGA_GENESIS,
    ROM_KIND_CHIP8,
};

struct sega_rom_info {
    int valid;
    char console[17];     /* e.g. "SEGA MEGA DRIVE " / "SEGA GENESIS    " */
    char title[49];       /* domestic/overseas title */
    char region[17];
    u32 rom_start;
    u32 rom_end;
    u32 size_bytes;
};

struct nes_sys {
    int loaded;
    u8 mapper;            /* 0 = NROM, 2 = UxROM, 3 = CNROM */
    u8 mirror_vert;       /* 0 = horizontal, 1 = vertical */
    u8 prg_banks;         /* number of 16 KiB PRG banks */
    u8 chr_banks;         /* number of 8 KiB CHR banks (0 = CHR-RAM) */
    u8 prg_bank_lo;       /* Mapper 2 switchable 16K bank at $8000 */
    u8 chr_bank;          /* Mapper 3 switchable 8K bank */

    /* ROM pointers (caller-owned or copied into static buffers) */
    const u8 *prg;
    u32 prg_size;
    u8 chr_ram[8192];
    const u8 *chr;
    u32 chr_size;

    /* 6502 CPU registers */
    u8 a, x, y, sp, p;
    u16 pc;
    u32 cycles;
    u32 frames;

    /* 2 KiB internal CPU RAM + 8 KiB cartridge PRG-RAM */
    u8 ram[2048];
    u8 sram[8192];

    /* PPU state */
    u8 ppuctrl;           /* $2000 */
    u8 ppumask;           /* $2001 */
    u8 ppustatus;         /* $2002 */
    u8 oamaddr;           /* $2003 */
    u8 scroll_x;
    u8 scroll_y;
    u8 ppu_latch;         /* 0 = high byte / X, 1 = low byte / Y */
    u16 ppu_addr;         /* current VRAM address ($2006) */
    u8 ppu_read_buf;
    u8 vram[2048];        /* 2 nametables */
    u8 pal[32];           /* palette RAM ($3F00-$3F1F) */
    u8 oam[256];          /* 64 sprites * 4 bytes */

    /* Controller 1 ($4016) */
    u8 pad1_state;
    u8 pad1_shift;
    u8 pad_strobe;

    /* Basic APU tone notification (pulse 1 trigger for host/kernel audio) */
    u8 apu_p1_lo;
    u8 apu_p1_hi;
    u16 apu_beep_hz;
    u8 apu_beep_pending;

    /* Output 256x240 0xAARRGGBB framebuffer */
    u32 fb[NES_FB_W * NES_FB_H];
};

/* Identify ROM file type from magic bytes / size / filename */
enum rom_kind rom_detect_kind(const u8 *data, u32 len, const char *filename);

/* Parse Sega Genesis / Mega Drive header at offset 0x100 (or SMD deinterleaved) */
int sega_parse_header(const u8 *data, u32 len, struct sega_rom_info *out);

/* NES core lifecycle */
int nes_load_rom(struct nes_sys *nes, const u8 *ines_data, u32 len);
void nes_reset(struct nes_sys *nes);
void nes_set_buttons(struct nes_sys *nes, u8 buttons);
u32 nes_step_cpu(struct nes_sys *nes);
void nes_run_frame(struct nes_sys *nes);
void nes_render_frame(struct nes_sys *nes);

#endif /* SRTOS_NES_H */
