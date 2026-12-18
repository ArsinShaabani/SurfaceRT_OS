/*
 * SurfaceRT_OS - framebuffer core, 5x7 text console and blitter
 *
 * The framebuffer handed over by the firmware (or programmed by the DC driver)
 * is memory mapped 1:1, so all drawing is a plain memory write.  Everything is
 * drawn in ARGB and converted to the panel's native order in fb_pack().
 */
#include <srtos/fb.h>
#include <srtos/kernel.h>
#include <srtos/mm.h>
#include <srtos/clock.h>
#include <srtos/console.h>
#include <srtos/string.h>
#include <srtos/arch.h>

#define FONT_W 5
#define FONT_H 7

struct fb_surface g_fb;
static u32 *g_back;           /* L2-cached Write-Back shadow framebuffer */
static int g_ready;
static int g_console_enabled = 1;
static u32 g_dx0, g_dy0, g_dx1, g_dy1;
static int g_dirty;
static u32 g_last_present_us;
static u32 g_presents;
static int g_cur_vis;
static u32 g_cur_x, g_cur_y;

static inline u32 *fb_target(void)
{
    return g_back ? g_back : g_fb.pixels;
}

static inline void fb_mark_dirty(u32 x, u32 y, u32 w, u32 h)
{
    u32 x1, y1;
    if (!g_back || !w || !h) return;
    x1 = x + w;
    y1 = y + h;
    if (x1 > g_fb.width) x1 = g_fb.width;
    if (y1 > g_fb.height) y1 = g_fb.height;
    if (!g_dirty) {
        g_dx0 = x; g_dy0 = y; g_dx1 = x1; g_dy1 = y1;
        g_dirty = 1;
    } else {
        if (x < g_dx0) g_dx0 = x;
        if (y < g_dy0) g_dy0 = y;
        if (x1 > g_dx1) g_dx1 = x1;
        if (y1 > g_dy1) g_dy1 = y1;
    }
}

/* Cortex-A15 32-byte (8-word) unrolled burst fill for L2-cached RAM & WC VRAM */
static void fast_fill32(u32 *dst, u32 count, u32 px)
{
    while (count >= 8u) {
        dst[0] = px; dst[1] = px; dst[2] = px; dst[3] = px;
        dst[4] = px; dst[5] = px; dst[6] = px; dst[7] = px;
        dst += 8u;
        count -= 8u;
    }
    while (count--) {
        *dst++ = px;
    }
}

/* Cortex-A15 32-byte (8-word) unrolled burst copy: L2-cached backbuffer -> WC VRAM */
static void fast_copy32(u32 *dst, const u32 *src, u32 count)
{
    while (count >= 8u) {
        u32 a = src[0], b = src[1], c = src[2], d = src[3];
        u32 e = src[4], f = src[5], g = src[6], h = src[7];
        dst[0] = a; dst[1] = b; dst[2] = c; dst[3] = d;
        dst[4] = e; dst[5] = f; dst[6] = g; dst[7] = h;
        dst += 8u;
        src += 8u;
        count -= 8u;
    }
    while (count--) {
        *dst++ = *src++;
    }
}

