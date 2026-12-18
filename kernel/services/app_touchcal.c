/*
 * SurfaceRT_OS - Interactive 4-Point Touch Calibrator & Live Accuracy Tester
 *
 * Guides the user through 4 glowing corner crosshair targets, captures raw
 * HID-over-I2C digitizer coordinates, computes exact scale/offset/swap/invert,
 * persists to /srtos/touchcal.cfg, and provides a live neon trail test canvas.
 */
#include <srtos/app.h>
#include <srtos/kernel.h>
#include <srtos/fb.h>
#include <srtos/input.h>
#include <srtos/string.h>

#define CAL_MARGIN_PCT 10u

static int g_mode; /* 0 = 4-point calibration wizard, 1 = live test pad */
static int g_step; /* 0..3 corner index */
static u16 g_raw_x[4];
static u16 g_raw_y[4];
static int g_prev_x = -1, g_prev_y = -1;
static char g_msg[96] = "Tap the center of the glowing crosshair target";

static void target_xy(int step, u32 *tx, u32 *ty)
{
    u32 w = fb_width(), h = fb_height();
    u32 mx = (w * CAL_MARGIN_PCT) / 100u;
    u32 my = (h * CAL_MARGIN_PCT) / 100u;
    if (my < 90u) my = 90u;
    switch (step & 3) {
    case 0: *tx = mx;      *ty = my;      break;
    case 1: *tx = w - mx;  *ty = my;      break;
    case 2: *tx = w - mx;  *ty = h - my;  break;
    default:*tx = mx;      *ty = h - my;  break;
    }
}

static void cal_enter(void)
{
    g_mode = 0;
    g_step = 0;
    g_prev_x = -1;
    g_prev_y = -1;
    strlcpy(g_msg, "Step 1/4: Tap the TOP-LEFT crosshair target", sizeof(g_msg));
}

static void cal_draw(void)
{
    u32 w = fb_width(), h = fb_height();
    struct touch_cal c;
    char info[112];

    touch_get_cal(&c);
    ui_draw_app_chrome("Touch Calibration & Tester", g_msg, 0x0000D2FF,
                       "4-Point Calibration saves automatically to /srtos/touchcal.cfg");

    if (g_mode == 0) {
        u32 tx, ty;
        target_xy(g_step, &tx, &ty);

        /* Center instruction card */
        fb_draw_round_card(w / 2u - 240u, h / 2u - 90u, 480, 180, 14,
                           0x0000D2FF, 0x0013253B, 0x000B1624);
        snprintf(info, sizeof(info), "TARGET %d OF 4", g_step + 1);
        fb_draw_text(w / 2u - 96u, h / 2u - 64u, info, 0x0060F0FF, 0, 3);
        fb_draw_text(w / 2u - 190u, h / 2u - 18u,
                     "Press & release the glowing crosshair", 0x00FFFFFF, 0, 2);
        snprintf(info, sizeof(info), "Active Cal: X[%u..%u] Y[%u..%u] swap=%u inv=%u/%u",
                 c.min_x, c.max_x, c.min_y, c.max_y, c.swap_xy, c.inv_x, c.inv_y);
        fb_draw_text(w / 2u - 210u, h / 2u + 20u, info, 0x0090C0D8, 0, 1);

        /* Skip to Test Pad button */
        fb_draw_round_card(w / 2u - 100u, h / 2u + 44u, 200, 36, 8,
                           0x002ECC71, 0x00143424, 0x000E2418);
        fb_draw_text(w / 2u - 62u, h / 2u + 54u, "OPEN TEST PAD", 0x00FFFFFF, 0, 1);

        /* Glowing crosshair target */
        fb_draw_circle((int)tx, (int)ty, 30, 0x0000A8E8);
        fb_draw_circle((int)tx, (int)ty, 20, 0x0060F0FF);
        fb_draw_circle((int)tx, (int)ty, 10, 0x00FFFFFF);
        fb_draw_line((int)tx - 38, (int)ty, (int)tx + 38, (int)ty, 0x0060F0FF);
        fb_draw_line((int)tx, (int)ty - 38, (int)tx, (int)ty + 38, 0x0060F0FF);
        fb_fill_circle((int)tx, (int)ty, 4, 0x00FF4070);
    } else {
        /* Live Smoothness & Accuracy Test Pad */
        fb_draw_round_card(24, 82, w - 48u, 52, 10, 0x00243B55, 0x00122032, 0x000C1624);

        fb_draw_round_card(36, 90, 154, 36, 8, 0x0000D2FF, 0x00143048, 0x000E2034);
        fb_draw_text(50, 101, "RE-CALIBRATE", 0x00FFFFFF, 0, 1);

        fb_draw_round_card(202, 90, 120, 36, 8, 0x009B59B6, 0x00241634, 0x00181024);
        fb_draw_text(218, 101, "SWAP X/Y", 0x00FFFFFF, 0, 1);

        fb_draw_round_card(334, 90, 100, 36, 8, 0x00E67E22, 0x00342010, 0x0022140A);
        fb_draw_text(352, 101, "FLIP X", 0x00FFFFFF, 0, 1);

        fb_draw_round_card(446, 90, 100, 36, 8, 0x00E67E22, 0x00342010, 0x0022140A);
        fb_draw_text(464, 101, "FLIP Y", 0x00FFFFFF, 0, 1);

        fb_draw_round_card(558, 90, 130, 36, 8, 0x00E74C3C, 0x00341414, 0x00220C0C);
        fb_draw_text(572, 101, "RESET DEF", 0x00FFFFFF, 0, 1);

        fb_draw_round_card(700, 90, 110, 36, 8, 0x002ECC71, 0x00143424, 0x000C2218);
        fb_draw_text(722, 101, "CLEAR", 0x00FFFFFF, 0, 1);

        /* Test canvas */
        fb_draw_round_card(24, 148, w - 48u, h - 196u, 12,
                           0x002A4058, 0x00070C14, 0x00050810);
        fb_draw_text(44, 164,
                     "Drag your finger here to verify 250Hz smooth trail & pixel accuracy!",
                     0x00507090, 0, 2);
        {
            char dbg[160];
            touch_get_debug_info(dbg, sizeof(dbg));
            fb_draw_text(44, 194, dbg, 0x0070C0E0, 0, 1);
        }
    }
}

