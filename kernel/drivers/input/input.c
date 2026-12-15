/*
 * SurfaceRT_OS - input core, adaptive smooth touch filter & USB HID Page 0x07
 */
#include <srtos/input.h>
#include <srtos/kernel.h>
#include <srtos/clock.h>
#include <srtos/console.h>
#include <srtos/string.h>

#define INPUT_QUEUE 128

/* USB HID Usage Page 0x07 (Keyboard/Keypad) table */
static const char hid_plain[128] = {
    [0x04] = 'a',  [0x05] = 'b', [0x06] = 'c',  [0x07] = 'd',
    [0x08] = 'e',  [0x09] = 'f', [0x0A] = 'g',  [0x0B] = 'h',
    [0x0C] = 'i',  [0x0D] = 'j', [0x0E] = 'k',  [0x0F] = 'l',
    [0x10] = 'm',  [0x11] = 'n', [0x12] = 'o',  [0x13] = 'p',
    [0x14] = 'q',  [0x15] = 'r', [0x16] = 's',  [0x17] = 't',
    [0x18] = 'u',  [0x19] = 'v', [0x1A] = 'w',  [0x1B] = 'x',
    [0x1C] = 'y',  [0x1D] = 'z',
    [0x1E] = '1',  [0x1F] = '2', [0x20] = '3',  [0x21] = '4',
    [0x22] = '5',  [0x23] = '6', [0x24] = '7',  [0x25] = '8',
    [0x26] = '9',  [0x27] = '0',
    [0x28] = '\r', [0x29] = 27,  [0x2A] = 8,    [0x2B] = '\t',
    [0x2C] = ' ',  [0x2D] = '-', [0x2E] = '=',  [0x2F] = '[',
    [0x30] = ']',  [0x31] = '\\',[0x33] = ';',  [0x34] = '\'',
    [0x35] = '`',  [0x36] = ',', [0x37] = '.',  [0x38] = '/',
};

static const char hid_shift[128] = {
    [0x04] = 'A', [0x05] = 'B', [0x06] = 'C', [0x07] = 'D',
    [0x08] = 'E', [0x09] = 'F', [0x0A] = 'G', [0x0B] = 'H',
    [0x0C] = 'I', [0x0D] = 'J', [0x0E] = 'K', [0x0F] = 'L',
    [0x10] = 'M', [0x11] = 'N', [0x12] = 'O', [0x13] = 'P',
    [0x14] = 'Q', [0x15] = 'R', [0x16] = 'S', [0x17] = 'T',
    [0x18] = 'U', [0x19] = 'V', [0x1A] = 'W', [0x1B] = 'X',
    [0x1C] = 'Y', [0x1D] = 'Z',
    [0x1E] = '!', [0x1F] = '@', [0x20] = '#', [0x21] = '$',
    [0x22] = '%', [0x23] = '^', [0x24] = '&', [0x25] = '*',
    [0x26] = '(', [0x27] = ')',
    [0x2D] = '_', [0x2E] = '+', [0x2F] = '{', [0x30] = '}',
    [0x31] = '|', [0x33] = ':', [0x34] = '"', [0x35] = '~',
    [0x36] = '<', [0x37] = '>', [0x38] = '?',
};

char input_hid_translate(u8 hid_usage, u8 mods)
{
    int shifted = (mods & 0x22u) != 0; /* Left Shift (0x02) or Right Shift (0x20) */
    if (hid_usage >= 128) {
        return 0;
    }
    if (shifted && hid_shift[hid_usage]) {
        return hid_shift[hid_usage];
    }
    return hid_plain[hid_usage];
}

static inline s32 iabs32(s32 v) { return v < 0 ? -v : v; }

/* -------------------------------------------- 4-Point Touch Calibration --- */
void touch_cal_default(struct touch_cal *c)
{
    if (!c) return;
    memset(c, 0, sizeof(*c));
    c->magic = TOUCH_CAL_MAGIC;
    c->min_x = 0;
    c->max_x = 4095u;
    c->min_y = 0;
    c->max_y = 4095u;
    c->valid = 1;
}