/* ---------------------------------------------------------------- 5x7 font --- */
/* One byte per column, bit 0 = top row.  Lower case maps to upper case. */
static const u8 font5x7[][FONT_W] = {
    { 0x00, 0x00, 0x00, 0x00, 0x00 }, /* space */
    { 0x00, 0x00, 0x5F, 0x00, 0x00 }, /* ! */
    { 0x00, 0x07, 0x00, 0x07, 0x00 }, /* " */
    { 0x14, 0x7F, 0x14, 0x7F, 0x14 }, /* # */
    { 0x24, 0x2A, 0x7F, 0x2A, 0x12 }, /* $ */
    { 0x23, 0x13, 0x08, 0x64, 0x62 }, /* % */
    { 0x36, 0x49, 0x55, 0x22, 0x50 }, /* & */
    { 0x00, 0x05, 0x03, 0x00, 0x00 }, /* ' */
    { 0x00, 0x1C, 0x22, 0x41, 0x00 }, /* ( */
    { 0x00, 0x41, 0x22, 0x1C, 0x00 }, /* ) */
    { 0x08, 0x2A, 0x1C, 0x2A, 0x08 }, /* * */
    { 0x08, 0x08, 0x3E, 0x08, 0x08 }, /* + */
    { 0x00, 0x50, 0x30, 0x00, 0x00 }, /* , */
    { 0x08, 0x08, 0x08, 0x08, 0x08 }, /* - */
    { 0x00, 0x60, 0x60, 0x00, 0x00 }, /* . */
    { 0x20, 0x10, 0x08, 0x04, 0x02 }, /* / */
    { 0x3E, 0x51, 0x49, 0x45, 0x3E }, /* 0 */
    { 0x00, 0x42, 0x7F, 0x40, 0x00 }, /* 1 */
    { 0x42, 0x61, 0x51, 0x49, 0x46 }, /* 2 */
    { 0x21, 0x41, 0x45, 0x4B, 0x31 }, /* 3 */
    { 0x18, 0x14, 0x12, 0x7F, 0x10 }, /* 4 */
    { 0x27, 0x45, 0x45, 0x45, 0x39 }, /* 5 */
    { 0x3C, 0x4A, 0x49, 0x49, 0x30 }, /* 6 */
    { 0x01, 0x71, 0x09, 0x05, 0x03 }, /* 7 */
    { 0x36, 0x49, 0x49, 0x49, 0x36 }, /* 8 */
    { 0x06, 0x49, 0x49, 0x29, 0x1E }, /* 9 */
    { 0x00, 0x36, 0x36, 0x00, 0x00 }, /* : */
    { 0x00, 0x56, 0x36, 0x00, 0x00 }, /* ; */
    { 0x08, 0x14, 0x22, 0x41, 0x00 }, /* < */
    { 0x14, 0x14, 0x14, 0x14, 0x14 }, /* = */
    { 0x00, 0x41, 0x22, 0x14, 0x08 }, /* > */
    { 0x02, 0x01, 0x51, 0x09, 0x06 }, /* ? */
    { 0x32, 0x49, 0x79, 0x41, 0x3E }, /* @ */
    { 0x7E, 0x11, 0x11, 0x11, 0x7E }, /* A */
    { 0x7F, 0x49, 0x49, 0x49, 0x36 }, /* B */
    { 0x3E, 0x41, 0x41, 0x41, 0x22 }, /* C */
    { 0x7F, 0x41, 0x41, 0x22, 0x1C }, /* D */
    { 0x7F, 0x49, 0x49, 0x49, 0x41 }, /* E */
    { 0x7F, 0x09, 0x09, 0x09, 0x01 }, /* F */
    { 0x3E, 0x41, 0x49, 0x49, 0x7A }, /* G */
    { 0x7F, 0x08, 0x08, 0x08, 0x7F }, /* H */
    { 0x00, 0x41, 0x7F, 0x41, 0x00 }, /* I */
    { 0x20, 0x40, 0x41, 0x3F, 0x01 }, /* J */
    { 0x7F, 0x08, 0x14, 0x22, 0x41 }, /* K */
    { 0x7F, 0x40, 0x40, 0x40, 0x40 }, /* L */
    { 0x7F, 0x02, 0x0C, 0x02, 0x7F }, /* M */
    { 0x7F, 0x04, 0x08, 0x10, 0x7F }, /* N */
    { 0x3E, 0x41, 0x41, 0x41, 0x3E }, /* O */
    { 0x7F, 0x09, 0x09, 0x09, 0x06 }, /* P */
    { 0x3E, 0x41, 0x51, 0x21, 0x5E }, /* Q */
    { 0x7F, 0x09, 0x19, 0x29, 0x46 }, /* R */
    { 0x46, 0x49, 0x49, 0x49, 0x31 }, /* S */
    { 0x01, 0x01, 0x7F, 0x01, 0x01 }, /* T */
    { 0x3F, 0x40, 0x40, 0x40, 0x3F }, /* U */
    { 0x1F, 0x20, 0x40, 0x20, 0x1F }, /* V */
    { 0x3F, 0x40, 0x38, 0x40, 0x3F }, /* W */
    { 0x63, 0x14, 0x08, 0x14, 0x63 }, /* X */
    { 0x07, 0x08, 0x70, 0x08, 0x07 }, /* Y */
    { 0x61, 0x51, 0x49, 0x45, 0x43 }, /* Z */
    { 0x00, 0x7F, 0x41, 0x41, 0x00 }, /* [ */
    { 0x02, 0x04, 0x08, 0x10, 0x20 }, /* backslash */
    { 0x00, 0x41, 0x41, 0x7F, 0x00 }, /* ] */
    { 0x04, 0x02, 0x01, 0x02, 0x04 }, /* ^ */
    { 0x40, 0x40, 0x40, 0x40, 0x40 }, /* _ */
    { 0x00, 0x01, 0x02, 0x04, 0x00 }, /* ` */
    { 0x20, 0x54, 0x54, 0x54, 0x78 }, /* a */
    { 0x7F, 0x48, 0x44, 0x44, 0x38 }, /* b */
    { 0x38, 0x44, 0x44, 0x44, 0x20 }, /* c */
    { 0x38, 0x44, 0x44, 0x48, 0x7F }, /* d */
    { 0x38, 0x54, 0x54, 0x54, 0x18 }, /* e */
    { 0x08, 0x7E, 0x09, 0x01, 0x02 }, /* f */
    { 0x0C, 0x52, 0x52, 0x52, 0x3E }, /* g */
    { 0x7F, 0x08, 0x04, 0x04, 0x78 }, /* h */
    { 0x00, 0x44, 0x7D, 0x40, 0x00 }, /* i */
    { 0x20, 0x40, 0x44, 0x3D, 0x00 }, /* j */
    { 0x7F, 0x10, 0x28, 0x44, 0x00 }, /* k */
    { 0x00, 0x41, 0x7F, 0x40, 0x00 }, /* l */
    { 0x7C, 0x04, 0x18, 0x04, 0x78 }, /* m */
    { 0x7C, 0x08, 0x04, 0x04, 0x78 }, /* n */
    { 0x38, 0x44, 0x44, 0x44, 0x38 }, /* o */
    { 0x7C, 0x14, 0x14, 0x14, 0x08 }, /* p */
    { 0x08, 0x14, 0x14, 0x18, 0x7C }, /* q */
    { 0x7C, 0x08, 0x04, 0x04, 0x08 }, /* r */
    { 0x48, 0x54, 0x54, 0x54, 0x20 }, /* s */
    { 0x04, 0x3F, 0x44, 0x40, 0x20 }, /* t */
    { 0x3C, 0x40, 0x40, 0x20, 0x7C }, /* u */
    { 0x1C, 0x20, 0x40, 0x20, 0x1C }, /* v */
    { 0x3C, 0x40, 0x30, 0x40, 0x3C }, /* w */
    { 0x44, 0x28, 0x10, 0x28, 0x44 }, /* x */
    { 0x0C, 0x50, 0x50, 0x50, 0x3C }, /* y */
    { 0x44, 0x64, 0x54, 0x4C, 0x44 }, /* z */
    { 0x00, 0x08, 0x36, 0x41, 0x00 }, /* { */
    { 0x00, 0x00, 0x7F, 0x00, 0x00 }, /* | */
    { 0x00, 0x41, 0x36, 0x08, 0x00 }, /* } */
    { 0x08, 0x04, 0x08, 0x10, 0x08 }, /* ~ */
};

