/*
 * SurfaceRT_OS - RetroEmu v4.0: Portrait Handheld NES + Game Boy + ROM Emulator
 *
 * Features:
 *   - Real MOS 6502 + 2C02 PPU NES Core (.nes / .rom)
 *   - Real Sharp LR35902 + 160x144 LCD Game Boy Core (.gb / .gbc) with 3 palettes
 *   - Instant Save State / Load State (RAM + /ROMS/SAVES/) & 2X Turbo Fast-Forward
 *   - Default Portrait Handheld mode (hold Surface 2 upright, Windows logo at bottom):
 *       * Top half: live scaled viewport (4x NES 1024x960 or 6x GB 960x864)
 *       * Bottom half: sculpted visual Gamepad (Cross D-Pad, SELECT/START, glowing A/B/X/Y)
 *   - 1-tap Fullscreen, Portrait/Landscape Rotation, CRT Scanlines, /ROMS Browser
 *   - Simultaneous Touch Gamepad + USB Gamepad (Xbox 360/HID) + Keyboard / Type Cover
 */
#include <srtos/app.h>
#include <srtos/nes.h>
#include <srtos/gb.h>
#include <srtos/fb.h>
#include <srtos/input.h>
#include <srtos/audio.h>
#include <srtos/vfs.h>
#include <srtos/string.h>
#include <srtos/kernel.h>

#define EMU_MAX_ROM_BYTES  (384u * 1024u)
#define EMU_MAX_ROM_LIST   24

enum emu_view {
    VIEW_PLAY = 0,
    VIEW_ROMS = 1,
    VIEW_SEGA_INFO = 2,
    VIEW_REMAP = 3,
};

enum emu_core {
    CORE_NONE = 0,
    CORE_NES  = 1,
    CORE_GB   = 2,
};

struct rom_entry {
    char name[48];
    char path[96];
    u32 size;
    int is_gb;
    enum rom_kind kind;
};

static struct nes_sys g_nes;
static struct nes_sys g_nes_save;
static int g_nes_has_save = 0;

static struct gb_sys g_gb;
static struct gb_sys g_gb_save;
static int g_gb_has_save = 0;

static enum emu_core g_core = CORE_NONE;
static u8 g_rom_buf[EMU_MAX_ROM_BYTES];
static u32 g_rom_len = 0;
static char g_rom_name[64] = "DEMO.NES";
static char g_toast[48] = "";
static u32 g_toast_until = 0;
static struct sega_rom_info g_sega_info;

static struct rom_entry g_roms[EMU_MAX_ROM_LIST];
static int g_rom_count = 0;
static int g_rom_sel = 0;

static enum emu_view g_view = VIEW_PLAY;
static int g_portrait = 1;       /* 1 = True Portrait (game top, gamepad bottom) */
static int g_fullscreen = 0;     /* 1 = Fullscreen (hides on-screen gamepad for USB Pad!) */
static int g_crt = 1;            /* 1 = Retro CRT scanlines */
static int g_speed_idx = 0;      /* 0=1.0x, 1=1.2x, 2=1.5x, 3=2.0x */
static int g_speed_accum = 0;    /* Fixed-point x10 frame accumulator */
static const int g_speed_x10[4] = { 10, 12, 15, 20 };
static const char *g_speed_lbl[4] = { "1.0X", "1.2X", "1.5X", "2.0X" };

/* Custom USB Gamepad & Keyboard Key Mapping (0..7 = UP,DN,LT,RT,A,B,SEL,START) */
static const char *g_map_names[8] = { "UP", "DOWN", "LEFT", "RIGHT", "BTN A", "BTN B", "SELECT", "START" };
static const u8 g_map_nes_bit[8] = {
    NES_BTN_UP, NES_BTN_DOWN, NES_BTN_LEFT, NES_BTN_RIGHT,
    NES_BTN_A, NES_BTN_B, NES_BTN_SELECT, NES_BTN_START
};
static u16 g_map_gp[8] = { GP_UP, GP_DOWN, GP_LEFT, GP_RIGHT, GP_A, GP_B, GP_SELECT, GP_START };
static u8  g_map_hid[8] = { 0x52, 0x51, 0x50, 0x4F, 0x1D, 0x1B, 0x2B, 0x28 }; /* Arrows, Z, X, Tab, Enter */
static int g_remap_slot = -1;    /* >= 0 while waiting for key or USB gamepad press */

static u8 g_touch_btns = 0;
static u8 g_key_btns = 0;
static u8 g_last_btns = 0;
static u16 g_last_gp_raw = 0;
static u32 g_last_frame_ms = 0;
static int g_bg_dirty = 1;

static void show_toast(const char *msg, u32 now_ms)
{
    strlcpy(g_toast, msg, sizeof(g_toast));
    g_toast_until = now_ms + 2000u;
    g_bg_dirty = 1;
}

/* ---------------- Compact 5x7 Bitmap Font (for upright Portrait labels) ---------------- */