void touch_cal_apply(const struct touch_cal *c, u16 raw_x, u16 raw_y,
                     u16 screen_w, u16 screen_h, u16 *out_x, u16 *out_y)
{
    s32 rx = c && c->swap_xy ? (s32)raw_y : (s32)raw_x;
    s32 ry = c && c->swap_xy ? (s32)raw_x : (s32)raw_y;
    s32 min_x = (c && c->valid) ? (s32)c->min_x : 0;
    s32 max_x = (c && c->valid && c->max_x > c->min_x) ? (s32)c->max_x : 4095;
    s32 min_y = (c && c->valid) ? (s32)c->min_y : 0;
    s32 max_y = (c && c->valid && c->max_y > c->min_y) ? (s32)c->max_y : 4095;
    s32 sx, sy;

    if (rx < min_x) rx = min_x;
    if (rx > max_x) rx = max_x;
    if (ry < min_y) ry = min_y;
    if (ry > max_y) ry = max_y;

    sx = ((rx - min_x) * (s32)(screen_w > 1u ? screen_w - 1u : 1u)) / (max_x - min_x);
    sy = ((ry - min_y) * (s32)(screen_h > 1u ? screen_h - 1u : 1u)) / (max_y - min_y);

    if (c && c->inv_x) sx = (s32)(screen_w - 1u) - sx;
    if (c && c->inv_y) sy = (s32)(screen_h - 1u) - sy;

    if (sx < 0) sx = 0;
    if (sx >= (s32)screen_w) sx = (s32)screen_w - 1;
    if (sy < 0) sy = 0;
    if (sy >= (s32)screen_h) sy = (s32)screen_h - 1;

    if (out_x) *out_x = (u16)sx;
    if (out_y) *out_y = (u16)sy;
}

/*
 * Computes calibration from 4 corner taps:
 *   0=Top-Left, 1=Top-Right, 2=Bottom-Right, 3=Bottom-Left
 * each placed at `margin_pct`% (e.g. 10%) inset from screen edges.
 */
int touch_cal_compute_4pt(struct touch_cal *c,
                          const u16 raw_x[4], const u16 raw_y[4],
                          u32 margin_pct)
{
    s32 dx_h, dy_h, dx_v, dy_v;
    s32 left, right, top, bot;
    s32 span_x, span_y, pad_x, pad_y;
    u8 swap_xy = 0, inv_x = 0, inv_y = 0;

    if (!c || !raw_x || !raw_y || margin_pct >= 40u) {
        return -1;
    }

    /* Detect if physical digitizer X/Y axes are swapped */
    dx_h = ((s32)raw_x[1] - (s32)raw_x[0]) + ((s32)raw_x[2] - (s32)raw_x[3]);
    dy_h = ((s32)raw_y[1] - (s32)raw_y[0]) + ((s32)raw_y[2] - (s32)raw_y[3]);
    dx_v = ((s32)raw_x[3] - (s32)raw_x[0]) + ((s32)raw_x[2] - (s32)raw_x[1]);
    dy_v = ((s32)raw_y[3] - (s32)raw_y[0]) + ((s32)raw_y[2] - (s32)raw_y[1]);

    if (iabs32(dy_h) > iabs32(dx_h) && iabs32(dx_v) > iabs32(dy_v)) {
        swap_xy = 1;
        left  = ((s32)raw_y[0] + (s32)raw_y[3]) / 2;
        right = ((s32)raw_y[1] + (s32)raw_y[2]) / 2;
        top   = ((s32)raw_x[0] + (s32)raw_x[1]) / 2;
        bot   = ((s32)raw_x[2] + (s32)raw_x[3]) / 2;
    } else {
        left  = ((s32)raw_x[0] + (s32)raw_x[3]) / 2;
        right = ((s32)raw_x[1] + (s32)raw_x[2]) / 2;
        top   = ((s32)raw_y[0] + (s32)raw_y[1]) / 2;
        bot   = ((s32)raw_y[2] + (s32)raw_y[3]) / 2;
    }

    if (right < left) { s32 tmp = left; left = right; right = tmp; inv_x = 1; }
    if (bot < top)    { s32 tmp = top;  top = bot;    bot = tmp;   inv_y = 1; }

    span_x = right - left;
    span_y = bot - top;
    if (span_x < 64 || span_y < 64) {
        return -1;
    }

    /* Extrapolate from inner margin box (100 - 2*margin)% to full 0..100% edge */
    pad_x = (span_x * (s32)margin_pct) / (s32)(100u - 2u * margin_pct);
    pad_y = (span_y * (s32)margin_pct) / (s32)(100u - 2u * margin_pct);
    left  = left > pad_x ? left - pad_x : 0;
    right = right + pad_x;
    top   = top > pad_y ? top - pad_y : 0;
    bot   = bot + pad_y;

    c->magic = TOUCH_CAL_MAGIC;
    c->min_x = (u16)left;
    c->max_x = (u16)(right > 65535 ? 65535 : right);
    c->min_y = (u16)top;
    c->max_y = (u16)(bot > 65535 ? 65535 : bot);
    c->swap_xy = swap_xy;
    c->inv_x = inv_x;
    c->inv_y = inv_y;
    c->valid = 1;
    return 0;
}

