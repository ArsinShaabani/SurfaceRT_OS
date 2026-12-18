/* SurfaceRT_OS - framebuffer and compositor */
#ifndef SRTOS_FB_H
#define SRTOS_FB_H

#include <srtos/types.h>
#include <srtos/bootinfo.h>

/* Pixel format helpers: everything internal is 0xAARRGGBB */
#define FB_RGB(r, g, b) (0xFF000000u | ((u32)(r) << 16) | ((u32)(g) << 8) | (u32)(b))

struct fb_surface {
    u32 *pixels;      /* virtual (identity mapped) address */
    u32 phys;
    u32 width;
    u32 height;
    u32 stride;       /* pixels per line */
    u32 bpp;
    u32 format;
    u32 bytes_per_pixel;
};

void fb_init(const struct srt_framebuffer *info);
void fb_enable_backbuffer(void);
int fb_has_backbuffer(void);
void fb_present(void);
void fb_present_rect(u32 x, u32 y, u32 w, u32 h);
void fb_cursor_update(u32 x, u32 y, int visible);
void fb_gfx_stats(u32 *last_present_us, u32 *presents, int *vsync_ok);
int dc_wait_vsync(u32 timeout_ms);
const char *dc_gfx_status_str(void);
int fb_available(void);
struct fb_surface *fb_get(void);
u32 fb_width(void);
u32 fb_height(void);
u32 fb_stride(void);

void fb_clear(u32 argb);
void fb_putpixel(u32 x, u32 y, u32 argb);
void fb_fill_rect(u32 x, u32 y, u32 w, u32 h, u32 argb);
void fb_hline(u32 x, u32 y, u32 w, u32 argb);
int fb_blit(u32 x, u32 y, u32 w, u32 h, const void *pixels, u32 stride);
int fb_blit_raw(u32 x, u32 y, u32 w, u32 h, const void *pixels, u32 stride,
                u32 format);
int fb_blit_scaled(u32 dst_x, u32 dst_y, u32 src_w, u32 src_h, u32 scale,
                   const u32 *pixels, int scanlines);
void fb_flush(void);
void fb_draw_text(u32 x, u32 y, const char *text, u32 fg, u32 bg, u32 scale);
void fb_draw_box(u32 x, u32 y, u32 w, u32 h, u32 border, u32 fill);
void fb_draw_bar(u32 x, u32 y, u32 w, u32 h, int percent, u32 fg, u32 bg);
void fb_fill_gradient_v(u32 x, u32 y, u32 w, u32 h, u32 top_argb, u32 bot_argb);
void fb_fill_circle(int cx, int cy, int r, u32 argb);
void fb_draw_circle(int cx, int cy, int r, u32 argb);
void fb_draw_line(int x0, int y0, int x1, int y1, u32 argb);
void fb_draw_thick_line(int x0, int y0, int x1, int y1, int radius, u32 argb);
void fb_fill_round_rect(u32 x, u32 y, u32 w, u32 h, u32 r, u32 argb);
void fb_draw_round_card(u32 x, u32 y, u32 w, u32 h, u32 r,
                        u32 border, u32 top_fill, u32 bot_fill);
void fb_draw_icon(u32 x, u32 y, u32 size, const char *badge, u32 accent);
void fb_draw_cursor(u32 x, u32 y);
int fb_set_backlight(int percent);
int fb_get_backlight(void);
int fb_set_screen_power(int on);
int fb_is_screen_on(void);

/* Console on the framebuffer */
void fb_register_console(void);
void fb_console_clear(void);
void fb_console_scroll(void);
void fb_console_set_enabled(int enabled);
int fb_console_is_enabled(void);

#endif