static inline u32 fb_pack(u32 argb)
{
    /* UEFI GOP PixelBlueGreenRedReserved8BitPerColor (SRT_FB_BGRX) stores
     * [B, G, R, X] in memory, which on little-endian ARM matches 0x00RRGGBB. */
    if (g_fb.format == SRT_FB_RGBX) {
        return (argb & 0xFF00FF00u) | ((argb & 0x00FF0000u) >> 16) |
               ((argb & 0x000000FFu) << 16);
    }
    return argb;
}

void fb_init(const struct srt_framebuffer *info)
{
    if (!info || !info->phys || !info->width || !info->height) {
        g_ready = 0;
        return;
    }
    memset(&g_fb, 0, sizeof(g_fb));
    g_fb.phys = (u32)info->phys;
    g_fb.pixels = (u32 *)(uptr)info->phys;
    g_fb.width = info->width;
    g_fb.height = info->height;
    g_fb.stride = info->stride ? info->stride : info->width;
    g_fb.bpp = info->bpp ? info->bpp : 32;
    g_fb.format = info->format;
    g_fb.bytes_per_pixel = g_fb.bpp / 8;
    g_ready = 1;
    pr_info("fb: %ux%u %u bpp, stride %u, %s order\n", g_fb.width, g_fb.height,
            g_fb.bpp, g_fb.stride,
            g_fb.format == SRT_FB_BGRX ? "BGRX" : "RGBX");
}

void fb_enable_backbuffer(void)
{
    u32 bytes, pages;
    u32 *buf;
    if (!g_ready || g_back) {
        return;
    }
    bytes = g_fb.stride * g_fb.height * 4u;
    pages = (bytes + PAGE_SIZE - 1u) / PAGE_SIZE;
    buf = (u32 *)pmm_alloc_pages(pages);
    if (!buf) {
        pr_warn("fb: backbuffer alloc (%u KiB) failed, staying direct\n",
                bytes / 1024u);
        return;
    }
    /* Copy current live screen into cached backbuffer seamlessly */
    memcpy(buf, g_fb.pixels, bytes);
    g_back = buf;
    g_dirty = 0;
    pr_info("fb: L2-cached backbuffer active (%u KiB @ 0x%08x, 32B burst blit)\n",
            bytes / 1024u, (u32)(uptr)g_back);
}

int fb_has_backbuffer(void) { return g_back != 0; }

void fb_present_rect(u32 x, u32 y, u32 w, u32 h)
{
    u32 row;
    u64 t0;
    if (!g_ready || !g_back || !w || !h) {
        return;
    }
    if (x >= g_fb.width || y >= g_fb.height) return;
    if (x + w > g_fb.width) w = g_fb.width - x;
    if (y + h > g_fb.height) h = g_fb.height - y;

    t0 = clock_uptime_us();
    for (row = 0; row < h; row++) {
        u32 off = (y + row) * g_fb.stride + x;
        fast_copy32(g_fb.pixels + off, g_back + off, w);
    }
    fb_flush();
    g_last_present_us = (u32)(clock_uptime_us() - t0);
    g_presents++;
}

void fb_present(void)
{
    if (!g_ready || !g_back || !g_dirty) {
        return;
    }
    /* Wait for hardware VSync on large full-screen blits for tear-free frames */
    if ((g_dy1 - g_dy0) > (g_fb.height / 2u)) {
        (void)dc_wait_vsync(18u);
    }
    fb_present_rect(g_dx0, g_dy0, g_dx1 - g_dx0, g_dy1 - g_dy0);
    g_dirty = 0;
    if (g_cur_vis) {
        fb_cursor_update(g_cur_x, g_cur_y, 1);
    }
}