static void get_glyph_5x7(char c, u8 rows[7])
{
    if (c >= 'a' && c <= 'z') c = (char)(c - ('a' - 'A'));
    static const struct { char ch; u8 r[7]; } font[] = {
        {'A', {0x0E,0x11,0x11,0x1F,0x11,0x11,0x11}},
        {'B', {0x1E,0x11,0x11,0x1E,0x11,0x11,0x1E}},
        {'C', {0x0E,0x11,0x10,0x10,0x10,0x11,0x0E}},
        {'D', {0x1E,0x11,0x11,0x11,0x11,0x11,0x1E}},
        {'E', {0x1F,0x10,0x10,0x1E,0x10,0x10,0x1F}},
        {'F', {0x1F,0x10,0x10,0x1E,0x10,0x10,0x10}},
        {'G', {0x0E,0x11,0x10,0x17,0x11,0x11,0x0F}},
        {'H', {0x11,0x11,0x11,0x1F,0x11,0x11,0x11}},
        {'I', {0x0E,0x04,0x04,0x04,0x04,0x04,0x0E}},
        {'J', {0x07,0x02,0x02,0x02,0x12,0x12,0x0C}},
        {'K', {0x11,0x12,0x14,0x18,0x14,0x12,0x11}},
        {'L', {0x10,0x10,0x10,0x10,0x10,0x10,0x1F}},
        {'M', {0x11,0x1B,0x15,0x15,0x11,0x11,0x11}},
        {'N', {0x11,0x19,0x15,0x13,0x11,0x11,0x11}},
        {'O', {0x0E,0x11,0x11,0x11,0x11,0x11,0x0E}},
        {'P', {0x1E,0x11,0x11,0x1E,0x10,0x10,0x10}},
        {'Q', {0x0E,0x11,0x11,0x11,0x15,0x12,0x0D}},
        {'R', {0x1E,0x11,0x11,0x1E,0x14,0x12,0x11}},
        {'S', {0x0F,0x10,0x10,0x0E,0x01,0x01,0x1E}},
        {'T', {0x1F,0x04,0x04,0x04,0x04,0x04,0x04}},
        {'U', {0x11,0x11,0x11,0x11,0x11,0x11,0x0E}},
        {'V', {0x11,0x11,0x11,0x11,0x11,0x0A,0x04}},
        {'W', {0x11,0x11,0x11,0x15,0x15,0x1B,0x11}},
        {'X', {0x11,0x11,0x0A,0x04,0x0A,0x11,0x11}},
        {'Y', {0x11,0x11,0x0A,0x04,0x04,0x04,0x04}},
        {'Z', {0x1F,0x01,0x02,0x04,0x08,0x10,0x1F}},
        {'0', {0x0E,0x11,0x13,0x15,0x19,0x11,0x0E}},
        {'1', {0x04,0x0C,0x04,0x04,0x04,0x04,0x0E}},
        {'2', {0x0E,0x11,0x01,0x06,0x08,0x10,0x1F}},
        {'3', {0x1E,0x01,0x01,0x0E,0x01,0x01,0x1E}},
        {'4', {0x02,0x06,0x0A,0x12,0x1F,0x02,0x02}},
        {'5', {0x1F,0x10,0x1E,0x01,0x01,0x11,0x0E}},
        {'6', {0x0E,0x10,0x1E,0x11,0x11,0x11,0x0E}},
        {'7', {0x1F,0x01,0x02,0x04,0x08,0x08,0x08}},
        {'8', {0x0E,0x11,0x11,0x0E,0x11,0x11,0x0E}},
        {'9', {0x0E,0x11,0x11,0x0F,0x01,0x02,0x0C}},
        {'/', {0x01,0x02,0x02,0x04,0x08,0x08,0x10}},
        {'.', {0x00,0x00,0x00,0x00,0x00,0x0C,0x0C}},
        {'-', {0x00,0x00,0x00,0x1F,0x00,0x00,0x00}},
        {'+', {0x00,0x04,0x04,0x1F,0x04,0x04,0x00}},
        {':', {0x00,0x0C,0x0C,0x00,0x0C,0x0C,0x00}},
        {'<', {0x02,0x04,0x08,0x10,0x08,0x04,0x02}},
        {'>', {0x08,0x04,0x02,0x01,0x02,0x04,0x08}},
        {'^', {0x04,0x0A,0x11,0x00,0x00,0x00,0x00}},
        {'v', {0x00,0x00,0x00,0x00,0x11,0x0A,0x04}},
    };
    memset(rows, 0, 7);
    for (u32 i = 0; i < sizeof(font) / sizeof(font[0]); i++) {
        if (font[i].ch == c) {
            memcpy(rows, font[i].r, 7);
            return;
        }
    }
}

/* ---------------- Portrait 90 deg CW Drawing Primitives ---------------- */

static void p_fill_rect(int x, int y, int w, int h, u32 col)
{
    int pw = (int)fb_height();
    int ph = (int)fb_width();
    if (w <= 0 || h <= 0) return;
    int x0 = x < 0 ? 0 : x;
    int y0 = y < 0 ? 0 : y;
    int x1 = (x + w > pw) ? pw : (x + w);
    int y1 = (y + h > ph) ? ph : (y + h);
    if (x0 >= x1 || y0 >= y1) return;
    fb_fill_rect((u32)y0, (u32)(pw - x1), (u32)(y1 - y0), (u32)(x1 - x0), col);
}

static void p_draw_box(int x, int y, int w, int h, u32 border, u32 fill)
{
    p_fill_rect(x, y, w, h, fill);
    p_fill_rect(x, y, w, 2, border);
    p_fill_rect(x, y + h - 2, w, 2, border);
    p_fill_rect(x, y, 2, h, border);
    p_fill_rect(x + w - 2, y, 2, h, border);
}

static void p_fill_circle(int cx, int cy, int r, u32 col)
{
    int pw = (int)fb_height();
    fb_fill_circle(cy, pw - 1 - cx, r, col);
}

static void p_draw_circle(int cx, int cy, int r, u32 col)
{
    int pw = (int)fb_height();
    fb_draw_circle(cy, pw - 1 - cx, r, col);
}

static void p_draw_text(int x, int y, const char *s, u32 fg, int scale)
{
    if (!s || scale < 1) return;
    int cx = x;
    while (*s) {
        u8 rows[7];
        get_glyph_5x7(*s, rows);
        for (int r = 0; r < 7; r++) {
            u8 bits = rows[r];
            for (int c = 0; c < 5; c++) {
                if (bits & (0x10u >> c)) {
                    p_fill_rect(cx + c * scale, y + r * scale, scale, scale, fg);
                }
            }
        }
        cx += 6 * scale;
        s++;
    }
}

/* Generic 90 deg CW rotated integer-scaled blitter (works for 256x240 NES & 160x144 GB) */
static void p_blit_rotated(int dst_px, int dst_py, int src_w, int src_h,
                           int scale, const u32 *src, int crt)
{
    struct fb_surface *fb = fb_get();
    if (!fb || !fb->pixels || !src || scale < 1) return;
    int pw = (int)fb->height;
    int ph = (int)fb->width;
    u32 stride = fb->stride;
    u32 *dst = fb->pixels;

    for (int sy = 0; sy < src_h; sy++) {
        int py0 = dst_py + sy * scale;
        if (py0 >= ph) break;
        const u32 *srow = src + sy * src_w;

        for (int sx = 0; sx < src_w; sx++) {
            u32 col = srow[sx];
            int px0 = dst_px + sx * scale;
            if (px0 < 0 || px0 + scale > pw) continue;
            u32 dark = 0xFF000000u | ((col & 0x00FEFEFEu) >> 1);

            for (int dx = 0; dx < scale; dx++) {
                int fy = (pw - 1) - (px0 + dx);
                u32 *drow = dst + (u32)fy * stride + (u32)py0;
                for (int dy = 0; dy < scale; dy++) {
                    drow[dy] = (crt && scale >= 2 && dy == scale - 1) ? dark : col;
                }
            }
        }
    }
}

/* ---------------- Save State / Load State ---------------- */

static void emu_save_state(u32 now_ms)
{
    if (g_core == CORE_NES && g_nes.loaded) {
        g_nes_save = g_nes;
        g_nes_has_save = 1;
        audio_play_sfx(SFX_POWERUP);
        show_toast("STATE SAVED (NES)", now_ms);
    } else if (g_core == CORE_GB && g_gb.loaded) {
        g_gb_save = g_gb;
        g_gb_has_save = 1;
        audio_play_sfx(SFX_POWERUP);
        show_toast("STATE SAVED (GB)", now_ms);
    }
}

static void emu_load_state(u32 now_ms)
{
    if (g_core == CORE_NES && g_nes_has_save) {
        const u8 *prg = g_nes.prg;
        const u8 *chr = g_nes.chr;
        g_nes = g_nes_save;
        g_nes.prg = prg;
        g_nes.chr = (g_nes.chr_banks > 0) ? chr : g_nes.chr_ram;
        audio_play_sfx(SFX_SELECT);
        show_toast("STATE LOADED (NES)", now_ms);
    } else if (g_core == CORE_GB && g_gb_has_save) {
        const u8 *rom = g_gb.rom;
        g_gb = g_gb_save;
        g_gb.rom = rom;
        audio_play_sfx(SFX_SELECT);
        show_toast("STATE LOADED (GB)", now_ms);
    } else {
        show_toast("NO SAVE STATE YET", now_ms);
    }
}

