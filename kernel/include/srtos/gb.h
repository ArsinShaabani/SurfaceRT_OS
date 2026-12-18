/*
 * SurfaceRT_OS - Game Boy (Sharp LR35902 CPU + 160x144 PPU) Emulator Core
 *
 * Portable C99 (runs on ARM Cortex-A15 Surface 2 and in host unit tests).
 * Supports DMG .gb ROMs (ROM-only MBC0 + MBC1 bank switching, 8 KiB VRAM,
 * 8 KiB WRAM, 160 B OAM, Joypad $FF00, VBlank interrupt, 3 selectable
 * 4-shade LCD palettes: Classic DMG Green, Pocket Silver, Amber OLED).
 */
#ifndef SRTOS_GB_H
#define SRTOS_GB_H

#include <srtos/types.h>

#define GB_FB_W 160
#define GB_FB_H 144

/* Unified button mask (matches NES_BTN_* layout for zero-overhead mapping) */
#define GB_BTN_A       (1u << 0)
#define GB_BTN_B       (1u << 1)
#define GB_BTN_SELECT  (1u << 2)
#define GB_BTN_START   (1u << 3)
#define GB_BTN_UP      (1u << 4)
#define GB_BTN_DOWN    (1u << 5)
#define GB_BTN_LEFT    (1u << 6)
#define GB_BTN_RIGHT   (1u << 7)

struct gb_sys {
    int loaded;
    const u8 *rom;
    u32 rom_size;
    u8 rom_bank;       /* MBC1 switchable bank (1..31) */
    char title[17];

    /* LR35902 Registers */
    u8 a, f, b, c, d, e, h, l;
    u16 sp, pc;
    u8 ime;            /* Interrupt Master Enable */
    u8 halted;
    u32 cycles;
    u32 frames;

    /* Memory */
    u8 vram[8192];     /* $8000-$9FFF */
    u8 wram[8192];     /* $C000-$DFFF */
    u8 oam[160];       /* $FE00-$FE9F */
    u8 io[128];        /* $FF00-$FF7F */
    u8 hram[127];      /* $FF80-$FFFE */
    u8 ie;             /* $FFFF */

    u8 joypad;         /* Active-high GB_BTN_* */
    u8 palette_mode;   /* 0=DMG Green, 1=Pocket Gray, 2=Amber */

    u32 fb[GB_FB_W * GB_FB_H];
};

int gb_is_rom(const u8 *data, u32 len, const char *filename);
int gb_load_rom(struct gb_sys *gb, const u8 *rom_data, u32 len);
void gb_reset(struct gb_sys *gb);
void gb_set_buttons(struct gb_sys *gb, u8 buttons);
u32 gb_step_cpu(struct gb_sys *gb);
void gb_run_frame(struct gb_sys *gb);
void gb_render_frame(struct gb_sys *gb);

#endif /* SRTOS_GB_H */