void fb_gfx_stats(u32 *last_present_us, u32 *presents, int *vsync_ok)
{
    if (last_present_us) *last_present_us = g_last_present_us;
    if (presents) *presents = g_presents;
    if (vsync_ok) *vsync_ok = g_back ? 1 : 0;
}

int fb_available(void) { return g_ready; }
struct fb_surface *fb_get(void) { return &g_fb; }
u32 fb_width(void) { return g_fb.width; }
u32 fb_height(void) { return g_fb.height; }
u32 fb_stride(void) { return g_fb.stride; }

void fb_clear(u32 argb)
{
    fb_fill_rect(0, 0, g_fb.width, g_fb.height, argb);
}

void fb_putpixel(u32 x, u32 y, u32 argb)
{
    if (!g_ready || x >= g_fb.width || y >= g_fb.height) {
        return;
    }
    fb_target()[(uptr)y * g_fb.stride + x] = fb_pack(argb);
    fb_mark_dirty(x, y, 1u, 1u);
}

void fb_hline(u32 x, u32 y, u32 w, u32 argb)
{
    u32 px, *row;
    if (!g_ready || y >= g_fb.height || x >= g_fb.width || !w) {
        return;
    }
    if (x + w > g_fb.width) {
        w = g_fb.width - x;
    }
    px = fb_pack(argb);
    row = fb_target() + (uptr)y * g_fb.stride + x;
    fast_fill32(row, w, px);
    fb_mark_dirty(x, y, w, 1u);
}

void fb_fill_rect(u32 x, u32 y, u32 w, u32 h, u32 argb)
{
    u32 row;
    for (row = 0; row < h && y + row < g_fb.height; row++) {
        fb_hline(x, y + row, w, argb);
    }
}

int fb_blit(u32 x, u32 y, u32 w, u32 h, const void *pixels, u32 stride)
{
    return fb_blit_raw(x, y, w, h, pixels, stride, SRT_FB_BGRX);
}

int fb_blit_raw(u32 x, u32 y, u32 w, u32 h, const void *pixels, u32 stride,
                u32 format)
{
    const u32 *src = (const u32 *)pixels;
    u32 row, col;

    if (!g_ready || !pixels) {
        return -1;
    }
    if (x >= g_fb.width || y >= g_fb.height) {
        return 0;
    }
    if (x + w > g_fb.width) {
        w = g_fb.width - x;
    }
    if (y + h > g_fb.height) {
        h = g_fb.height - y;
    }
    for (row = 0; row < h; row++) {
        u32 *dst = fb_target() + (uptr)(y + row) * g_fb.stride + x;
        const u32 *s = src + (uptr)row * stride;
        if (format == g_fb.format) {
            fast_copy32(dst, s, w);
        } else {
            for (col = 0; col < w; col++) {
                dst[col] = fb_pack(s[col]);
            }
        }
    }
    fb_mark_dirty(x, y, w, h);
    if (g_back) {
        fb_present_rect(x, y, w, h);
    }
    return 0;
}

/* Fast integer-scaled console viewport blitter (1x..10x + optional CRT scanlines) */
int fb_blit_scaled(u32 dst_x, u32 dst_y, u32 src_w, u32 src_h, u32 scale,
                   const u32 *pixels, int scanlines)
{
    u32 sy, sx, r, k;
    u32 *tgt = fb_target();
    if (!g_ready || !pixels || !src_w || !src_h || !scale) {
        return -1;
    }
    for (sy = 0; sy < src_h; sy++) {
        u32 base_y = dst_y + sy * scale;
        if (base_y >= g_fb.height) break;
        for (r = 0; r < scale && base_y + r < g_fb.height; r++) {
            u32 *row = tgt + (uptr)(base_y + r) * g_fb.stride + dst_x;
            int dim = (scanlines && scale >= 2u && r == scale - 1u);
            const u32 *srow = pixels + (uptr)sy * src_w;
            for (sx = 0; sx < src_w; sx++) {
                u32 px = fb_pack(srow[sx]);
                if (dim) {
                    px = (px >> 1) & 0x7F7F7F7Fu;
                }
                for (k = 0; k < scale; k++) {
                    *row++ = px;
                }
            }
        }
    }
    fb_mark_dirty(dst_x, dst_y, src_w * scale, src_h * scale);
    return 0;
}

void fb_flush(void)
{
    /* The Surface RT panel is scanned out of normal memory: a DSB is all the
     * synchronisation a non-cached write needs. */
    __asm__ __volatile__("dsb" ::: "memory");
}

static int glyph_index(int c)
{
    if (c < 32 || c > 126) {
        c = '?';
    }
    return c - 32;
}

void fb_draw_text(u32 x, u32 y, const char *text, u32 fg, u32 bg, u32 scale)
{
    u32 cx = x, cy = y, col, line;
    if (!scale) {
        scale = 1;
    }
    while (*text) {
        int c = (unsigned char)*text++;
        const u8 *g;
        if (c == '\n') {
            cx = x;
            cy += (FONT_H + 2) * scale;
            continue;
        }
        g = font5x7[glyph_index(c)];
        for (col = 0; col < FONT_W; col++) {
            u8 bits = g[col];
            for (line = 0; line < FONT_H; line++) {
                u32 px = cx + col * scale;
                u32 py = cy + line * scale;
                if (bg != 0) {
                    fb_fill_rect(px, py, scale, scale, bg);
                }
                if (bits & BIT(line)) {
                    fb_fill_rect(px, py, scale, scale, fg);
                }
            }
        }
        cx += (FONT_W + 1) * scale;
    }
}