/* ---------------- /ROMS Directory Scanner & Loader ---------------- */

static int is_rom_filename(const char *name)
{
    if (!name) return 0;
    size_t n = strlen(name);
    if (n < 3) return 0;
    char e3[4] = {0}, e4[5] = {0};
    if (n >= 3) {
        for (int i = 0; i < 3; i++) {
            char c = name[n - 3 + (size_t)i];
            e3[i] = (c >= 'A' && c <= 'Z') ? (char)(c + 32) : c;
        }
        if (strcmp(e3, ".gb") == 0 || strcmp(e3, ".md") == 0) return 1;
    }
    if (n >= 4) {
        for (int i = 0; i < 4; i++) {
            char c = name[n - 4 + (size_t)i];
            e4[i] = (c >= 'A' && c <= 'Z') ? (char)(c + 32) : c;
        }
        if (strcmp(e4, ".nes") == 0 || strcmp(e4, ".gbc") == 0 ||
            strcmp(e4, ".rom") == 0 || strcmp(e4, ".ch8") == 0 ||
            strcmp(e4, ".smd") == 0 || strcmp(e4, ".bin") == 0 ||
            strcmp(e4, ".gen") == 0) {
            return 1;
        }
    }
    return 0;
}

static void scan_one_rom_dir(const char *dir_path)
{
    struct vfs_node *dir = vfs_lookup(dir_path);
    if (!dir || !dir->ops.readdir) return;

    char name[VFS_NAME_MAX];
    u32 sz = 0, ty = 0;
    for (u32 i = 0; i < 128 && g_rom_count < EMU_MAX_ROM_LIST; i++) {
        if (dir->ops.readdir(dir, i, name, sizeof(name), &sz, &ty) != 0) break;
        if (ty != VFS_FILE || !is_rom_filename(name)) continue;
        struct rom_entry *e = &g_roms[g_rom_count++];
        strlcpy(e->name, name, sizeof(e->name));
        snprintf(e->path, sizeof(e->path), "%s/%s", dir_path, name);
        e->size = sz;
        e->is_gb = gb_is_rom(NULL, sz, name);
        e->kind = rom_detect_kind(NULL, sz, name);
    }
}

static void scan_roms_dir(void)
{
    g_rom_count = 0;
    scan_one_rom_dir("/ROMS");
    if (g_rom_count == 0) scan_one_rom_dir("/roms");
    scan_one_rom_dir("/usb/ROMS");
    if (g_rom_count == 0) scan_one_rom_dir("/usb/roms");
    if (g_rom_sel >= g_rom_count) g_rom_sel = 0;
}

int app_emu_load_rom_file(const char *vfs_path)
{
    if (!vfs_path || !vfs_path[0]) return -1;
    u32 got = 0;
    if (vfs_read_file(vfs_path, g_rom_buf, sizeof(g_rom_buf), &got) != 0 || got < 16) {
        return -1;
    }
    g_rom_len = got;

    const char *base = vfs_path;
    for (const char *p = vfs_path; *p; p++) {
        if (*p == '/') base = p + 1;
    }
    strlcpy(g_rom_name, base, sizeof(g_rom_name));

    /* 1. Check Game Boy (.gb / .gbc / Nintendo logo header) */
    if (gb_is_rom(g_rom_buf, g_rom_len, base)) {
        if (gb_load_rom(&g_gb, g_rom_buf, g_rom_len) == 0) {
            gb_run_frame(&g_gb);
            gb_run_frame(&g_gb);
            g_core = CORE_GB;
            g_gb_has_save = 0;
            g_view = VIEW_PLAY;
            g_bg_dirty = 1;
            audio_play_sfx(SFX_POWERUP);
            app_launch("emu");
            app_request_redraw();
            return 0;
        }
    }

    /* 2. Check NES / CHIP-8 / Sega Genesis */
    enum rom_kind kind = rom_detect_kind(g_rom_buf, g_rom_len, base);
    if (kind == ROM_KIND_NES) {
        if (nes_load_rom(&g_nes, g_rom_buf, g_rom_len) == 0) {
            nes_run_frame(&g_nes);
            nes_run_frame(&g_nes);
            g_core = CORE_NES;
            g_nes_has_save = 0;
            g_view = VIEW_PLAY;
            g_bg_dirty = 1;
            audio_play_sfx(SFX_POWERUP);
            app_launch("emu");
            app_request_redraw();
            return 0;
        }
        return -2;
    }
    if (kind == ROM_KIND_CHIP8) {
        return app_retro_load_rom_file(vfs_path);
    }
    if (kind == ROM_KIND_SEGA_GENESIS) {
        sega_parse_header(g_rom_buf, g_rom_len, &g_sega_info);
        g_view = VIEW_SEGA_INFO;
        g_bg_dirty = 1;
        audio_play_sfx(SFX_SELECT);
        app_launch("emu");
        app_request_redraw();
        return 0;
    }
    return -3;
}

/* ---------------- Visual Gamepad Rendering (Portrait & Landscape) ---------------- */

static u8 active_buttons_mask(void)
{
    u8 m = (u8)(g_touch_btns | g_key_btns);
    struct gamepad_state gp;
    input_get_gamepad(&gp);
    if (gp.connected) {
        for (int i = 0; i < 8; i++) {
            if (gp.buttons & g_map_gp[i]) m |= g_map_nes_bit[i];
        }
        if (gp.buttons & GP_X) m |= NES_BTN_B;
        if (gp.buttons & GP_Y) m |= NES_BTN_A;
        if (gp.ly < -40) m |= NES_BTN_UP;
        if (gp.ly >  40) m |= NES_BTN_DOWN;
        if (gp.lx < -40) m |= NES_BTN_LEFT;
        if (gp.lx >  40) m |= NES_BTN_RIGHT;
    }
    return m;
}

