/* SurfaceRT_OS - input events, smooth touch filter & USB HID Usage Page 0x07 */
#ifndef SRTOS_INPUT_H
#define SRTOS_INPUT_H

#include <srtos/types.h>

enum input_type {
    INPUT_KEY = 1,
    INPUT_POINTER_MOVE,
    INPUT_POINTER_BUTTON,
    INPUT_TOUCH,
    INPUT_HW_BUTTON,
};

enum hw_button_code {
    HW_BTN_POWER = 1,
    HW_BTN_WINDOWS,
    HW_BTN_VOL_UP,
    HW_BTN_VOL_DOWN,
    HW_BTN_HALL,
};

enum touch_gesture {
    TOUCH_GESTURE_NONE = 0,
    TOUCH_GESTURE_TAP,
    TOUCH_GESTURE_DOUBLE_TAP,
    TOUCH_GESTURE_LONG_PRESS,
    TOUCH_GESTURE_SWIPE_LEFT,
    TOUCH_GESTURE_SWIPE_RIGHT,
    TOUCH_GESTURE_SWIPE_UP,
    TOUCH_GESTURE_SWIPE_DOWN,
    TOUCH_GESTURE_EDGE_BACK,
};

struct input_event {
    u8 type;
    u8 code;      /* key usage, hw_button_code, or touch_gesture */
    u8 pressed;
    u8 mods;
    u16 x, y;
    u32 timestamp_ms;
};

/* Adaptive EMA + jitter-suppression + gesture state machine (host testable). */
struct touch_filter {
    int down;
    u32 down_ms;
    u32 last_tap_ms;
    u16 last_tap_x;
    u16 last_tap_y;
    u16 start_x;
    u16 start_y;
    s32 fx_q8;     /* Q8.8 fixed-point smoothed X */
    s32 fy_q8;     /* Q8.8 fixed-point smoothed Y */
    u16 x;
    u16 y;
    s16 dx;
    s16 dy;
    u8 long_fired;
    u8 moved;
    u32 events;
};

struct touch_state {
    int down;
    u16 x;
    u16 y;
    s16 dx;
    s16 dy;
    u8 last_gesture;
    u32 events;
};

/* 4-point affine/linear digitizer calibration (persisted in /srtos/touchcal.cfg) */
struct touch_cal {
    u32 magic;     /* 0x5443414Cu = "TCAL" */
    u16 min_x;
    u16 max_x;
    u16 min_y;
    u16 max_y;
    u8 swap_xy;
    u8 inv_x;
    u8 inv_y;
    u8 valid;
};

/* Parsed HID Report Descriptor layout for touch/digitizer input reports */
struct hid_touch_layout {
    int valid;
    u8 report_id;    /* 0 = no report ID byte */
    u8 has_tip;
    u16 tip_bit;     /* bit offset from start of report payload (after wLength) */
    u16 x_bit;
    u16 x_bits;
    u32 x_min;
    u32 x_max;
    u16 y_bit;
    u16 y_bits;
    u32 y_min;
    u32 y_max;
};

int hid_parse_touch_report_desc(const u8 *desc, u32 len,
                                struct hid_touch_layout *out);
u32 hid_extract_bits(const u8 *buf, u32 buf_len, u16 bit_off, u16 bit_len);
void touch_get_debug_info(char *buf, u32 cap);

/* Global USB/Cover mouse cursor state */
void input_report_mouse_rel(s8 dx, s8 dy, u8 buttons);
void input_get_mouse_state(u16 *x, u16 *y, u8 *buttons, int *active);

/* Unified Console Gamepad (USB Xbox 360 / XInput + Generic USB HID) */
#define GP_UP      (1u << 0)
#define GP_DOWN    (1u << 1)
#define GP_LEFT    (1u << 2)
#define GP_RIGHT   (1u << 3)
#define GP_A       (1u << 4)
#define GP_B       (1u << 5)
#define GP_X       (1u << 6)
#define GP_Y       (1u << 7)
#define GP_L       (1u << 8)
#define GP_R       (1u << 9)
#define GP_START   (1u << 10)
#define GP_SELECT  (1u << 11)

struct gamepad_state {
    int connected;
    u16 buttons;
    s8 lx, ly;
    s8 rx, ry;
};

int gamepad_decode_xinput(const u8 *rep, u32 len, struct gamepad_state *out);
int gamepad_decode_hid(const u8 *rep, u32 len, struct gamepad_state *out);
void input_report_gamepad(const struct gamepad_state *gp);
void input_get_gamepad(struct gamepad_state *out);

#define TOUCH_CAL_MAGIC 0x5443414Cu

void touch_cal_default(struct touch_cal *c);
void touch_cal_apply(const struct touch_cal *c, u16 raw_x, u16 raw_y,
                     u16 screen_w, u16 screen_h, u16 *out_x, u16 *out_y);
int touch_cal_compute_4pt(struct touch_cal *c,
                          const u16 raw_x[4], const u16 raw_y[4],
                          u32 margin_pct);

void touch_get_cal(struct touch_cal *out);
void touch_set_cal(const struct touch_cal *in);
void touch_get_raw_last(u16 *rx, u16 *ry, int *down);
int touch_save_cal(void);
int touch_load_cal(void);

void touch_filter_init(struct touch_filter *tf);
u8 touch_filter_update(struct touch_filter *tf, u16 raw_x, u16 raw_y,
                       int pressed, u32 now_ms, u16 screen_w, u16 screen_h);

int input_init(void);
void input_report_key(u8 code, int pressed);
void input_report_key_mod(u8 code, u8 mods, int pressed);
void input_report_hw_button(u8 btn, int pressed);
void input_report_pointer(u16 x, u16 y, int buttons);
void input_report_touch(u16 x, u16 y, int pressed, u8 gesture);
void input_get_touch_state(struct touch_state *out);
int input_poll(struct input_event *ev);
char input_hid_translate(u8 hid_usage, u8 mods);
void input_inject_console(void);

#endif