void fb_draw_box(u32 x, u32 y, u32 w, u32 h, u32 border, u32 fill)
{
    if (!g_ready || w < 4 || h < 4) {
        return;
    }
    fb_fill_rect(x, y, w, h, border);
    fb_fill_rect(x + 2, y + 2, w - 4, h - 4, fill);
}

void fb_draw_bar(u32 x, u32 y, u32 w, u32 h, int percent, u32 fg, u32 bg)
{
    u32 fill_w;
    if (percent < 0) {
        percent = 0;
    }
    if (percent > 100) {
        percent = 100;
    }
    fb_fill_round_rect(x, y, w, h, h / 3u, bg);
    fill_w = (w * (u32)percent) / 100u;
    if (fill_w > 2u) {
        fb_fill_round_rect(x, y, fill_w, h, h / 3u, fg);
    }
}

static u32 lerp_argb(u32 c0, u32 c1, u32 num, u32 den)
{
    u32 r0 = (c0 >> 16) & 0xFFu, g0 = (c0 >> 8) & 0xFFu, b0 = c0 & 0xFFu;
    u32 r1 = (c1 >> 16) & 0xFFu, g1 = (c1 >> 8) & 0xFFu, b1 = c1 & 0xFFu;
    u32 r, g, b;
    if (!den) return c0;
    r = (u32)((s32)r0 + (((s32)r1 - (s32)r0) * (s32)num) / (s32)den);
    g = (u32)((s32)g0 + (((s32)g1 - (s32)g0) * (s32)num) / (s32)den);
    b = (u32)((s32)b0 + (((s32)b1 - (s32)b0) * (s32)num) / (s32)den);
    return FB_RGB(r, g, b);
}

void fb_fill_gradient_v(u32 x, u32 y, u32 w, u32 h, u32 top_argb, u32 bot_argb)
{
    u32 row;
    if (!g_ready || !w || !h) return;
    for (row = 0; row < h && y + row < g_fb.height; row++) {
        u32 col = lerp_argb(top_argb, bot_argb, row, h > 1u ? h - 1u : 1u);
        fb_hline(x, y + row, w, col);
    }
}

void fb_fill_circle(int cx, int cy, int r, u32 argb)
{
    int dy;
    if (!g_ready || r <= 0) return;
    for (dy = -r; dy <= r; dy++) {
        int py = cy + dy;
        int dx = 0;
        if (py < 0 || py >= (int)g_fb.height) continue;
        while ((dx + 1) * (dx + 1) + dy * dy <= r * r) {
            dx++;
        }
        {
            int x0 = cx - dx;
            int x1 = cx + dx;
            if (x1 < 0 || x0 >= (int)g_fb.width) continue;
            if (x0 < 0) x0 = 0;
            if (x1 >= (int)g_fb.width) x1 = (int)g_fb.width - 1;
            fb_hline((u32)x0, (u32)py, (u32)(x1 - x0 + 1), argb);
        }
    }
}

void fb_draw_circle(int cx, int cy, int r, u32 argb)
{
    int x = r, y = 0, err = 1 - r;
    if (!g_ready || r <= 0) return;
    while (x >= y) {
        if (cx + x >= 0 && cy + y >= 0) fb_putpixel((u32)(cx + x), (u32)(cy + y), argb);
        if (cx + y >= 0 && cy + x >= 0) fb_putpixel((u32)(cx + y), (u32)(cy + x), argb);
        if (cx - y >= 0 && cy + x >= 0) fb_putpixel((u32)(cx - y), (u32)(cy + x), argb);
        if (cx - x >= 0 && cy + y >= 0) fb_putpixel((u32)(cx - x), (u32)(cy + y), argb);
        if (cx - x >= 0 && cy - y >= 0) fb_putpixel((u32)(cx - x), (u32)(cy - y), argb);
        if (cx - y >= 0 && cy - x >= 0) fb_putpixel((u32)(cx - y), (u32)(cy - x), argb);
        if (cx + y >= 0 && cy - x >= 0) fb_putpixel((u32)(cx + y), (u32)(cy - x), argb);
        if (cx + x >= 0 && cy - y >= 0) fb_putpixel((u32)(cx + x), (u32)(cy - y), argb);
        y++;
        if (err < 0) {
            err += 2 * y + 1;
        } else {
            x--;
            err += 2 * (y - x + 1);
        }
    }
}

void fb_draw_line(int x0, int y0, int x1, int y1, u32 argb)
{
    int dx = x1 > x0 ? x1 - x0 : x0 - x1;
    int sx = x0 < x1 ? 1 : -1;
    int dy = -(y1 > y0 ? y1 - y0 : y0 - y1);
    int sy = y0 < y1 ? 1 : -1;
    int err = dx + dy;
    if (!g_ready) return;
    for (;;) {
        if (x0 >= 0 && y0 >= 0) {
            fb_putpixel((u32)x0, (u32)y0, argb);
        }
        if (x0 == x1 && y0 == y1) break;
        {
            int e2 = 2 * err;
            if (e2 >= dy) { err += dy; x0 += sx; }
            if (e2 <= dx) { err += dx; y0 += sy; }
        }
    }
}

