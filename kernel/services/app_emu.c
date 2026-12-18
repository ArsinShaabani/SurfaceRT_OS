/*
 * SurfaceRT_OS - RetroEmu: Portrait Handheld NES / ROM Emulator
 *
 * Features:
 *   - Default Portrait Handheld mode (hold Surface 2 upright, Windows logo at bottom):
 *       * Top half: live 256x240 NES viewport scaled 4x (1024x960) with optional CRT scanlines
 *       * Bottom half: sculpted graphical Gamepad (Cross D-Pad, SELECT/START, glowing A/B/X/Y)
 *   - 1-tap [ROT 90] switch between True Portrait (90 deg CW) and Landscape Split mode
 *   - 1-tap [FULL] Fullscreen mode (hides gamepad, scales game 4x centered on 1920x1080)
 *   - Simultaneous Touch Gamepad + USB Gamepad (Xbox 360/HID) + Keyboard / Type Cover
 *   - Built-in /ROMS Cartridge Browser (.nes, .rom, .ch8, .smd, .md, .bin)
 *   - Real MOS 6502 + 2C02 PPU NES core + Sega Mega Drive / Genesis ROM header inspector
 */
#include <srtos/app.h>
#include <srtos/nes.h>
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
};

struct rom_entry {
    char name[48];
    char path[96];
    u32 size;
    enum rom_kind kind;
};

static struct nes_sys g_nes;
static u8 g_rom_buf[EMU_MAX_ROM_BYTES];
static u32 g_rom_len = 0;
static char g_rom_name[64] = "DEMO.NES";
static struct sega_rom_info g_sega_info;

static struct rom_entry g_roms[EMU_MAX_ROM_LIST];
static int g_rom_count = 0;
static int g_rom_sel = 0;

static enum emu_view g_view = VIEW_PLAY;
static int g_portrait = 1;       /* 1 = True Portrait (game top, gamepad bottom), 0 = Landscape Split */
static int g_fullscreen = 0;     /* 1 = Fullscreen (hides on-screen gamepad) */
static int g_crt = 1;            /* 1 = Retro CRT scanlines */
static u8 g_touch_btns = 0;      /* NES_BTN_* held by touch */
static u8 g_key_btns = 0;        /* NES_BTN_* held by keyboard */
static u8 g_last_btns = 0;
static u16 g_last_gp_raw = 0;
static u32 g_last_frame_ms = 0;
static int g_bg_dirty = 1;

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

/* ---------------- Portrait 90 deg CW Drawing Primitives ----------------
 * Logical Portrait canvas: PW = fb_height() (1080), PH = fb_width() (1920)
 * Physical mapping (Surface 2 held vertically, Windows button at bottom):
 *   fx = py
 *   fy = (H - 1) - px
 */

static inline void p_putpixel(int px, int py, u32 col)
{
    int pw = (int)fb_height();
    int ph = (int)fb_width();
    if (px < 0 || py < 0 || px >= pw || py >= ph) return;
    fb_putpixel((u32)py, (u32)(pw - 1 - px), col);
}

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
    /* In physical coords: fx in [y0, y1), fy in [pw - x1, pw - x0) */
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
    /* Circle is invariant under 90 deg rotation! */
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