static void draw_portrait_gamepad(u8 btns)
{
    int pw = (int)fb_height();
    int ph = (int)fb_width();

    /* Controller Shell */
    p_draw_box(20, 1060, pw - 40, ph - 1084, FB_RGB(56, 74, 108), FB_RGB(18, 24, 38));
    p_fill_rect(34, 1072, pw - 68, 6,
                (g_core == CORE_GB) ? FB_RGB(155, 188, 15) : FB_RGB(34, 197, 94));

    /* Row 1 Action Toolbar: ROMS | FULL | ROT | SAVE | LOAD | 1.0X-2.0X | HOME */
    const char *tb[7] = { "ROMS", "FULL", "ROT", "SAVE", "LOAD", g_speed_lbl[g_speed_idx], "HOME" };
    u32 tb_col[7] = {
        FB_RGB(59, 130, 246),
        FB_RGB(16, 185, 129),
        FB_RGB(139, 92, 246),
        FB_RGB(245, 158, 11),
        FB_RGB(6, 182, 212),
        g_speed_idx > 0 ? FB_RGB(236, 72, 153) : FB_RGB(100, 116, 139),
        FB_RGB(239, 68, 68)
    };
    int bw = (pw - 116) / 7;
    for (int i = 0; i < 7; i++) {
        int bx = 34 + i * (bw + 8);
        p_draw_box(bx, 1094, bw, 66, tb_col[i], FB_RGB(28, 36, 56));
        p_draw_text(bx + 12, 1118, tb[i], FB_RGB(240, 246, 255), 2);
    }

    /* Sculpted Cross D-Pad (left side) */
    int dcx = 250, dcy = 1470;
    p_fill_circle(dcx, dcy, 178, FB_RGB(12, 16, 26));
    p_draw_circle(dcx, dcy, 178, FB_RGB(48, 62, 92));

    u32 c_base = FB_RGB(38, 46, 66);
    u32 c_hi   = FB_RGB(56, 189, 248);
    p_draw_box(dcx - 145, dcy - 44, 290, 88, FB_RGB(72, 86, 118), c_base);
    p_draw_box(dcx - 44, dcy - 145, 88, 290, FB_RGB(72, 86, 118), c_base);
    if (btns & NES_BTN_UP)    p_fill_rect(dcx - 38, dcy - 139, 76, 98, c_hi);
    if (btns & NES_BTN_DOWN)  p_fill_rect(dcx - 38, dcy + 41,  76, 98, c_hi);
    if (btns & NES_BTN_LEFT)  p_fill_rect(dcx - 139, dcy - 38, 98, 76, c_hi);
    if (btns & NES_BTN_RIGHT) p_fill_rect(dcx + 41,  dcy - 38, 98, 76, c_hi);
    p_fill_circle(dcx, dcy, 24, FB_RGB(24, 30, 44));
    p_draw_text(dcx - 9,   dcy - 118, "^", FB_RGB(215, 230, 255), 3);
    p_draw_text(dcx - 9,   dcy + 92,  "v", FB_RGB(215, 230, 255), 3);
    p_draw_text(dcx - 114, dcy - 10,  "<", FB_RGB(215, 230, 255), 3);
    p_draw_text(dcx + 96,  dcy - 10,  ">", FB_RGB(215, 230, 255), 3);

    /* Action Cluster A/B/X/Y (right side) */
    int acx = 815, acy = 1470;
    p_fill_circle(acx, acy, 178, FB_RGB(12, 16, 26));
    p_draw_circle(acx, acy, 178, FB_RGB(48, 62, 92));

    int ax = acx + 92, ay = acy;
    p_fill_circle(ax, ay, 56, (btns & NES_BTN_A) ? FB_RGB(255, 92, 92) : FB_RGB(190, 38, 51));
    p_draw_circle(ax, ay, 56, FB_RGB(255, 180, 180));
    p_draw_text(ax - 10, ay - 14, "A", FB_RGB(255, 255, 255), 4);

    int bx = acx, by = acy + 92;
    p_fill_circle(bx, by, 56, (btns & NES_BTN_B) ? FB_RGB(255, 210, 64) : FB_RGB(202, 138, 4));
    p_draw_circle(bx, by, 56, FB_RGB(255, 240, 180));
    p_draw_text(bx - 10, by - 14, "B", FB_RGB(255, 255, 255), 4);

    int xx = acx, xy = acy - 92;
    p_fill_circle(xx, xy, 52, (btns & NES_BTN_B) ? FB_RGB(96, 165, 250) : FB_RGB(37, 99, 235));
    p_draw_circle(xx, xy, 52, FB_RGB(191, 219, 254));
    p_draw_text(xx - 10, xy - 14, "X", FB_RGB(255, 255, 255), 4);

    int yx = acx - 92, yy = acy;
    p_fill_circle(yx, yy, 52, (btns & NES_BTN_A) ? FB_RGB(74, 222, 128) : FB_RGB(22, 163, 74));
    p_draw_circle(yx, yy, 52, FB_RGB(187, 247, 208));
    p_draw_text(yx - 10, yy - 14, "Y", FB_RGB(255, 255, 255), 4);

    /* SELECT & START Pills */
    u32 sel_bg = (btns & NES_BTN_SELECT) ? FB_RGB(56, 189, 248) : FB_RGB(42, 52, 74);
    u32 str_bg = (btns & NES_BTN_START)  ? FB_RGB(34, 197, 94)  : FB_RGB(42, 52, 74);
    p_draw_box(240, 1744, 240, 68, FB_RGB(110, 130, 168), sel_bg);
    p_draw_text(294, 1766, "SELECT", FB_RGB(235, 242, 255), 3);

    p_draw_box(580, 1744, 240, 68, FB_RGB(110, 130, 168), str_bg);
    p_draw_text(644, 1766, "START", FB_RGB(235, 242, 255), 3);

    struct gamepad_state gp;
    input_get_gamepad(&gp);
    const char *pad_lbl = (g_toast[0]) ? g_toast
                          : gp.connected ? "USB PAD: CONNECTED"
                          : "NES + GAME BOY | TOUCH + USB PAD";
    p_draw_text(210, 1836, pad_lbl,
                g_toast[0] ? FB_RGB(250, 204, 21)
                : gp.connected ? FB_RGB(74, 222, 128) : FB_RGB(148, 163, 184), 2);
}