void fb_draw_thick_line(int x0, int y0, int x1, int y1, int radius, u32 argb)
{
    int dx = x1 > x0 ? x1 - x0 : x0 - x1;
    int sx = x0 < x1 ? 1 : -1;
    int dy = -(y1 > y0 ? y1 - y0 : y0 - y1);
    int sy = y0 < y1 ? 1 : -1;
    int err = dx + dy;
    if (!g_ready) return;
    if (radius <= 1) {
        fb_draw_line(x0, y0, x1, y1, argb);
        return;
    }
    for (;;) {
        fb_fill_circle(x0, y0, radius, argb);
        if (x0 == x1 && y0 == y1) break;
        {
            int e2 = 2 * err;
            if (e2 >= dy) { err += dy; x0 += sx; }
            if (e2 <= dx) { err += dx; y0 += sy; }
        }
    }
}

static u32 round_inset(u32 r, u32 dy)
{
    u32 d = r - dy;
    u32 x = 0;
    while ((x + 1u) * (x + 1u) + d * d <= r * r) {
        x++;
    }
    return (r > x) ? (r - x) : 0u;
}

void fb_fill_round_rect(u32 x, u32 y, u32 w, u32 h, u32 r, u32 argb)
{
    u32 row;
    if (!g_ready || !w || !h) return;
    if (r * 2u > w) r = w / 2u;
    if (r * 2u > h) r = h / 2u;
    for (row = 0; row < h && y + row < g_fb.height; row++) {
        u32 ins = 0;
        if (row < r) {
            ins = round_inset(r, row);
        } else if (row >= h - r) {
            ins = round_inset(r, h - 1u - row);
        }
        if (w > ins * 2u) {
            fb_hline(x + ins, y + row, w - ins * 2u, argb);
        }
    }
}

void fb_draw_round_card(u32 x, u32 y, u32 w, u32 h, u32 r,
                        u32 border, u32 top_fill, u32 bot_fill)
{
    u32 row;
    if (!g_ready || w < 4u || h < 4u) return;
    if (r * 2u > w) r = w / 2u;
    if (r * 2u > h) r = h / 2u;

    /* Soft drop shadow */
    fb_fill_round_rect(x + 4u, y + 5u, w, h, r, 0x0004070D);
    /* Outer glowing border */
    fb_fill_round_rect(x, y, w, h, r, border);
    /* Inner vertical gradient body */
    for (row = 2u; row + 2u < h && y + row < g_fb.height; row++) {
        u32 ins = 2u;
        u32 ir = (r > 2u) ? (r - 2u) : 0u;
        u32 irow = row - 2u;
        u32 ih = h - 4u;
        u32 col = lerp_argb(top_fill, bot_fill, irow, ih > 1u ? ih - 1u : 1u);
        if (irow < ir) {
            ins += round_inset(ir, irow);
        } else if (irow >= ih - ir) {
            ins += round_inset(ir, ih - 1u - irow);
        }
        if (w > ins * 2u) {
            fb_hline(x + ins, y + row, w - ins * 2u, col);
        }
    }
}

