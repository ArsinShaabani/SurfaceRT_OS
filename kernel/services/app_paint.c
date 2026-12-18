/*
 * SurfaceRT_OS - Touch Sketchpad & Whiteboard (Modular App)
 *
 * Smooth 250 Hz continuous-stroke finger drawing with 8 colors, 3 brush sizes,
 * dark/light canvas toggle, eraser, and instant clear.
 */
#include <srtos/app.h>
#include <srtos/kernel.h>
#include <srtos/fb.h>
#include <srtos/input.h>

static const u32 g_palette[8] = {
    0x00FFFFFF, /* White */
    0x0000E5FF, /* Cyan */
    0x002ECC71, /* Emerald */
    0x00F1C40F, /* Gold */
    0x00FF7043, /* Coral */
    0x00FF4081, /* Pink */
    0x00B388FF, /* Violet */
    0x000A0F18, /* Eraser (matches dark canvas) */
};

static int g_color_idx = 1;
static int g_brush_r = 5;
static int g_prev_x = -1, g_prev_y = -1;
static int g_light_bg;

static void paint_enter(void)
{
    g_prev_x = -1;
    g_prev_y = -1;
}

static void paint_draw_toolbar(void)
{
    u32 w = fb_width();
    int i;
    fb_draw_round_card(20, 76, w - 40u, 54, 10, 0x00263D58, 0x00122032, 0x000C1624);

    for (i = 0; i < 8; i++) {
        u32 cx = 48u + (u32)i * 46u;
        u32 col = (i == 7) ? (g_light_bg ? 0x00F4F7FA : 0x000A0F18) : g_palette[i];
        fb_fill_circle((int)cx, 103, 15, col);
        fb_draw_circle((int)cx, 103, 16,
                       (i == g_color_idx) ? 0x00FFFFFF : 0x00405870);
        if (i == g_color_idx) {
            fb_draw_circle((int)cx, 103, 18, 0x0000E5FF);
        }
        if (i == 7) {
            fb_draw_text(cx - 4, 99, "E", g_light_bg ? 0x00202020 : 0x00A0B8D0, 0, 1);
        }
    }

    /* Brush sizes */
    {
        static const int sizes[3] = { 2, 5, 10 };
        for (i = 0; i < 3; i++) {
            u32 bx = 430u + (u32)i * 54u;
            fb_draw_round_card(bx, 84, 44, 38, 8,
                               g_brush_r == sizes[i] ? 0x0000E5FF : 0x002A4058,
                               0x0016283E, 0x000F1C2C);
            fb_fill_circle((int)bx + 22, 103, sizes[i] + 1, 0x00FFFFFF);
        }
    }

    /* Dark/Light paper + Clear buttons */
    fb_draw_round_card(604, 84, 118, 38, 8, 0x009B59B6, 0x00241838, 0x00181026);
    fb_draw_text(618, 96, g_light_bg ? "DARK BG" : "WHITE BG", 0x00FFFFFF, 0, 1);

    fb_draw_round_card(732, 84, 98, 38, 8, 0x00E74C3C, 0x00341414, 0x00220C0C);
    fb_draw_text(756, 96, "CLEAR", 0x00FFFFFF, 0, 1);
    fb_present();
}

static void paint_draw(void)
{
    u32 w = fb_width(), h = fb_height();
    u32 bg = g_light_bg ? 0x00F4F7FA : 0x000A0F18;

    ui_draw_app_chrome("Touch Sketchpad",
                       "250Hz Smooth Whiteboard & Finger Drawing",
                       0x00FF4081,
                       "Pick color/size above | Draw freely | Left-Edge Swipe = Home");
    paint_draw_toolbar();

    fb_draw_round_card(20, 140, w - 40u, h - 186u, 12,
                       0x002A4058, bg, bg);
}

static void paint_touch(u16 x, u16 y, int pressed, u8 gesture)
{
    u32 w = fb_width(), h = fb_height();
    int i;

    if (gesture == TOUCH_GESTURE_EDGE_BACK ||
        (!pressed && ui_hit_rect(x, y, 12, 12, 112, 40))) {
        app_return_home();
        return;
    }

    if (!pressed) {
        g_prev_x = -1;
        g_prev_y = -1;
        if (y >= 76 && y <= 132) {
            for (i = 0; i < 8; i++) {
                u32 cx = 48u + (u32)i * 46u;
                if (x + 20u >= cx && x <= cx + 20u) {
                    g_color_idx = i;
                    paint_draw_toolbar();
                    return;
                }
            }
            {
                static const int sizes[3] = { 2, 5, 10 };
                for (i = 0; i < 3; i++) {
                    if (ui_hit_rect(x, y, 430u + (u32)i * 54u, 84, 44, 38)) {
                        g_brush_r = sizes[i];
                        paint_draw_toolbar();
                        return;
                    }
                }
            }
            if (ui_hit_rect(x, y, 604, 84, 118, 38)) {
                g_light_bg = !g_light_bg;
                app_request_redraw();
            } else if (ui_hit_rect(x, y, 732, 84, 98, 38)) {
                app_request_redraw();
            }
        }
        return;
    }

    /* Smooth continuous stroke on canvas */
    if (y > 148u && (u32)y + 52u < h && x > 26u && (u32)x + 26u < w) {
        u32 col = (g_color_idx == 7)
                  ? (g_light_bg ? 0x00F4F7FA : 0x000A0F18)
                  : g_palette[g_color_idx];
        if (g_prev_x >= 0 && g_prev_y >= 0) {
            fb_draw_thick_line(g_prev_x, g_prev_y, (int)x, (int)y, g_brush_r, col);
        } else {
            fb_fill_circle((int)x, (int)y, g_brush_r, col);
        }
        g_prev_x = (int)x;
        g_prev_y = (int)y;
        fb_present();
    }
}

static void paint_button(u8 hw_btn)
{
    if (hw_btn == HW_BTN_VOL_UP) {
        g_color_idx = (g_color_idx + 1) % 7;
        paint_draw_toolbar();
    } else if (hw_btn == HW_BTN_VOL_DOWN) {
        app_request_redraw();
    } else if (hw_btn == HW_BTN_WINDOWS) {
        app_return_home();
    }
}

static const struct srt_app g_app_paint = {
    .id = "paint",
    .title = "Touch Sketchpad",
    .subtitle = "250Hz Smooth Paint & Notes",
    .badge = "DRAW",
    .accent = 0x00FF4081,
    .on_enter = paint_enter,
    .on_draw = paint_draw,
    .on_touch = paint_touch,
    .on_button = paint_button,
};

void app_paint_register(void)
{
    app_register(&g_app_paint);
}