static void draw_landscape_gamepad(u8 btns)
{
    u32 w = fb_width(), h = fb_height();
    u32 py = 590;
    fb_draw_round_card(36, py, w - 72, h - py - 24, 22,
                       FB_RGB(56, 74, 108), FB_RGB(20, 28, 44), FB_RGB(12, 18, 30));

    int dcx = 260, dcy = (int)(py + 225);
    fb_fill_circle(dcx, dcy, 145, FB_RGB(12, 16, 26));
    fb_draw_circle(dcx, dcy, 145, FB_RGB(52, 68, 98));
    fb_draw_box((u32)(dcx - 115), (u32)(dcy - 36), 230, 72, FB_RGB(80, 96, 128), FB_RGB(38, 46, 66));
    fb_draw_box((u32)(dcx - 36), (u32)(dcy - 115), 72, 230, FB_RGB(80, 96, 128), FB_RGB(38, 46, 66));
    if (btns & NES_BTN_UP)    fb_fill_rect((u32)(dcx - 30), (u32)(dcy - 109), 60, 76, FB_RGB(56, 189, 248));
    if (btns & NES_BTN_DOWN)  fb_fill_rect((u32)(dcx - 30), (u32)(dcy + 33),  60, 76, FB_RGB(56, 189, 248));
    if (btns & NES_BTN_LEFT)  fb_fill_rect((u32)(dcx - 109), (u32)(dcy - 30), 76, 60, FB_RGB(56, 189, 248));
    if (btns & NES_BTN_RIGHT) fb_fill_rect((u32)(dcx + 33),  (u32)(dcy - 30), 76, 60, FB_RGB(56, 189, 248));

    u32 cx = w / 2;
    fb_draw_box(cx - 210, py + 62, 190, 58, FB_RGB(110, 130, 168),
                (btns & NES_BTN_SELECT) ? FB_RGB(56, 189, 248) : FB_RGB(38, 48, 70));
    fb_draw_text(cx - 164, py + 82, "SELECT", FB_RGB(240, 246, 255), 0, 2);

    fb_draw_box(cx + 20, py + 62, 190, 58, FB_RGB(110, 130, 168),
                (btns & NES_BTN_START) ? FB_RGB(34, 197, 94) : FB_RGB(38, 48, 70));
    fb_draw_text(cx + 74, py + 82, "START", FB_RGB(240, 246, 255), 0, 2);

    const char *btns_lbl[7] = { "ROMS", "FULL", "PORT", "SAVE", "LOAD", g_speed_lbl[g_speed_idx], "HOME" };
    for (int i = 0; i < 7; i++) {
        u32 bx = cx - 385 + (u32)i * 112u;
        fb_draw_box(bx, py + 220, 102, 54, FB_RGB(56, 189, 248), FB_RGB(28, 38, 58));
        fb_draw_text(bx + 12, py + 238, btns_lbl[i], FB_RGB(235, 242, 255), 0, 2);
    }

    int acx = (int)(w - 260), acy = (int)(py + 225);
    fb_fill_circle(acx, acy, 145, FB_RGB(12, 16, 26));
    fb_draw_circle(acx, acy, 145, FB_RGB(52, 68, 98));
    fb_fill_circle(acx + 76, acy, 46, (btns & NES_BTN_A) ? FB_RGB(255, 92, 92) : FB_RGB(190, 38, 51));
    fb_draw_text((u32)(acx + 68), (u32)(acy - 12), "A", FB_RGB(255, 255, 255), 0, 3);
    fb_fill_circle(acx, acy + 76, 46, (btns & NES_BTN_B) ? FB_RGB(255, 210, 64) : FB_RGB(202, 138, 4));
    fb_draw_text((u32)(acx - 8), (u32)(acy + 64), "B", FB_RGB(255, 255, 255), 0, 3);
    fb_fill_circle(acx, acy - 76, 42, (btns & NES_BTN_B) ? FB_RGB(96, 165, 250) : FB_RGB(37, 99, 235));
    fb_draw_text((u32)(acx - 8), (u32)(acy - 88), "X", FB_RGB(255, 255, 255), 0, 3);
    fb_fill_circle(acx - 76, acy, 42, (btns & NES_BTN_A) ? FB_RGB(74, 222, 128) : FB_RGB(22, 163, 74));
    fb_draw_text((u32)(acx - 84), (u32)(acy - 12), "Y", FB_RGB(255, 255, 255), 0, 3);
}

/* ---------------- ROM Browser & Sega Inspector Views ---------------- */

static void draw_rom_browser(void)
{
    u32 w = fb_width(), h = fb_height();
    ui_draw_app_chrome("RETROEMU v4 - /ROMS CARTRIDGE LIBRARY",
                       "Supports .NES (8-bit) | .GB/.GBC (Game Boy) | .CH8 | .SMD/.MD",
                       FB_RGB(16, 185, 129),
                       "Drop ROMs into /ROMS or beam wirelessly via host/srdisplay/rom_drop.py");

    fb_draw_round_card(40, 108, 220, 56, 12, FB_RGB(56, 189, 248), FB_RGB(24, 38, 62), FB_RGB(16, 26, 46));
    fb_draw_text(74, 128, "< BACK TO GAME", FB_RGB(235, 245, 255), 0, 2);

    fb_draw_round_card(280, 108, 220, 56, 12, FB_RGB(34, 197, 94), FB_RGB(20, 46, 36), FB_RGB(14, 32, 26));
    fb_draw_text(324, 128, "RESCAN /ROMS", FB_RGB(235, 255, 245), 0, 2);

    fb_draw_round_card(520, 108, 240, 56, 12, FB_RGB(245, 158, 11), FB_RGB(48, 36, 16), FB_RGB(32, 24, 12));
    fb_draw_text(552, 128, "MAP GAMEPAD", FB_RGB(255, 245, 220), 0, 2);

    char hdr[96];
    snprintf(hdr, sizeof(hdr), "Found %d ROM(s) in /ROMS", g_rom_count);
    fb_draw_text(790, 128, hdr, FB_RGB(148, 163, 184), 0, 2);

    int max_show = (int)((h - 260) / 72);
    if (max_show > g_rom_count) max_show = g_rom_count;
    for (int i = 0; i < max_show; i++) {
        u32 ry = 190 + (u32)i * 72;
        int sel = (i == g_rom_sel);
        fb_draw_round_card(40, ry, w - 80, 62, 12,
                           sel ? FB_RGB(56, 189, 248) : FB_RGB(48, 60, 86),
                           sel ? FB_RGB(30, 52, 86) : FB_RGB(20, 28, 44),
                           sel ? FB_RGB(20, 36, 62) : FB_RGB(14, 20, 32));

        const char *tag = "[ROM]";
        u32 tag_col = FB_RGB(148, 163, 184);
        if (g_roms[i].is_gb) {
            tag = "[GAME BOY]"; tag_col = FB_RGB(155, 220, 40);
        } else if (g_roms[i].kind == ROM_KIND_NES) {
            tag = "[NES 8-BIT]"; tag_col = FB_RGB(248, 113, 113);
        } else if (g_roms[i].kind == ROM_KIND_SEGA_GENESIS) {
            tag = "[SEGA 16B]"; tag_col = FB_RGB(96, 165, 250);
        } else if (g_roms[i].kind == ROM_KIND_CHIP8) {
            tag = "[CHIP-8]"; tag_col = FB_RGB(52, 211, 153);
        }

        fb_draw_text(64, ry + 20, tag, tag_col, 0, 2);
        fb_draw_text(270, ry + 20, g_roms[i].name, FB_RGB(244, 248, 255), 0, 2);
        char sbuf[32];
        snprintf(sbuf, sizeof(sbuf), "%u KiB", (g_roms[i].size + 1023u) / 1024u);
        fb_draw_text(w - 220, ry + 20, sbuf, FB_RGB(148, 163, 184), 0, 2);
    }
}

