/*
 * SurfaceRT_OS - Graphical Touch Calculator (Modular App)
 */
#include <srtos/app.h>
#include <srtos/kernel.h>
#include <srtos/fb.h>
#include <srtos/input.h>
#include <srtos/string.h>

static s64 g_acc;
static s64 g_cur;
static char g_op;
static int g_fresh = 1;
static int g_err;

static const char *g_keys[4][4] = {
    { "7", "8", "9", "/" },
    { "4", "5", "6", "*" },
    { "1", "2", "3", "-" },
    { "C", "0", "=", "+" },
};

static void calc_apply(void)
{
    if (!g_op) {
        g_acc = g_cur;
        return;
    }
    if (g_op == '+') g_acc += g_cur;
    else if (g_op == '-') g_acc -= g_cur;
    else if (g_op == '*') g_acc *= g_cur;
    else if (g_op == '/') {
        if (g_cur == 0) {
            g_err = 1;
            g_acc = 0;
        } else {
            g_acc /= g_cur;
        }
    }
    g_cur = g_acc;
}

static void calc_press(const char *k)
{
    if (!k) return;
    if (k[0] == 'C') {
        g_acc = 0; g_cur = 0; g_op = 0; g_fresh = 1; g_err = 0;
        return;
    }
    if (k[0] >= '0' && k[0] <= '9') {
        g_err = 0;
        if (g_fresh) {
            g_cur = (s64)(k[0] - '0');
            g_fresh = 0;
        } else if (g_cur < 999999999999ll && g_cur > -999999999999ll) {
            g_cur = g_cur * 10 + (s64)(k[0] - '0');
        }
        return;
    }
    if (k[0] == '=') {
        calc_apply();
        g_op = 0;
        g_fresh = 1;
        return;
    }
    if (k[0] == '+' || k[0] == '-' || k[0] == '*' || k[0] == '/') {
        if (!g_fresh) {
            calc_apply();
        }
        g_op = k[0];
        g_fresh = 1;
    }
}

static void calc_draw(void)
{
    u32 w = fb_width();
    u32 cw = 460;
    u32 cx = (w > cw) ? (w - cw) / 2u : 16u;
    char disp[48];
    int r, c;

    ui_draw_app_chrome("Calculator",
                       "Touch & Keyboard Quick Calculator",
                       0x0000BFA5,
                       "Tap buttons or type 0-9 + - * / Enter | Esc / < HOME to exit");

    /* Display screen card */
    fb_draw_round_card(cx, 88, cw, 92, 14, 0x0000BFA5, 0x000D1D2B, 0x0008121C);
    if (g_err) {
        strlcpy(disp, "DIV BY ZERO", sizeof(disp));
    } else if (g_op && g_fresh) {
        snprintf(disp, sizeof(disp), "%lld %c", g_acc, g_op);
    } else {
        snprintf(disp, sizeof(disp), "%lld", g_cur);
    }
    fb_draw_text(cx + 26, 118, disp, 0x0060FFE0, 0, 4);

    /* 4x4 Rounded Keypad */
    for (r = 0; r < 4; r++) {
        for (c = 0; c < 4; c++) {
            u32 bx = cx + (u32)c * 118u;
            u32 by = 198u + (u32)r * 86u;
            const char *lbl = g_keys[r][c];
            int is_op = (c == 3 || lbl[0] == '=');
            int is_clr = (lbl[0] == 'C');
            u32 border = is_clr ? 0x00E74C3C : (is_op ? 0x0000BFA5 : 0x002B425E);
            u32 top = is_clr ? 0x003A1618 : (is_op ? 0x00103834 : 0x00162538);
            u32 bot = is_clr ? 0x00240E10 : (is_op ? 0x000A2422 : 0x000E1826);
            fb_draw_round_card(bx, by, 106, 74, 12, border, top, bot);
            fb_draw_text(bx + 42, by + 24, lbl, 0x00FFFFFF, 0, 3);
        }
    }
}

static void calc_touch(u16 x, u16 y, int pressed, u8 gesture)
{
    u32 w = fb_width();
    u32 cw = 460;
    u32 cx = (w > cw) ? (w - cw) / 2u : 16u;
    int r, c;

    if (gesture == TOUCH_GESTURE_EDGE_BACK ||
        (!pressed && ui_hit_rect(x, y, 12, 12, 112, 40))) {
        app_return_home();
        return;
    }
    if (pressed) return;

    for (r = 0; r < 4; r++) {
        for (c = 0; c < 4; c++) {
            u32 bx = cx + (u32)c * 118u;
            u32 by = 198u + (u32)r * 86u;
            if (ui_hit_rect(x, y, bx, by, 106, 74)) {
                calc_press(g_keys[r][c]);
                app_request_redraw();
                return;
            }
        }
    }
}

static void calc_key(u8 hid_code, u8 mods, char ch, int pressed)
{
    char s[2];
    (void)mods;
    if (!pressed) return;
    if (hid_code == 0x29u) { app_return_home(); return; }
    if (ch == '\r') ch = '=';
    if (ch == 'c' || ch == 'C') ch = 'C';
    s[0] = ch; s[1] = 0;
    calc_press(s);
    app_request_redraw();
}

static void calc_button(u8 hw_btn)
{
    if (hw_btn == HW_BTN_WINDOWS) app_return_home();
}

static const struct srt_app g_app_calc = {
    .id = "calc",
    .title = "Calculator",
    .subtitle = "Graphical Touch Calculator",
    .badge = "CALC",
    .accent = 0x0000BFA5,
    .on_draw = calc_draw,
    .on_touch = calc_touch,
    .on_key = calc_key,
    .on_button = calc_button,
};

void app_calc_register(void)
{
    app_register(&g_app_calc);
}