/* Custom crisp vector app icons for the graphical launcher */
void fb_draw_icon(u32 x, u32 y, u32 size, const char *badge, u32 accent)
{
    int cx = (int)(x + size / 2u);
    int cy = (int)(y + size / 2u);
    int r = (int)(size / 2u);

    /* Glowing circular icon backdrop */
    fb_fill_circle(cx, cy, r, 0x000B1320);
    fb_draw_circle(cx, cy, r, accent);
    fb_draw_circle(cx, cy, r - 1, accent);

    if (!badge) return;

    if (strcmp(badge, "DISP") == 0) {
        /* Monitor + stand */
        fb_draw_box(x + 11, y + 13, size - 22, size - 30, accent, 0x00132C44);
        fb_fill_rect(x + size / 2u - 3, y + size - 17, 6, 6, accent);
        fb_fill_rect(x + 16, y + size - 11, size - 32, 3, accent);
    } else if (strcmp(badge, "EMU") == 0) {
        /* Portrait Handheld Console (Game screen top + D-pad & A/B bottom) */
        fb_fill_round_rect(x + 14, y + 8, size - 28, size - 16, 4, 0x00162436);
        fb_draw_box(x + 14, y + 8, size - 28, size - 16, accent, 0x00162436);
        fb_fill_rect(x + 18, y + 12, size - 36, (size - 24) / 2u, 0x0010B981);
        fb_fill_rect(x + 19, y + 32, 8, 2, 0x00FFFFFF);
        fb_fill_rect(x + 22, y + 29, 2, 8, 0x00FFFFFF);
        fb_fill_circle((int)(x + size - 20), (int)(y + 32), 2, 0x00EF4444);
        fb_fill_circle((int)(x + size - 24), (int)(y + 36), 2, 0x00F59E0B);
    } else if (strcmp(badge, "PLAY") == 0) {
        /* Gamepad */
        fb_fill_round_rect(x + 10, y + 18, size - 20, size - 34, 8, 0x001E1630);
        fb_fill_rect(x + 16, y + 24, 10, 3, accent);
        fb_fill_rect(x + 19, y + 21, 3, 9, accent);
        fb_fill_circle((int)(x + size - 18), (int)(y + 23), 3, 0x00FF70A0);
        fb_fill_circle((int)(x + size - 14), (int)(y + 28), 3, 0x0050F0A0);
    } else if (strcmp(badge, "DECK") == 0) {
        /* 3x2 Stream Deck grid */
        u32 gx, gy;
        for (gy = 0; gy < 2; gy++) {
            for (gx = 0; gx < 3; gx++) {
                fb_fill_round_rect(x + 12 + gx * 11, y + 16 + gy * 11, 8, 8, 2,
                                   (gx + gy) % 2 ? 0x00FFFFFF : accent);
            }
        }
    } else if (strcmp(badge, "STUD") == 0) {
        /* Creative Studio: Piano keys + Music note */
        fb_fill_round_rect(x + 11, y + 16, size - 22, size - 28, 4, 0x00FFFFFF);
        fb_fill_rect(x + 17, y + 16, 4, 14, 0x00101826);
        fb_fill_rect(x + 24, y + 16, 4, 14, 0x00101826);
        fb_fill_rect(x + 31, y + 16, 4, 14, 0x00101826);
        fb_fill_rect(x + 11, y + 36, size - 22, 4, accent);
    } else if (strcmp(badge, "WIN") == 0) {
        /* Windows 4-pane Suite Icon */
        fb_fill_round_rect(x + 12, y + 12, 12, 12, 2, 0x0038BDF8);
        fb_fill_round_rect(x + 28, y + 12, 12, 12, 2, 0x0060A5FA);
        fb_fill_round_rect(x + 12, y + 28, 12, 12, 2, 0x002563EB);
        fb_fill_round_rect(x + 28, y + 28, 12, 12, 2, 0x0010B981);
    } else if (strcmp(badge, "FILE") == 0) {
        /* Folder icon */
        fb_fill_round_rect(x + 11, y + 14, 14, 6, 2, accent);
        fb_fill_round_rect(x + 11, y + 18, size - 22, size - 30, 4, accent);
        fb_fill_rect(x + 14, y + 22, size - 28, size - 37, 0x001E180C);
    } else if (strcmp(badge, "TOOL") == 0) {
        /* Oscilloscope wave */
        fb_draw_line((int)x + 10, cy, (int)x + 17, cy, accent);
        fb_draw_line((int)x + 17, cy, (int)x + 22, cy - 11, 0x00FFFFFF);
        fb_draw_line((int)x + 22, cy - 11, (int)x + 28, cy + 11, 0x00FFFFFF);
        fb_draw_line((int)x + 28, cy + 11, (int)x + 34, cy, accent);
        fb_draw_line((int)x + 34, cy, (int)x + (int)size - 10, cy, accent);
    } else if (strcmp(badge, "OTA") == 0) {
        /* Wireless up-arrow */
        fb_draw_line(cx, cy - 11, cx, cy + 10, accent);
        fb_draw_line(cx - 1, cy - 11, cx - 1, cy + 10, accent);
        fb_draw_line(cx, cy - 11, cx - 8, cy - 3, 0x00FFFFFF);
        fb_draw_line(cx, cy - 11, cx + 8, cy - 3, 0x00FFFFFF);
        fb_fill_rect(x + 14, y + size - 14, size - 28, 3, accent);
    } else if (strcmp(badge, "CAL") == 0) {
        /* Touch Calibration Crosshair */
        fb_draw_circle(cx, cy, r - 8, 0x00FFFFFF);
        fb_draw_line(cx - r + 5, cy, cx + r - 5, cy, accent);
        fb_draw_line(cx, cy - r + 5, cx, cy + r - 5, accent);
        fb_fill_circle(cx, cy, 3, 0x00FF5070);
    } else if (strcmp(badge, "DRAW") == 0) {
        /* Sketchpad / Paint brush */
        fb_draw_thick_line((int)x + 14, (int)y + (int)size - 14,
                           (int)x + (int)size - 14, (int)y + 14, 3, accent);
        fb_fill_circle((int)x + 14, (int)y + (int)size - 14, 4, 0x00FF60A0);
    } else if (strcmp(badge, "CALC") == 0) {
        /* Calculator */
        fb_draw_box(x + 14, y + 11, size - 28, size - 22, accent, 0x00122230);
        fb_fill_rect(x + 17, y + 14, size - 34, 7, 0x0060E0FF);
        fb_fill_rect(x + 18, y + 25, 5, 4, 0x00FFFFFF);
        fb_fill_rect(x + 26, y + 25, 5, 4, 0x00FFFFFF);
        fb_fill_rect(x + 18, y + 32, 5, 4, 0x00FFFFFF);
        fb_fill_rect(x + 26, y + 32, 5, 4, accent);
    } else if (strcmp(badge, "WIFI") == 0) {
        /* Wi-Fi arcs */
        fb_fill_circle(cx, cy + 9, 3, 0x00FFFFFF);
        fb_draw_circle(cx, cy + 9, 8, accent);
        fb_draw_circle(cx, cy + 9, 14, accent);
        fb_fill_rect(x + 4, (u32)(cy + 11), size - 8, 12, 0x000B1320);
    } else {
        /* Fallback text badge */
        fb_draw_text(x + 10, y + size / 2u - 4, badge, 0x00FFFFFF, 0, 1);
    }
}