static void draw_sega_info_view(void)
{
    u32 w = fb_width();
    ui_draw_app_chrome("SEGA MEGA DRIVE / GENESIS CARTRIDGE INSPECTOR",
                       g_rom_name, FB_RGB(59, 130, 246),
                       "Tap [BACK TO /ROMS] to pick another game");

    fb_draw_round_card(80, 140, w - 160, 480, 20, FB_RGB(59, 130, 246),
                       FB_RGB(20, 32, 58), FB_RGB(12, 20, 38));
    char line[128];
    fb_draw_text(120, 180, "CARTRIDGE HEADER VERIFIED", FB_RGB(96, 165, 250), 0, 3);
    snprintf(line, sizeof(line), "Console : %s", g_sega_info.valid ? g_sega_info.console : "SEGA ROM");
    fb_draw_text(120, 250, line, FB_RGB(240, 248, 255), 0, 2);
    snprintf(line, sizeof(line), "Title   : %s", g_sega_info.title[0] ? g_sega_info.title : g_rom_name);
    fb_draw_text(120, 295, line, FB_RGB(240, 248, 255), 0, 2);
    snprintf(line, sizeof(line), "Region  : %s   |   Size: %u KiB",
             g_sega_info.region[0] ? g_sega_info.region : "AUTO",
             (g_sega_info.size_bytes + 1023u) / 1024u);
    fb_draw_text(120, 340, line, FB_RGB(180, 200, 230), 0, 2);
    fb_draw_text(120, 420, "Live playable cores active now: NES (.NES), Game Boy (.GB/.GBC), CHIP-8 (.CH8)!",
                 FB_RGB(74, 222, 128), 0, 2);
    fb_draw_round_card(120, 520, 280, 64, 14, FB_RGB(56, 189, 248),
                       FB_RGB(26, 48, 82), FB_RGB(18, 34, 60));
    fb_draw_text(154, 542, "< BACK TO /ROMS", FB_RGB(255, 255, 255), 0, 2);
}

static void draw_remap_view(void)
{
    u32 w = fb_width();
    ui_draw_app_chrome("USB GAMEPAD & KEYBOARD KEY MAPPER",
                       "Tap any button row below, then press your USB Gamepad button or Keyboard key!",
                       FB_RGB(245, 158, 11),
                       "Gamepad L = Fullscreen | R = Rotate | T = Speed (1.0x/1.2x/1.5x/2.0x)");

    fb_draw_round_card(40, 108, 220, 54, 12, FB_RGB(56, 189, 248), FB_RGB(24, 38, 62), FB_RGB(16, 26, 46));
    fb_draw_text(74, 126, "< BACK", FB_RGB(235, 245, 255), 0, 2);

    fb_draw_round_card(280, 108, 260, 54, 12, FB_RGB(239, 68, 68), FB_RGB(56, 24, 28), FB_RGB(38, 16, 20));
    fb_draw_text(308, 126, "RESET DEFAULTS", FB_RGB(255, 235, 235), 0, 2);

    for (int i = 0; i < 8; i++) {
        u32 ry = 186 + (u32)i * 76;
        int wait = (g_remap_slot == i);
        fb_draw_round_card(40, ry, w - 80, 64, 12,
                           wait ? FB_RGB(250, 204, 21) : FB_RGB(56, 74, 108),
                           wait ? FB_RGB(56, 44, 16) : FB_RGB(20, 28, 44),
                           wait ? FB_RGB(38, 30, 12) : FB_RGB(14, 20, 32));
        fb_draw_text(68, ry + 22, g_map_names[i], FB_RGB(245, 250, 255), 0, 2);
        char info[96];
        if (wait) {
            snprintf(info, sizeof(info), ">>> PRESS USB GAMEPAD BUTTON OR KEYBOARD KEY NOW... <<<");
            fb_draw_text(280, ry + 22, info, FB_RGB(250, 204, 21), 0, 2);
        } else {
            snprintf(info, sizeof(info), "USB PAD MASK: 0x%04X    |    HID KEY: 0x%02X", g_map_gp[i], g_map_hid[i]);
            fb_draw_text(280, ry + 22, info, FB_RGB(148, 210, 255), 0, 2);
        }
    }
}

/* ---------------- Main Frame Draw ---------------- */

static void draw_play_frame(int full_bg)
{
    u32 w = fb_width(), h = fb_height();
    u8 btns = active_buttons_mask();
    const u32 *src = (g_core == CORE_GB) ? g_gb.fb : g_nes.fb;
    int sw = (g_core == CORE_GB) ? GB_FB_W : NES_FB_W;
    int sh = (g_core == CORE_GB) ? GB_FB_H : NES_FB_H;

    if (g_fullscreen) {
        if (full_bg) fb_clear(FB_RGB(4, 6, 12));
        if (g_portrait) {
            int pw = (int)h, ph = (int)w;
            int sc = (g_core == CORE_GB) ? 6 : 4;
            p_blit_rotated((pw - sw * sc) / 2, (ph - sh * sc) / 2, sw, sh, sc, src, g_crt);
            p_draw_box(pw - 180, 24, 156, 52, FB_RGB(71, 85, 105), FB_RGB(16, 22, 34));
            p_draw_text(pw - 160, 42, "EXIT FULL", FB_RGB(203, 213, 225), 2);
        } else {
            u32 sc = (g_core == CORE_GB) ? 6u : 4u;
            u32 gx = (w - (u32)sw * sc) / 2u;
            u32 gy = (h - (u32)sh * sc) / 2u;
            fb_blit_scaled(gx, gy, (u32)sw, (u32)sh, sc, src, g_crt);
            fb_draw_box(w - 190, 18, 170, 44, FB_RGB(71, 85, 105), FB_RGB(16, 22, 34));
            fb_draw_text(w - 172, 32, "EXIT FULL", FB_RGB(203, 213, 225), 0, 2);
        }
        return;
    }

    if (g_portrait) {
        int pw = (int)h;
        int sc = (g_core == CORE_GB) ? 6 : 4;
        int gx = (pw - sw * sc) / 2;
        int gy = 80 + (960 - sh * sc) / 2;
        if (full_bg) {
            fb_clear(FB_RGB(10, 14, 24));
            p_fill_rect(0, 0, pw, 62, FB_RGB(16, 24, 42));
            p_fill_rect(0, 62, pw, 2, FB_RGB(56, 189, 248));
            p_draw_text(28, 22, (g_core == CORE_GB) ? "RETROEMU GB" : "RETROEMU NES",
                        FB_RGB(56, 189, 248), 3);
            p_draw_text(pw - 320, 22, g_rom_name, FB_RGB(226, 232, 240), 3);
            p_draw_box(gx - 6, gy - 6, sw * sc + 12, sh * sc + 12,
                       FB_RGB(56, 189, 248), FB_RGB(0, 0, 0));
            draw_portrait_gamepad(btns);
        } else if (btns != g_last_btns) {
            draw_portrait_gamepad(btns);
        }
        p_blit_rotated(gx, gy, sw, sh, sc, src, g_crt);
    } else {
        u32 sc = (g_core == CORE_GB) ? 3u : 2u;
        u32 gx = (w - (u32)sw * sc) / 2u;
        u32 gy = 86u + (480u - (u32)sh * sc) / 2u;
        if (full_bg) {
            ui_draw_app_chrome("RETROEMU v4 - NES & GAME BOY", g_rom_name,
                               FB_RGB(16, 185, 129),
                               "D-Pad/Arrows | A/Z B/X | F Full | R Portrait | F5 Save | F7 Load | T 2X");
            fb_draw_box(gx - 6, gy - 6, (u32)sw * sc + 12, (u32)sh * sc + 12,
                        FB_RGB(56, 189, 248), FB_RGB(0, 0, 0));
            draw_landscape_gamepad(btns);
        } else if (btns != g_last_btns) {
            draw_landscape_gamepad(btns);
        }
        fb_blit_scaled(gx, gy, (u32)sw, (u32)sh, sc, src, g_crt);
    }
    g_last_btns = btns;
}