/* ------------------------------------------------ Adaptive Smooth Touch --- */
void touch_filter_init(struct touch_filter *tf)
{
    if (tf) {
        memset(tf, 0, sizeof(*tf));
    }
}

/*
 * Velocity-adaptive exponential smoothing (One-Euro inspired):
 *   - Small jitter (< 3 px) uses heavy damping (alpha ~ 0.25) for rock-steady taps.
 *   - Medium motion uses smooth tracking (alpha ~ 0.50).
 *   - Fast swipes / drags use crisp low-latency tracking (alpha ~ 0.82).
 * Also recognizes tap, double-tap, long-press (right-click), directional swipes,
 * and left-edge swipe-back.
 */
u8 touch_filter_update(struct touch_filter *tf, u16 raw_x, u16 raw_y,
                       int pressed, u32 now_ms, u16 screen_w, u16 screen_h)
{
    u8 gesture = TOUCH_GESTURE_NONE;
    if (!tf) {
        return TOUCH_GESTURE_NONE;
    }
    if (screen_w && raw_x >= screen_w) {
        raw_x = (u16)(screen_w - 1u);
    }
    if (screen_h && raw_y >= screen_h) {
        raw_y = (u16)(screen_h - 1u);
    }

    if (pressed) {
        tf->events++;
        if (!tf->down) {
            /* Finger touchdown: snap immediately for zero initial lag. */
            tf->down = 1;
            tf->down_ms = now_ms;
            tf->start_x = raw_x;
            tf->start_y = raw_y;
            tf->fx_q8 = (s32)raw_x << 8;
            tf->fy_q8 = (s32)raw_y << 8;
            tf->x = raw_x;
            tf->y = raw_y;
            tf->dx = 0;
            tf->dy = 0;
            tf->long_fired = 0;
            tf->moved = 0;
        } else {
            s32 prev_x = (s32)tf->x;
            s32 prev_y = (s32)tf->y;
            s32 rx_q8 = (s32)raw_x << 8;
            s32 ry_q8 = (s32)raw_y << 8;
            s32 dist = iabs32((s32)raw_x - prev_x) + iabs32((s32)raw_y - prev_y);
            s32 alpha;

            /* Velocity-adaptive alpha in Q8 (out of 256) */
            if (dist <= 2) {
                alpha = 48;   /* ~0.19: kill sub-pixel sensor jitter */
            } else if (dist <= 10) {
                alpha = 112;  /* ~0.44: silky slow drag */
            } else if (dist <= 32) {
                alpha = 176;  /* ~0.69: responsive tracking */
            } else {
                alpha = 224;  /* ~0.88: instant fast swipe */
            }

            tf->fx_q8 += ((rx_q8 - tf->fx_q8) * alpha) >> 8;
            tf->fy_q8 += ((ry_q8 - tf->fy_q8) * alpha) >> 8;

            tf->x = (u16)((tf->fx_q8 + 128) >> 8);
            tf->y = (u16)((tf->fy_q8 + 128) >> 8);
            tf->dx = (s16)((s32)tf->x - prev_x);
            tf->dy = (s16)((s32)tf->y - prev_y);

            if (iabs32((s32)tf->x - (s32)tf->start_x) > 18 ||
                iabs32((s32)tf->y - (s32)tf->start_y) > 18) {
                tf->moved = 1;
            }
            if (!tf->moved && !tf->long_fired &&
                (u32)(now_ms - tf->down_ms) >= 550u) {
                tf->long_fired = 1;
                gesture = TOUCH_GESTURE_LONG_PRESS;
            }
        }
    } else if (tf->down) {
        /* Finger lifted: classify tap / double-tap / swipe / edge-back */
        s32 total_dx = (s32)tf->x - (s32)tf->start_x;
        s32 total_dy = (s32)tf->y - (s32)tf->start_y;
        s32 adx = iabs32(total_dx);
        s32 ady = iabs32(total_dy);
        u32 dur = now_ms - tf->down_ms;

        tf->down = 0;
        tf->dx = 0;
        tf->dy = 0;

        if (!tf->long_fired) {
            if (!tf->moved && dur < 450u) {
                if (tf->last_tap_ms &&
                    (u32)(now_ms - tf->last_tap_ms) < 360u &&
                    iabs32((s32)tf->x - (s32)tf->last_tap_x) < 48 &&
                    iabs32((s32)tf->y - (s32)tf->last_tap_y) < 48) {
                    gesture = TOUCH_GESTURE_DOUBLE_TAP;
                    tf->last_tap_ms = 0;
                } else {
                    gesture = TOUCH_GESTURE_TAP;
                    tf->last_tap_ms = now_ms;
                    tf->last_tap_x = tf->x;
                    tf->last_tap_y = tf->y;
                }
            } else if (dur < 700u && (adx >= 80 || ady >= 80)) {
                if (tf->start_x < 48u && total_dx >= 80 && adx > ady) {
                    gesture = TOUCH_GESTURE_EDGE_BACK;
                } else if (adx >= ady) {
                    gesture = (total_dx > 0) ? TOUCH_GESTURE_SWIPE_RIGHT
                                             : TOUCH_GESTURE_SWIPE_LEFT;
                } else {
                    gesture = (total_dy > 0) ? TOUCH_GESTURE_SWIPE_DOWN
                                             : TOUCH_GESTURE_SWIPE_UP;
                }
            }
        }
    }

    return gesture;
}