void fb_cursor_update(u32 x, u32 y, int visible)
{
    static const char *const arrow[16] = {
        "X",
        "XX",
        "X.X",
        "X..X",
        "X...X",
        "X....X",
        "X.....X",
        "X......X",
        "X.......X",
        "X........X",
        "X.....XXXX",
        "X..X..X",
        "X.X X..X",
        "XX  X..X",
        "X    X..X",
        "     XXXX",
    };
    u32 r, c;
    if (!g_ready) return;

    /* Restore old 16x16 cursor background directly from L2-cached backbuffer! */
    if (g_cur_vis && g_back) {
        fb_present_rect(g_cur_x, g_cur_y, 12u, 16u);
    }
    g_cur_x = x;
    g_cur_y = y;
    g_cur_vis = visible ? 1 : 0;
    if (!visible) return;

    /* Draw crisp cursor directly to live VRAM (zero full-screen redraw!) */
    for (r = 0; r < 16u && y + r < g_fb.height; r++) {
        const char *row = arrow[r];
        for (c = 0; row[c] && x + c < g_fb.width; c++) {
            u32 off = (y + r) * g_fb.stride + (x + c);
            if (row[c] == 'X') {
                g_fb.pixels[off] = fb_pack(0x00000000);
            } else if (row[c] == '.') {
                g_fb.pixels[off] = fb_pack(0x00FFFFFF);
            }
        }
    }
    fb_flush();
}

void fb_draw_cursor(u32 x, u32 y)
{
    fb_cursor_update(x, y, 1);
}

void fb_console_set_enabled(int enabled)
{
    g_console_enabled = enabled ? 1 : 0;
}

int fb_console_is_enabled(void)
{
    return g_console_enabled;
}

/* ---------------------------------------------------------------- console --- */
#define CON_SCALE 2
#define CHAR_W ((FONT_W + 1) * CON_SCALE)
#define CHAR_H ((FONT_H + 2) * CON_SCALE)

static u32 g_col, g_row, g_cols, g_rows;
static u32 g_fg = 0x00E8F0FFu, g_bg = 0x00101820u;
static int g_console_registered;
static struct console g_fb_console;

static void fb_console_putc(char c)
{
    if (!g_ready || !g_console_enabled) {
        return;
    }
    if (c == '\b') {
        if (g_col > 0) {
            g_col--;
        }
        return;
    }
    if (c == '\n') {
        g_col = 0;
        g_row++;
    } else if (c == '\r') {
        g_col = 0;
    } else if (c == '\t') {
        g_col = (g_col + 4) & ~3u;
    } else {
        char s[2];
        s[0] = c;
        s[1] = 0;
        fb_draw_text(g_col * CHAR_W, g_row * CHAR_H, s, g_fg, g_bg, CON_SCALE);
        g_col++;
    }
    if (g_col >= g_cols) {
        g_col = 0;
        g_row++;
    }
    if (g_row >= g_rows) {
        fb_console_scroll();
        g_row = g_rows - 1;
    }
}

void fb_console_scroll(void)
{
    u32 y;
    u32 *tgt = fb_target();
    if (!g_ready) {
        return;
    }
    for (y = 0; y + CHAR_H < g_rows * CHAR_H; y++) {
        fast_copy32(tgt + (uptr)y * g_fb.stride,
                    tgt + (uptr)(y + CHAR_H) * g_fb.stride,
                    g_fb.width);
    }
    fb_fill_rect(0, (g_rows - 1) * CHAR_H, g_fb.width, CHAR_H, g_bg);
    fb_mark_dirty(0, 0, g_fb.width, g_rows * CHAR_H);
}

void fb_console_clear(void)
{
    if (!g_ready) {
        return;
    }
    fb_clear(g_bg);
    fb_present();
    g_col = g_row = 0;
}

static void fb_console_write(const char *s, u32 len)
{
    u32 i;
    for (i = 0; i < len; i++) {
        fb_console_putc(s[i]);
    }
    fb_present();
    fb_flush();
}

void fb_register_console(void)
{
    if (!g_ready || g_console_registered) {
        return;
    }
    g_cols = g_fb.width / CHAR_W;
    g_rows = g_fb.height / CHAR_H;
    g_col = g_row = 0;
    fb_console_clear();
    g_fb_console.name = "fb0";
    g_fb_console.write = fb_console_write;
    g_fb_console.read = 0;
    console_register(&g_fb_console);
    g_console_registered = 1;
    pr_info("fb0: text console %ux%u characters (%ux%u px cells)\n", g_cols,
            g_rows, CHAR_W, CHAR_H);
}