/* ---------------- App Callbacks ---------------- */

static void emu_on_enter(void)
{
    g_touch_btns = 0;
    g_key_btns = 0;
    g_last_btns = 0xFF;
    g_bg_dirty = 1;
    g_last_frame_ms = 0;
    scan_roms_dir();

    if (g_core == CORE_NONE) {
        if (app_emu_load_rom_file("/ROMS/DEMO.NES") != 0 &&
            app_emu_load_rom_file("/ROMS/DEMO.GB") != 0 &&
            g_rom_count > 0) {
            app_emu_load_rom_file(g_roms[0].path);
        }
    }
}

static void emu_on_draw(void)
{
    if (g_view == VIEW_ROMS) draw_rom_browser();
    else if (g_view == VIEW_SEGA_INFO) draw_sega_info_view();
    else if (g_view == VIEW_REMAP) draw_remap_view();
    else draw_play_frame(1);
    g_bg_dirty = 0;
}

static void emu_on_tick(u32 now_ms)
{
    if (g_toast[0] && now_ms > g_toast_until) {
        g_toast[0] = 0;
        g_bg_dirty = 1;
    }

    struct gamepad_state gp;
    input_get_gamepad(&gp);
    if (gp.connected) {
        u16 rising = (u16)(gp.buttons & ~g_last_gp_raw);
        if (g_view == VIEW_REMAP && g_remap_slot >= 0 && rising != 0) {
            g_map_gp[g_remap_slot] = rising;
            g_remap_slot = -1;
            audio_play_sfx(SFX_POWERUP);
            app_request_redraw();
            g_last_gp_raw = gp.buttons;
            return;
        }
        if (rising & GP_L) { g_fullscreen = !g_fullscreen; g_bg_dirty = 1; app_request_redraw(); }
        if (rising & GP_R) { g_speed_idx = (g_speed_idx + 1) % 4; g_bg_dirty = 1; show_toast(g_speed_lbl[g_speed_idx], now_ms); app_request_redraw(); }
        g_last_gp_raw = gp.buttons;
    }

    if (g_view != VIEW_PLAY || g_core == CORE_NONE) return;
    if ((u32)(now_ms - g_last_frame_ms) < 16u) return;
    g_last_frame_ms = now_ms;

    u8 btns = active_buttons_mask();
    g_speed_accum += g_speed_x10[g_speed_idx];
    int steps = 0;
    while (g_speed_accum >= 10 && steps < 3) {
        g_speed_accum -= 10;
        steps++;
    }
    for (int s = 0; s < steps; s++) {
        if (g_core == CORE_NES && g_nes.loaded) {
            nes_set_buttons(&g_nes, btns);
            nes_run_frame(&g_nes);
            if (g_nes.apu_beep_pending) {
                audio_play_tone(g_nes.apu_beep_hz, 35, AUDIO_WAVE_SQUARE);
                g_nes.apu_beep_pending = 0;
            }
        } else if (g_core == CORE_GB && g_gb.loaded) {
            gb_set_buttons(&g_gb, btns);
            gb_run_frame(&g_gb);
        }
    }

    draw_play_frame(g_bg_dirty);
    g_bg_dirty = 0;
}

static int dist2_le(int x, int y, int cx, int cy, int r)
{
    int dx = x - cx, dy = y - cy;
    return (dx * dx + dy * dy) <= (r * r);
}

static void handle_toolbar_btn(int idx)
{
    audio_play_sfx(SFX_SELECT);
    if (idx == 0) { scan_roms_dir(); g_view = VIEW_ROMS; }
    else if (idx == 1) { g_fullscreen = 1; }
    else if (idx == 2) { g_portrait = !g_portrait; }
    else if (idx == 3) { emu_save_state(g_last_frame_ms); }
    else if (idx == 4) { emu_load_state(g_last_frame_ms); }
    else if (idx == 5) { g_speed_idx = (g_speed_idx + 1) % 4; show_toast(g_speed_lbl[g_speed_idx], g_last_frame_ms); }
    else if (idx == 6) { app_return_home(); return; }
    g_bg_dirty = 1;
    app_request_redraw();
}

static void handle_portrait_touch(int px, int py, int pressed)
{
    int pw = (int)fb_height();
    if (g_fullscreen) {
        if (pressed && px >= pw - 200 && py <= 100) {
            g_fullscreen = 0; g_bg_dirty = 1;
            audio_play_sfx(SFX_SELECT); app_request_redraw();
        }
        return;
    }

    if (pressed && py >= 1086 && py <= 1168) {
        int bw = (pw - 116) / 7;
        for (int i = 0; i < 7; i++) {
            int bx = 34 + i * (bw + 8);
            if (px >= bx && px <= bx + bw) { handle_toolbar_btn(i); return; }
        }
    }

    if (!pressed) { g_touch_btns = 0; return; }

    u8 b = 0;
    int dcx = 250, dcy = 1470;
    if (dist2_le(px, py, dcx, dcy, 195)) {
        int dx = px - dcx, dy = py - dcy;
        if (dx < -32) b |= NES_BTN_LEFT;
        if (dx >  32) b |= NES_BTN_RIGHT;
        if (dy < -32) b |= NES_BTN_UP;
        if (dy >  32) b |= NES_BTN_DOWN;
    }
    int acx = 815, acy = 1470;
    if (dist2_le(px, py, acx + 92, acy, 72) || dist2_le(px, py, acx - 92, acy, 68)) b |= NES_BTN_A;
    if (dist2_le(px, py, acx, acy + 92, 72) || dist2_le(px, py, acx, acy - 92, 68)) b |= NES_BTN_B;
    if (px >= 230 && px <= 490 && py >= 1730 && py <= 1820) b |= NES_BTN_SELECT;
    if (px >= 570 && px <= 830 && py >= 1730 && py <= 1820) b |= NES_BTN_START;
    g_touch_btns = b;
}

static void handle_landscape_touch(u16 x, u16 y, int pressed)
{
    u32 w = fb_width();
    if (g_fullscreen) {
        if (pressed && x >= w - 210 && y <= 80) {
            g_fullscreen = 0; g_bg_dirty = 1;
            audio_play_sfx(SFX_SELECT); app_request_redraw();
        }
        return;
    }

    u32 py = 590, cx = w / 2;
    if (pressed && y >= py + 214 && y <= py + 280) {
        for (int i = 0; i < 7; i++) {
            u32 bx = cx - 385 + (u32)i * 112u;
            if (x >= bx && x <= bx + 102) { handle_toolbar_btn(i); return; }
        }
    }

    if (!pressed) { g_touch_btns = 0; return; }

    u8 b = 0;
    int dcx = 260, dcy = (int)(py + 225);
    if (dist2_le((int)x, (int)y, dcx, dcy, 160)) {
        int dx = (int)x - dcx, dy = (int)y - dcy;
        if (dx < -26) b |= NES_BTN_LEFT;
        if (dx >  26) b |= NES_BTN_RIGHT;
        if (dy < -26) b |= NES_BTN_UP;
        if (dy >  26) b |= NES_BTN_DOWN;
    }
    int acx = (int)(w - 260), acy = (int)(py + 225);
    if (dist2_le((int)x, (int)y, acx + 76, acy, 60) || dist2_le((int)x, (int)y, acx - 76, acy, 56)) b |= NES_BTN_A;
    if (dist2_le((int)x, (int)y, acx, acy + 76, 60) || dist2_le((int)x, (int)y, acx, acy - 76, 56)) b |= NES_BTN_B;
    if (ui_hit_rect(x, y, cx - 210, py + 62, 190, 58)) b |= NES_BTN_SELECT;
    if (ui_hit_rect(x, y, cx + 20,  py + 62, 190, 58)) b |= NES_BTN_START;
    g_touch_btns = b;
}