#ifndef SRTOS_HOST

static struct input_event queue[INPUT_QUEUE];
static volatile u32 head, tail;
static struct touch_state g_touch;

int input_init(void)
{
    head = tail = 0;
    memset(&g_touch, 0, sizeof(g_touch));
    pr_info("input: core ready (%d event queue, smooth touch + USB HID 0x07)\n",
            INPUT_QUEUE);
    return 0;
}

static void queue_push(const struct input_event *ev)
{
    u32 next = (head + 1u) % INPUT_QUEUE;
    if (next == tail) {
        /* Drop oldest move event rather than losing a release/gesture/key */
        if (queue[tail].type == INPUT_POINTER_MOVE ||
            (queue[tail].type == INPUT_TOUCH && queue[tail].code == TOUCH_GESTURE_NONE &&
             queue[tail].pressed)) {
            tail = (tail + 1u) % INPUT_QUEUE;
        } else {
            return;
        }
    }
    queue[head] = *ev;
    head = next;
}

int input_poll(struct input_event *ev)
{
    if (tail == head) {
        return 0;
    }
    *ev = queue[tail];
    tail = (tail + 1u) % INPUT_QUEUE;
    return 1;
}

void input_report_key_mod(u8 code, u8 mods, int pressed)
{
    struct input_event ev;
    memset(&ev, 0, sizeof(ev));
    ev.type = INPUT_KEY;
    ev.code = code;
    ev.mods = mods;
    ev.pressed = (u8)(pressed ? 1 : 0);
    ev.timestamp_ms = (u32)clock_uptime_ms();
    queue_push(&ev);

    if (pressed) {
        char c = input_hid_translate(code, mods);
        if (c) {
            extern void shell_feed_char(char c);
            shell_feed_char(c);
        }
    }
}

void input_report_key(u8 code, int pressed)
{
    input_report_key_mod(code, 0, pressed);
}

void input_report_hw_button(u8 btn, int pressed)
{
    struct input_event ev;
    memset(&ev, 0, sizeof(ev));
    ev.type = INPUT_HW_BUTTON;
    ev.code = btn;
    ev.pressed = (u8)(pressed ? 1 : 0);
    ev.timestamp_ms = (u32)clock_uptime_ms();
    queue_push(&ev);
}

void input_report_pointer(u16 x, u16 y, int buttons)
{
    struct input_event ev;
    memset(&ev, 0, sizeof(ev));
    ev.type = INPUT_POINTER_MOVE;
    ev.x = x;
    ev.y = y;
    ev.code = (u8)buttons;
    ev.pressed = (u8)(buttons ? 1 : 0);
    ev.timestamp_ms = (u32)clock_uptime_ms();
    g_touch.dx = (s16)((s32)x - (s32)g_touch.x);
    g_touch.dy = (s16)((s32)y - (s32)g_touch.y);
    g_touch.x = x;
    g_touch.y = y;
    g_touch.down = buttons ? 1 : 0;
    g_touch.events++;
    queue_push(&ev);
}

void input_report_touch(u16 x, u16 y, int pressed, u8 gesture)
{
    struct input_event ev;
    memset(&ev, 0, sizeof(ev));
    ev.type = INPUT_TOUCH;
    ev.x = x;
    ev.y = y;
    ev.pressed = (u8)(pressed ? 1 : 0);
    ev.code = gesture;
    ev.timestamp_ms = (u32)clock_uptime_ms();
    g_touch.dx = (s16)((s32)x - (s32)g_touch.x);
    g_touch.dy = (s16)((s32)y - (s32)g_touch.y);
    g_touch.x = x;
    g_touch.y = y;
    g_touch.down = pressed ? 1 : 0;
    if (gesture != TOUCH_GESTURE_NONE) {
        g_touch.last_gesture = gesture;
    }
    g_touch.events++;
    queue_push(&ev);
}

void input_get_touch_state(struct touch_state *out)
{
    if (out) {
        *out = g_touch;
    }
}

void input_inject_console(void)
{
}

#endif /* !SRTOS_HOST */
