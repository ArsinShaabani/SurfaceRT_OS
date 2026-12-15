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