/* Fast 90 deg CW rotated integer-scaled blit of NES 256x240 into Portrait (px, py) */
static void p_blit_nes(int dst_px, int dst_py, int scale, const u32 *src, int crt)
{
    struct fb_surface *fb = fb_get();
    if (!fb || !fb->pixels || !src || scale < 1) return;
    int pw = (int)fb->height;
    int ph = (int)fb->width;
    u32 stride = fb->stride;
    u32 *dst = fb->pixels;

    for (int sy = 0; sy < NES_FB_H; sy++) {
        int py0 = dst_py + sy * scale;
        if (py0 >= ph) break;
        const u32 *srow = src + sy * NES_FB_W;

        for (int sx = 0; sx < NES_FB_W; sx++) {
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

/* ---------------- /ROMS Directory Scanner & Loader ---------------- */

static int is_rom_filename(const char *name)
{
    if (!name) return 0;
    size_t n = strlen(name);
    if (n < 4) return 0;
    const char *e = name + n - 4;
    /* Case-insensitive check for .nes .rom .ch8 .smd .bin .gen .md */
    char low[5];
    for (int i = 0; i < 4; i++) {
        char c = e[i];
        low[i] = (c >= 'A' && c <= 'Z') ? (char)(c + ('a' - 'A')) : c;
    }
    low[4] = 0;
    if (strcmp(low, ".nes") == 0 || strcmp(low, ".rom") == 0 ||
        strcmp(low, ".ch8") == 0 || strcmp(low, ".smd") == 0 ||
        strcmp(low, ".bin") == 0 || strcmp(low, ".gen") == 0) {
        return 1;
    }
    if (n >= 3) {
        char c1 = name[n - 2], c2 = name[n - 1];
        if (c1 >= 'A' && c1 <= 'Z') c1 = (char)(c1 + ('a' - 'A'));
        if (c2 >= 'A' && c2 <= 'Z') c2 = (char)(c2 + ('a' - 'A'));
        if (name[n - 3] == '.' && c1 == 'm' && c2 == 'd') return 1;
    }
    return 0;
}

static void scan_roms_dir(void)
{
    g_rom_count = 0;
    struct vfs_node *dir = vfs_lookup("/ROMS");
    if (!dir) dir = vfs_lookup("/roms");
    if (!dir || !dir->ops.readdir) return;

    char name[VFS_NAME_MAX];
    u32 sz = 0, ty = 0;
    for (u32 i = 0; i < 128 && g_rom_count < EMU_MAX_ROM_LIST; i++) {
        if (dir->ops.readdir(dir, i, name, sizeof(name), &sz, &ty) != 0)
            break;
        if (ty != VFS_FILE || !is_rom_filename(name))
            continue;
        struct rom_entry *e = &g_roms[g_rom_count++];
        strncpy(e->name, name, sizeof(e->name) - 1);
        e->name[sizeof(e->name) - 1] = 0;
        snprintf(e->path, sizeof(e->path), "/ROMS/%s", name);
        e->size = sz;
        e->kind = rom_detect_kind(NULL, sz, name);
    }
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

    /* Extract basename */
    const char *base = vfs_path;
    for (const char *p = vfs_path; *p; p++) {
        if (*p == '/') base = p + 1;
    }
    strncpy(g_rom_name, base, sizeof(g_rom_name) - 1);
    g_rom_name[sizeof(g_rom_name) - 1] = 0;

    enum rom_kind kind = rom_detect_kind(g_rom_buf, g_rom_len, base);
    if (kind == ROM_KIND_NES) {
        if (nes_load_rom(&g_nes, g_rom_buf, g_rom_len) == 0) {
            /* Warm up 2 frames so palette & nametable are ready immediately */
            nes_run_frame(&g_nes);
            nes_run_frame(&g_nes);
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
        if (gp.buttons & GP_UP)     m |= NES_BTN_UP;
        if (gp.buttons & GP_DOWN)   m |= NES_BTN_DOWN;
        if (gp.buttons & GP_LEFT)   m |= NES_BTN_LEFT;
        if (gp.buttons & GP_RIGHT)  m |= NES_BTN_RIGHT;
        if (gp.buttons & GP_A)      m |= NES_BTN_A;
        if (gp.buttons & GP_B)      m |= NES_BTN_B;
        if (gp.buttons & GP_X)      m |= NES_BTN_B;
        if (gp.buttons & GP_Y)      m |= NES_BTN_A;
        if (gp.buttons & GP_START)  m |= NES_BTN_START;
        if (gp.buttons & GP_SELECT) m |= NES_BTN_SELECT;
        if (gp.ly < -40) m |= NES_BTN_UP;
        if (gp.ly >  40) m |= NES_BTN_DOWN;
        if (gp.lx < -40) m |= NES_BTN_LEFT;
        if (gp.lx >  40) m |= NES_BTN_RIGHT;
    }
    return m;
}

/* Portrait Layout Constants (PW = 1080, PH = 1920)
 *   Top Bar:     y = 0..64
 *   Game Screen: y = 76..1036 (1024 x 960 = 4x NES 256x240, x = 28..1052)
 *   Gamepad:     y = 1060..1890 (metallic handheld shell)
 *     - Toolbar: y = 1084..1156 (ROMS, FULL, ROT, CRT, HOME)
 *     - D-Pad:   center (240, 1490), arm 180x76
 *     - A/B/X/Y: center (825, 1490), radius 56
 *     - SEL/STR: y = 1740..1810
 */
static void draw_portrait_gamepad(u8 btns)
{
    int pw = (int)fb_height();
    int ph = (int)fb_width();

    /* Controller Shell */
    p_draw_box(20, 1060, pw - 40, ph - 1084, FB_RGB(56, 74, 108), FB_RGB(18, 24, 38));
    p_fill_rect(34, 1072, pw - 68, 6, FB_RGB(34, 197, 94)); /* Accent LED bar */

    /* Mini Action Toolbar inside top of gamepad shell */
    const char *tb[5] = { "ROMS", "FULL", "ROT", g_crt ? "CRT+" : "CRT-", "HOME" };
    u32 tb_col[5] = {
        FB_RGB(59, 130, 246),
        FB_RGB(16, 185, 129),
        FB_RGB(139, 92, 246),
        FB_RGB(245, 158, 11),
        FB_RGB(239, 68, 68)
    };
    int bw = (pw - 120) / 5;
    for (int i = 0; i < 5; i++) {
        int bx = 40 + i * (bw + 10);
        p_draw_box(bx, 1094, bw, 68, tb_col[i], FB_RGB(28, 36, 56));
        p_draw_text(bx + 26, 1118, tb[i], FB_RGB(240, 246, 255), 3);
    }

    /* Sculpted Cross D-Pad (left side) */
    int dcx = 250, dcy = 1470;
    p_fill_circle(dcx, dcy, 178, FB_RGB(12, 16, 26));
    p_draw_circle(dcx, dcy, 178, FB_RGB(48, 62, 92));

    u32 c_base = FB_RGB(38, 46, 66);
    u32 c_hi   = FB_RGB(56, 189, 248);
    /* Horizontal bar */
    p_draw_box(dcx - 145, dcy - 44, 290, 88, FB_RGB(72, 86, 118), c_base);
    /* Vertical bar */
    p_draw_box(dcx - 44, dcy - 145, 88, 290, FB_RGB(72, 86, 118), c_base);
    /* Active direction highlights */
    if (btns & NES_BTN_UP)    p_fill_rect(dcx - 38, dcy - 139, 76, 98, c_hi);
    if (btns & NES_BTN_DOWN)  p_fill_rect(dcx - 38, dcy + 41,  76, 98, c_hi);
    if (btns & NES_BTN_LEFT)  p_fill_rect(dcx - 139, dcy - 38, 98, 76, c_hi);
    if (btns & NES_BTN_RIGHT) p_fill_rect(dcx + 41,  dcy - 38, 98, 76, c_hi);
    /* Center pivot dimple */
    p_fill_circle(dcx, dcy, 24, FB_RGB(24, 30, 44));
    p_draw_text(dcx - 9,  dcy - 118, "^", FB_RGB(215, 230, 255), 3);
    p_draw_text(dcx - 9,  dcy + 92,  "v", FB_RGB(215, 230, 255), 3);
    p_draw_text(dcx - 114, dcy - 10, "<", FB_RGB(215, 230, 255), 3);
    p_draw_text(dcx + 96,  dcy - 10, ">", FB_RGB(215, 230, 255), 3);

    /* Action Cluster A/B/X/Y (right side) */
    int acx = 815, acy = 1470;
    p_fill_circle(acx, acy, 178, FB_RGB(12, 16, 26));
    p_draw_circle(acx, acy, 178, FB_RGB(48, 62, 92));

    /* A (Right - Crimson/Red) */
    int ax = acx + 92, ay = acy;
    p_fill_circle(ax, ay, 56, (btns & NES_BTN_A) ? FB_RGB(255, 92, 92) : FB_RGB(190, 38, 51));
    p_draw_circle(ax, ay, 56, FB_RGB(255, 180, 180));
    p_draw_text(ax - 10, ay - 14, "A", FB_RGB(255, 255, 255), 4);

    /* B (Bottom - Amber/Gold) */
    int bx = acx, by = acy + 92;
    p_fill_circle(bx, by, 56, (btns & NES_BTN_B) ? FB_RGB(255, 210, 64) : FB_RGB(202, 138, 4));
    p_draw_circle(bx, by, 56, FB_RGB(255, 240, 180));
    p_draw_text(bx - 10, by - 14, "B", FB_RGB(255, 255, 255), 4);

    /* X (Top - Cobalt Blue -> Turbo/B) */
    int xx = acx, xy = acy - 92;
    p_fill_circle(xx, xy, 52, (btns & NES_BTN_B) ? FB_RGB(96, 165, 250) : FB_RGB(37, 99, 235));
    p_draw_circle(xx, xy, 52, FB_RGB(191, 219, 254));
    p_draw_text(xx - 10, xy - 14, "X", FB_RGB(255, 255, 255), 4);

    /* Y (Left - Emerald Green -> A) */
    int yx = acx - 92, yy = acy;
    p_fill_circle(yx, yy, 52, (btns & NES_BTN_A) ? FB_RGB(74, 222, 128) : FB_RGB(22, 163, 74));
    p_draw_circle(yx, yy, 52, FB_RGB(187, 247, 208));
    p_draw_text(yx - 10, yy - 14, "Y", FB_RGB(255, 255, 255), 4);

    /* SELECT & START Pills (bottom center) */
    u32 sel_bg = (btns & NES_BTN_SELECT) ? FB_RGB(56, 189, 248) : FB_RGB(42, 52, 74);
    u32 str_bg = (btns & NES_BTN_START)  ? FB_RGB(34, 197, 94)  : FB_RGB(42, 52, 74);
    p_draw_box(240, 1744, 240, 68, FB_RGB(110, 130, 168), sel_bg);
    p_draw_text(294, 1766, "SELECT", FB_RGB(235, 242, 255), 3);

    p_draw_box(580, 1744, 240, 68, FB_RGB(110, 130, 168), str_bg);
    p_draw_text(644, 1766, "START", FB_RGB(235, 242, 255), 3);

    /* USB Gamepad connection indicator */
    struct gamepad_state gp;
    input_get_gamepad(&gp);
    const char *pad_lbl = gp.connected ? "USB PAD: CONNECTED" : "TOUCH + USB PAD READY";
    p_draw_text(310, 1836, pad_lbl,
                gp.connected ? FB_RGB(74, 222, 128) : FB_RGB(148, 163, 184), 2);
}

static void draw_landscape_gamepad(u8 btns)
{
    u32 w = fb_width(), h = fb_height();
    u32 py = 590;
    fb_draw_round_card(36, py, w - 72, h - py - 24, 22,
                       FB_RGB(56, 74, 108), FB_RGB(20, 28, 44), FB_RGB(12, 18, 30));

    /* Left D-Pad */
    int dcx = 260, dcy = (int)(py + 225);
    fb_fill_circle(dcx, dcy, 145, FB_RGB(12, 16, 26));
    fb_draw_circle(dcx, dcy, 145, FB_RGB(52, 68, 98));
    fb_draw_box((u32)(dcx - 115), (u32)(dcy - 36), 230, 72, FB_RGB(80, 96, 128), FB_RGB(38, 46, 66));
    fb_draw_box((u32)(dcx - 36), (u32)(dcy - 115), 72, 230, FB_RGB(80, 96, 128), FB_RGB(38, 46, 66));
    if (btns & NES_BTN_UP)    fb_fill_rect((u32)(dcx - 30), (u32)(dcy - 109), 60, 76, FB_RGB(56, 189, 248));
    if (btns & NES_BTN_DOWN)  fb_fill_rect((u32)(dcx - 30), (u32)(dcy + 33),  60, 76, FB_RGB(56, 189, 248));
    if (btns & NES_BTN_LEFT)  fb_fill_rect((u32)(dcx - 109), (u32)(dcy - 30), 76, 60, FB_RGB(56, 189, 248));
    if (btns & NES_BTN_RIGHT) fb_fill_rect((u32)(dcx + 33),  (u32)(dcy - 30), 76, 60, FB_RGB(56, 189, 248));

    /* Center SELECT / START + Toolbar */
    u32 cx = w / 2;
    fb_draw_box(cx - 210, py + 70, 190, 62, FB_RGB(110, 130, 168),
                (btns & NES_BTN_SELECT) ? FB_RGB(56, 189, 248) : FB_RGB(38, 48, 70));
    fb_draw_text(cx - 164, py + 92, "SELECT", FB_RGB(240, 246, 255), 0, 2);

    fb_draw_box(cx + 20, py + 70, 190, 62, FB_RGB(110, 130, 168),
                (btns & NES_BTN_START) ? FB_RGB(34, 197, 94) : FB_RGB(38, 48, 70));
    fb_draw_text(cx + 74, py + 92, "START", FB_RGB(240, 246, 255), 0, 2);

    const char *btns_lbl[5] = { "ROMS", "FULL", "PORTRAIT", g_crt ? "CRT+" : "CRT-", "HOME" };
    for (int i = 0; i < 5; i++) {
        u32 bx = cx - 355 + (u32)i * 144;
        fb_draw_box(bx, py + 220, 132, 56, FB_RGB(56, 189, 248), FB_RGB(28, 38, 58));
        fb_draw_text(bx + 12, py + 240, btns_lbl[i], FB_RGB(235, 242, 255), 0, 2);
    }

    /* Right A/B/X/Y */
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
    ui_draw_app_chrome("RETROEMU - /ROMS CARTRIDGE LIBRARY",
                       "Drop .NES / .ROM / .CH8 / .SMD files into /ROMS",
                       FB_RGB(16, 185, 129),
                       "Tap any ROM to launch | [PLAY] Return to Game | [HOME] Exit");

    /* Top action bar */
    fb_draw_round_card(40, 108, 220, 56, 12, FB_RGB(56, 189, 248), FB_RGB(24, 38, 62), FB_RGB(16, 26, 46));
    fb_draw_text(74, 128, "< BACK TO GAME", FB_RGB(235, 245, 255), 0, 2);

    fb_draw_round_card(280, 108, 220, 56, 12, FB_RGB(34, 197, 94), FB_RGB(20, 46, 36), FB_RGB(14, 32, 26));
    fb_draw_text(324, 128, "RESCAN /ROMS", FB_RGB(235, 255, 245), 0, 2);

    char hdr[96];
    snprintf(hdr, sizeof(hdr), "Found %d ROM(s) in /ROMS", g_rom_count);
    fb_draw_text(540, 128, hdr, FB_RGB(148, 163, 184), 0, 2);

    if (g_rom_count == 0) {
        fb_draw_round_card(40, 200, w - 80, 180, 16, FB_RGB(71, 85, 105),
                           FB_RGB(22, 30, 48), FB_RGB(15, 21, 34));
        fb_draw_text(80, 250, "No ROM files found in /ROMS yet.", FB_RGB(248, 250, 252), 0, 3);
        fb_draw_text(80, 305, "Copy .nes, .rom, .ch8, .smd, or .md files into the /ROMS folder on your USB stick.",
                     FB_RGB(148, 163, 184), 0, 2);
        return;
    }

    int max_show = (int)((h - 260) / 72);
    if (max_show > g_rom_count) max_show = g_rom_count;
    for (int i = 0; i < max_show; i++) {
        u32 ry = 190 + (u32)i * 72;
        int sel = (i == g_rom_sel);
        u32 border = sel ? FB_RGB(56, 189, 248) : FB_RGB(48, 60, 86);
        u32 top = sel ? FB_RGB(30, 52, 86) : FB_RGB(20, 28, 44);
        u32 bot = sel ? FB_RGB(20, 36, 62) : FB_RGB(14, 20, 32);
        fb_draw_round_card(40, ry, w - 80, 62, 12, border, top, bot);

        const char *tag = "[ROM]";
        u32 tag_col = FB_RGB(148, 163, 184);
        if (g_roms[i].kind == ROM_KIND_NES) {
            tag = "[NES 8-BIT]"; tag_col = FB_RGB(248, 113, 113);
        } else if (g_roms[i].kind == ROM_KIND_SEGA_GENESIS) {
            tag = "[SEGA 16-BIT]"; tag_col = FB_RGB(96, 165, 250);
        } else if (g_roms[i].kind == ROM_KIND_CHIP8) {
            tag = "[CHIP-8]"; tag_col = FB_RGB(52, 211, 153);
        }

        fb_draw_text(64, ry + 20, tag, tag_col, 0, 2);
        fb_draw_text(280, ry + 20, g_roms[i].name, FB_RGB(244, 248, 255), 0, 2);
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

    fb_draw_text(120, 420, "Status: Sega Genesis 68000 + VDP execution core is not bundled yet.",
                 FB_RGB(251, 191, 36), 0, 2);
    fb_draw_text(120, 460, "Live playable emulation is active now for .NES (6502+PPU) and .CH8 ROMs!",
                 FB_RGB(74, 222, 128), 0, 2);

    fb_draw_round_card(120, 520, 280, 64, 14, FB_RGB(56, 189, 248),
                       FB_RGB(26, 48, 82), FB_RGB(18, 34, 60));
    fb_draw_text(154, 542, "< BACK TO /ROMS", FB_RGB(255, 255, 255), 0, 2);
}

/* ---------------- Main Frame Draw ---------------- */

static void draw_play_frame(int full_bg)
{
    u32 w = fb_width(), h = fb_height();
    u8 btns = active_buttons_mask();

    if (g_fullscreen) {
        if (full_bg) {
            fb_clear(FB_RGB(4, 6, 12));
        }
        if (g_portrait) {
            /* Portrait Fullscreen: 4x (1024x960) centered vertically */
            int pw = (int)h;
            int ph = (int)w;
            int gx = (pw - NES_FB_W * 4) / 2;
            int gy = (ph - NES_FB_H * 4) / 2;
            p_blit_nes(gx, gy, 4, g_nes.fb, g_crt);
            /* Subtle top-right [EXIT FULL] pill */
            p_draw_box(pw - 180, 24, 156, 52, FB_RGB(71, 85, 105), FB_RGB(16, 22, 34));
            p_draw_text(pw - 160, 42, "EXIT FULL", FB_RGB(203, 213, 225), 2);
        } else {
            /* Landscape Fullscreen: 4x (1024x960) centered on 1920x1080 */
            u32 gx = (w - NES_FB_W * 4) / 2;
            u32 gy = (h - NES_FB_H * 4) / 2;
            fb_blit_scaled(gx, gy, NES_FB_W, NES_FB_H, 4, g_nes.fb, g_crt);
            fb_draw_box(w - 190, 18, 170, 44, FB_RGB(71, 85, 105), FB_RGB(16, 22, 34));
            fb_draw_text(w - 172, 32, "EXIT FULL", FB_RGB(203, 213, 225), 0, 2);
        }
        return;
    }

    if (g_portrait) {
        int pw = (int)h; /* 1080 */
        if (full_bg) {
            fb_clear(FB_RGB(10, 14, 24));
            /* Portrait Top Status Bar */
            p_fill_rect(0, 0, pw, 62, FB_RGB(16, 24, 42));
            p_fill_rect(0, 62, pw, 2, FB_RGB(56, 189, 248));
            p_draw_text(28, 22, "RETROEMU NES", FB_RGB(56, 189, 248), 3);
            p_draw_text(pw - 320, 22, g_rom_name, FB_RGB(226, 232, 240), 3);
            /* Game Screen Bezel */
            p_draw_box(22, 74, NES_FB_W * 4 + 12, NES_FB_H * 4 + 12,
                       FB_RGB(56, 189, 248), FB_RGB(0, 0, 0));
            draw_portrait_gamepad(btns);
        } else if (btns != g_last_btns) {
            draw_portrait_gamepad(btns);
        }
        /* Blit live 256x240 game scaled 4x (1024x960) in top half! */
        p_blit_nes(28, 80, 4, g_nes.fb, g_crt);
    } else {
        /* Landscape Split: Game on top (2x 512x480 centered), Gamepad on bottom */
        u32 gx = (w - NES_FB_W * 2) / 2;
        u32 gy = 86;
        if (full_bg) {
            ui_draw_app_chrome("RETROEMU - NES / ROM CONSOLE", g_rom_name,
                               FB_RGB(16, 185, 129),
                               "D-Pad/Arrows Move | A/Z B/X | F Fullscreen | R Portrait");
            fb_draw_box(gx - 6, gy - 6, NES_FB_W * 2 + 12, NES_FB_H * 2 + 12,
                        FB_RGB(56, 189, 248), FB_RGB(0, 0, 0));
            draw_landscape_gamepad(btns);
        } else if (btns != g_last_btns) {
            draw_landscape_gamepad(btns);
        }
        fb_blit_scaled(gx, gy, NES_FB_W, NES_FB_H, 2, g_nes.fb, g_crt);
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

    /* Auto-load /ROMS/DEMO.NES if nothing is loaded yet */
    if (!g_nes.loaded) {
        if (app_emu_load_rom_file("/ROMS/DEMO.NES") != 0 && g_rom_count > 0) {
            app_emu_load_rom_file(g_roms[0].path);
        }
    }
}

static void emu_on_draw(void)
{
    if (g_view == VIEW_ROMS) {
        draw_rom_browser();
    } else if (g_view == VIEW_SEGA_INFO) {
        draw_sega_info_view();
    } else {
        draw_play_frame(1);
    }
    g_bg_dirty = 0;
}

static void emu_on_tick(u32 now_ms)
{
    /* Poll USB Gamepad hotkeys (L = Fullscreen, R = Rotate) */
    struct gamepad_state gp;
    input_get_gamepad(&gp);
    if (gp.connected) {
        u16 rising = (u16)(gp.buttons & ~g_last_gp_raw);
        if (rising & GP_L) {
            g_fullscreen = !g_fullscreen;
            g_bg_dirty = 1;
            app_request_redraw();
        }
        if (rising & GP_R) {
            g_portrait = !g_portrait;
            g_bg_dirty = 1;
            app_request_redraw();
        }
        g_last_gp_raw = gp.buttons;
    }

    if (g_view != VIEW_PLAY || !g_nes.loaded) return;

    /* Target 60 FPS (~16 ms per NES frame) */
    if ((u32)(now_ms - g_last_frame_ms) < 16u) return;
    g_last_frame_ms = now_ms;

    u8 btns = active_buttons_mask();
    nes_set_buttons(&g_nes, btns);
    nes_run_frame(&g_nes);

    if (g_nes.apu_beep_pending) {
        audio_play_tone(g_nes.apu_beep_hz, 35, AUDIO_WAVE_SQUARE);
        g_nes.apu_beep_pending = 0;
    }

    draw_play_frame(g_bg_dirty);
    g_bg_dirty = 0;
}

static int dist2_le(int x, int y, int cx, int cy, int r)
{
    int dx = x - cx, dy = y - cy;
    return (dx * dx + dy * dy) <= (r * r);
}

static void handle_portrait_touch(int px, int py, int pressed)
{
    int pw = (int)fb_height(); /* 1080 */

    if (g_fullscreen) {
        if (pressed && px >= pw - 200 && py <= 100) {
            g_fullscreen = 0;
            g_bg_dirty = 1;
            audio_play_sfx(SFX_SELECT);
            app_request_redraw();
        }
        return;
    }

    /* Toolbar tap (only on press) */
    if (pressed && py >= 1086 && py <= 1170) {
        int bw = (pw - 120) / 5;
        for (int i = 0; i < 5; i++) {
            int bx = 40 + i * (bw + 10);
            if (px >= bx && px <= bx + bw) {
                audio_play_sfx(SFX_SELECT);
                if (i == 0) { scan_roms_dir(); g_view = VIEW_ROMS; }
                else if (i == 1) { g_fullscreen = 1; }
                else if (i == 2) { g_portrait = 0; }
                else if (i == 3) { g_crt = !g_crt; }
                else if (i == 4) { app_return_home(); return; }
                g_bg_dirty = 1;
                app_request_redraw();
                return;
            }
        }
    }

    if (!pressed) {
        g_touch_btns = 0;
        return;
    }

    u8 b = 0;
    /* Cross D-Pad (center 250, 1470) */
    int dcx = 250, dcy = 1470;
    if (dist2_le(px, py, dcx, dcy, 195)) {
        int dx = px - dcx, dy = py - dcy;
        if (dx < -32) b |= NES_BTN_LEFT;
        if (dx >  32) b |= NES_BTN_RIGHT;
        if (dy < -32) b |= NES_BTN_UP;
        if (dy >  32) b |= NES_BTN_DOWN;
    }
    /* A/B/X/Y Cluster (center 815, 1470) */
    int acx = 815, acy = 1470;
    if (dist2_le(px, py, acx + 92, acy, 72) || dist2_le(px, py, acx - 92, acy, 68))
        b |= NES_BTN_A;
    if (dist2_le(px, py, acx, acy + 92, 72) || dist2_le(px, py, acx, acy - 92, 68))
        b |= NES_BTN_B;

    /* SELECT / START */
    if (px >= 230 && px <= 490 && py >= 1730 && py <= 1820) b |= NES_BTN_SELECT;
    if (px >= 570 && px <= 830 && py >= 1730 && py <= 1820) b |= NES_BTN_START;

    g_touch_btns = b;
}

static void handle_landscape_touch(u16 x, u16 y, int pressed)
{
    u32 w = fb_width();
    if (g_fullscreen) {
        if (pressed && x >= w - 210 && y <= 80) {
            g_fullscreen = 0;
            g_bg_dirty = 1;
            audio_play_sfx(SFX_SELECT);
            app_request_redraw();
        }
        return;
    }

    u32 py = 590, cx = w / 2;
    if (pressed && y >= py + 210 && y <= py + 286) {
        for (int i = 0; i < 5; i++) {
            u32 bx = cx - 355 + (u32)i * 144;
            if (x >= bx && x <= bx + 132) {
                audio_play_sfx(SFX_SELECT);
                if (i == 0) { scan_roms_dir(); g_view = VIEW_ROMS; }
                else if (i == 1) { g_fullscreen = 1; }
                else if (i == 2) { g_portrait = 1; }
                else if (i == 3) { g_crt = !g_crt; }
                else if (i == 4) { app_return_home(); return; }
                g_bg_dirty = 1;
                app_request_redraw();
                return;
            }
        }
    }

    if (!pressed) {
        g_touch_btns = 0;
        return;
    }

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
    if (dist2_le((int)x, (int)y, acx + 76, acy, 60) || dist2_le((int)x, (int)y, acx - 76, acy, 56))
        b |= NES_BTN_A;
    if (dist2_le((int)x, (int)y, acx, acy + 76, 60) || dist2_le((int)x, (int)y, acx, acy - 76, 56))
        b |= NES_BTN_B;

    if (ui_hit_rect(x, y, cx - 210, py + 70, 190, 62)) b |= NES_BTN_SELECT;
    if (ui_hit_rect(x, y, cx + 20,  py + 70, 190, 62)) b |= NES_BTN_START;

    g_touch_btns = b;
}

static void emu_on_touch(u16 x, u16 y, int pressed, u8 gesture)
{
    (void)gesture;

    if (g_view == VIEW_ROMS) {
        if (!pressed) return;
        if (ui_hit_rect(x, y, 40, 108, 220, 56)) {
            g_view = VIEW_PLAY;
            g_bg_dirty = 1;
            app_request_redraw();
            return;
        }
        if (ui_hit_rect(x, y, 280, 108, 220, 56)) {
            scan_roms_dir();
            audio_play_sfx(SFX_SELECT);
            app_request_redraw();
            return;
        }
        if (y >= 190) {
            int idx = (int)((y - 190) / 72);
            if (idx >= 0 && idx < g_rom_count) {
                g_rom_sel = idx;
                app_emu_load_rom_file(g_roms[idx].path);
            }
        }
        return;
    }

    if (g_view == VIEW_SEGA_INFO) {
        if (pressed && ui_hit_rect(x, y, 120, 520, 280, 64)) {
            scan_roms_dir();
            g_view = VIEW_ROMS;
            app_request_redraw();
        }
        return;
    }

    /* VIEW_PLAY */
    if (g_portrait) {
        /* Map physical landscape touch (x, y) to Portrait 90 deg CW (px, py) */
        int pw = (int)fb_height();
        int px = (pw - 1) - (int)y;
        int py = (int)x;
        handle_portrait_touch(px, py, pressed);
    } else {
        handle_landscape_touch(x, y, pressed);
    }
}

static void emu_on_key(u8 hid_code, u8 mods, char ch, int pressed)
{
    (void)mods;
    u8 bit = 0;
    if (hid_code == 0x52 || ch == 'w' || ch == 'W') bit = NES_BTN_UP;
    else if (hid_code == 0x51 || ch == 's' || ch == 'S') bit = NES_BTN_DOWN;
    else if (hid_code == 0x50 || ch == 'a' || ch == 'A') bit = NES_BTN_LEFT;
    else if (hid_code == 0x4F || ch == 'd' || ch == 'D') bit = NES_BTN_RIGHT;
    else if (ch == 'z' || ch == 'Z' || ch == 'j' || ch == 'J' || ch == ' ') bit = NES_BTN_A;
    else if (ch == 'x' || ch == 'X' || ch == 'k' || ch == 'K') bit = NES_BTN_B;
    else if (hid_code == 0x28) bit = NES_BTN_START;  /* Enter */
    else if (hid_code == 0x2B) bit = NES_BTN_SELECT; /* Tab */

    if (bit) {
        if (pressed) g_key_btns |= bit;
        else g_key_btns &= (u8)~bit;
        return;
    }

    if (!pressed) return;
    if (ch == 'f' || ch == 'F') {
        g_fullscreen = !g_fullscreen;
        g_bg_dirty = 1;
        app_request_redraw();
    } else if (ch == 'r' || ch == 'R') {
        g_portrait = !g_portrait;
        g_bg_dirty = 1;
        app_request_redraw();
    } else if (ch == 'c' || ch == 'C') {
        g_crt = !g_crt;
        g_bg_dirty = 1;
        app_request_redraw();
    } else if (ch == 'm' || ch == 'M') {
        if (g_view == VIEW_PLAY) { scan_roms_dir(); g_view = VIEW_ROMS; }
        else { g_view = VIEW_PLAY; g_bg_dirty = 1; }
        app_request_redraw();
    } else if (hid_code == 0x29) { /* Escape */
        if (g_fullscreen) {
            g_fullscreen = 0; g_bg_dirty = 1; app_request_redraw();
        } else if (g_view != VIEW_PLAY) {
            g_view = VIEW_PLAY; g_bg_dirty = 1; app_request_redraw();
        } else {
            app_return_home();
        }
    }
}

static void emu_on_button(u8 hw_btn)
{
    if (hw_btn == HW_BTN_VOL_UP) {
        g_fullscreen = !g_fullscreen;
        g_bg_dirty = 1;
        app_request_redraw();
    } else if (hw_btn == HW_BTN_VOL_DOWN) {
        g_portrait = !g_portrait;
        g_bg_dirty = 1;
        app_request_redraw();
    }
}

static void emu_on_exit(void)
{
    g_touch_btns = 0;
    g_key_btns = 0;
}

static const struct srt_app g_app_emu = {
    .id        = "emu",
    .title     = "RetroEmu",
    .subtitle  = "Portrait NES/ROM + Gamepad",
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