static void cal_touch(u16 x, u16 y, int pressed, u8 gesture)
{
    u32 w = fb_width(), h = fb_height();

    if (gesture == TOUCH_GESTURE_EDGE_BACK ||
        (!pressed && ui_hit_rect(x, y, 12, 12, 112, 40))) {
        app_return_home();
        return;
    }

    if (g_mode == 0) {
        if (pressed) return;
        if (ui_hit_rect(x, y, w / 2u - 100u, h / 2u + 44u, 200, 36)) {
            g_mode = 1;
            strlcpy(g_msg, "Live Touch Accuracy Test Pad", sizeof(g_msg));
            app_request_redraw();
            return;
        }
        {
            u16 rx = 0, ry = 0;
            int rdown = 0;
            touch_get_raw_last(&rx, &ry, &rdown);
            /* Fallback to scaled coords if testing via simulated pointer */
            if (rx == 0 && ry == 0) {
                rx = (u16)(((u32)x * 4095u) / (w ? w : 1u));
                ry = (u16)(((u32)y * 4095u) / (h ? h : 1u));
            }
            g_raw_x[g_step] = rx;
            g_raw_y[g_step] = ry;
            g_step++;
            if (g_step >= 4) {
                struct touch_cal nc;
                if (touch_cal_compute_4pt(&nc, g_raw_x, g_raw_y, CAL_MARGIN_PCT) == 0) {
                    touch_set_cal(&nc);
                    (void)touch_save_cal();
                    snprintf(g_msg, sizeof(g_msg),
                             "Calibrated & Saved! X[%u..%u] Y[%u..%u] swap=%u",
                             nc.min_x, nc.max_x, nc.min_y, nc.max_y, nc.swap_xy);
                } else {
                    strlcpy(g_msg, "Calibration points too close - kept previous cal", sizeof(g_msg));
                }
                g_mode = 1;
                g_step = 0;
            } else {
                static const char *names[4] = {
                    "TOP-LEFT", "TOP-RIGHT", "BOTTOM-RIGHT", "BOTTOM-LEFT"
                };
                snprintf(g_msg, sizeof(g_msg), "Step %d/4: Tap the %s crosshair target",
                         g_step + 1, names[g_step]);
            }
            app_request_redraw();
        }
        return;
    }

    /* Mode 1: Live Test Pad */
    if (!pressed) {
        g_prev_x = -1;
        g_prev_y = -1;
        if (y >= 82 && y <= 136) {
            struct touch_cal c;
            touch_get_cal(&c);
            if (ui_hit_rect(x, y, 36, 90, 154, 36)) {
                cal_enter();
            } else if (ui_hit_rect(x, y, 202, 90, 120, 36)) {
                c.swap_xy = !c.swap_xy; touch_set_cal(&c); (void)touch_save_cal();
                snprintf(g_msg, sizeof(g_msg), "Toggled Swap X/Y = %u (saved)", c.swap_xy);
            } else if (ui_hit_rect(x, y, 334, 90, 100, 36)) {
                c.inv_x = !c.inv_x; touch_set_cal(&c); (void)touch_save_cal();
                snprintf(g_msg, sizeof(g_msg), "Toggled Flip X = %u (saved)", c.inv_x);
            } else if (ui_hit_rect(x, y, 446, 90, 100, 36)) {
                c.inv_y = !c.inv_y; touch_set_cal(&c); (void)touch_save_cal();
                snprintf(g_msg, sizeof(g_msg), "Toggled Flip Y = %u (saved)", c.inv_y);
            } else if (ui_hit_rect(x, y, 558, 90, 130, 36)) {
                touch_cal_default(&c); touch_set_cal(&c); (void)touch_save_cal();
                strlcpy(g_msg, "Reset to default 0..4095 calibration", sizeof(g_msg));
            } else if (ui_hit_rect(x, y, 700, 90, 110, 36)) {
                /* Clear triggers redraw */
            }
            app_request_redraw();
        }
        return;
    }

    /* Draw live glowing trail on canvas without full-screen flicker */
    if (y > 154u && (u32)y + 54u < h && x > 30u && (u32)x + 30u < w) {
        if (g_prev_x >= 0 && g_prev_y >= 0) {
            fb_draw_thick_line(g_prev_x, g_prev_y, (int)x, (int)y, 4, 0x0000E8FF);
        } else {
            fb_fill_circle((int)x, (int)y, 5, 0x00FF5090);
        }
        g_prev_x = (int)x;
        g_prev_y = (int)y;
        fb_present();
    }
}

static void cal_button(u8 hw_btn)
{
    if (hw_btn == HW_BTN_WINDOWS) app_return_home();
}

static const struct srt_app g_app_touchcal = {
    .id = "touchcal",
    .title = "Touch Calibrator",
    .subtitle = "4-Point Cal + 250Hz Test Pad",
    .badge = "CAL",
    .accent = 0x0000D2FF,
    .on_enter = cal_enter,
    .on_draw = cal_draw,
    .on_touch = cal_touch,
    .on_button = cal_button,
};

void app_touchcal_register(void)
{
    app_register(&g_app_touchcal);
}