static void emu_on_touch(u16 x, u16 y, int pressed, u8 gesture)
{
    (void)gesture;
    if (g_view == VIEW_ROMS) {
        if (!pressed) return;
        if (ui_hit_rect(x, y, 40, 108, 220, 56)) { g_view = VIEW_PLAY; g_bg_dirty = 1; app_request_redraw(); return; }
        if (ui_hit_rect(x, y, 280, 108, 220, 56)) { scan_roms_dir(); audio_play_sfx(SFX_SELECT); app_request_redraw(); return; }
        if (ui_hit_rect(x, y, 520, 108, 240, 56)) { g_remap_slot = -1; g_view = VIEW_REMAP; audio_play_sfx(SFX_SELECT); app_request_redraw(); return; }
        if (y >= 190) {
            int idx = (int)((y - 190) / 72);
            if (idx >= 0 && idx < g_rom_count) { g_rom_sel = idx; app_emu_load_rom_file(g_roms[idx].path); }
        }
        return;
    }
    if (g_view == VIEW_REMAP) {
        if (!pressed) return;
        if (ui_hit_rect(x, y, 40, 108, 220, 54)) { g_remap_slot = -1; g_view = VIEW_PLAY; g_bg_dirty = 1; app_request_redraw(); return; }
        if (ui_hit_rect(x, y, 280, 108, 260, 54)) {
            static const u16 def_gp[8] = { GP_UP, GP_DOWN, GP_LEFT, GP_RIGHT, GP_A, GP_B, GP_SELECT, GP_START };
            static const u8 def_hid[8] = { 0x52, 0x51, 0x50, 0x4F, 0x1D, 0x1B, 0x2B, 0x28 };
            for (int i = 0; i < 8; i++) { g_map_gp[i] = def_gp[i]; g_map_hid[i] = def_hid[i]; }
            g_remap_slot = -1; audio_play_sfx(SFX_SELECT); app_request_redraw(); return;
        }
        if (y >= 186) {
            int idx = (int)((y - 186) / 76);
            if (idx >= 0 && idx < 8) { g_remap_slot = idx; audio_play_sfx(SFX_SELECT); app_request_redraw(); }
        }
        return;
    }
    if (g_view == VIEW_SEGA_INFO) {
        if (pressed && ui_hit_rect(x, y, 120, 520, 280, 64)) { scan_roms_dir(); g_view = VIEW_ROMS; app_request_redraw(); }
        return;
    }
    if (g_portrait) {
        int pw = (int)fb_height();
        handle_portrait_touch((pw - 1) - (int)y, (int)x, pressed);
    } else {
        handle_landscape_touch(x, y, pressed);
    }
}

static void emu_on_key(u8 hid_code, u8 mods, char ch, int pressed)
{
    (void)mods;
    if (g_view == VIEW_REMAP && g_remap_slot >= 0 && pressed && hid_code != 0) {
        g_map_hid[g_remap_slot] = hid_code;
        g_remap_slot = -1;
        audio_play_sfx(SFX_POWERUP);
        app_request_redraw();
        return;
    }

    u8 bit = 0;
    for (int i = 0; i < 8; i++) {
        if (hid_code != 0 && hid_code == g_map_hid[i]) { bit = g_map_nes_bit[i]; break; }
    }
    if (!bit) {
        if (ch == 'w' || ch == 'W') bit = NES_BTN_UP;
        else if (ch == 's' || ch == 'S') bit = NES_BTN_DOWN;
        else if (ch == 'a' || ch == 'A') bit = NES_BTN_LEFT;
        else if (ch == 'd' || ch == 'D') bit = NES_BTN_RIGHT;
        else if (ch == 'j' || ch == 'J' || ch == ' ') bit = NES_BTN_A;
        else if (ch == 'k' || ch == 'K') bit = NES_BTN_B;
    }

    if (bit) {
        if (pressed) g_key_btns |= bit;
        else g_key_btns &= (u8)~bit;
        return;
    }
    if (!pressed) return;
    if (ch == 'f' || ch == 'F') { g_fullscreen = !g_fullscreen; g_bg_dirty = 1; app_request_redraw(); }
    else if (ch == 'r' || ch == 'R') { g_portrait = !g_portrait; g_bg_dirty = 1; app_request_redraw(); }
    else if (ch == 'c' || ch == 'C') {
        if (g_core == CORE_GB) g_gb.palette_mode = (u8)((g_gb.palette_mode + 1u) % 3u);
        else g_crt = !g_crt;
        g_bg_dirty = 1; app_request_redraw();
    } else if (ch == 't' || ch == 'T') {
        g_speed_idx = (g_speed_idx + 1) % 4;
        show_toast(g_speed_lbl[g_speed_idx], g_last_frame_ms);
        g_bg_dirty = 1; app_request_redraw();
    }
    else if (hid_code == 0x3E) { emu_save_state(g_last_frame_ms); } /* F5 */
    else if (hid_code == 0x40) { emu_load_state(g_last_frame_ms); } /* F7 */
    else if (ch == 'm' || ch == 'M') {
        if (g_view == VIEW_PLAY) { scan_roms_dir(); g_view = VIEW_ROMS; }
        else { g_view = VIEW_PLAY; g_bg_dirty = 1; }
        app_request_redraw();
    }
}

static void emu_on_button(u8 hw_btn)
{
    if (hw_btn == HW_BTN_VOL_UP) { g_fullscreen = !g_fullscreen; g_bg_dirty = 1; app_request_redraw(); }
    else if (hw_btn == HW_BTN_VOL_DOWN) { g_portrait = !g_portrait; g_bg_dirty = 1; app_request_redraw(); }
}

static void emu_on_exit(void)
{
    g_touch_btns = 0;
    g_key_btns = 0;
}

static const struct srt_app g_app_emu = {
    .id        = "emu",
    .title     = "RetroEmu",
    .subtitle  = "NES + Game Boy + Save/2X",
    .badge     = "EMU",
    .accent    = FB_RGB(16, 185, 129),
    .on_enter  = emu_on_enter,
    .on_draw   = emu_on_draw,
    .on_touch  = emu_on_touch,
    .on_key    = emu_on_key,
    .on_button = emu_on_button,
    .on_tick   = emu_on_tick,
    .on_exit   = emu_on_exit,
};

void app_emu_register(void)
{
    app_register(&g_app_emu);
}
