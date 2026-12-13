/* SurfaceRT_OS - input events & USB HID Usage Page 0x07 translation */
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

struct input_event {
    u8 type;
    u8 code;
    u8 pressed;
    u8 mods;
    u16 x, y;
    u32 timestamp_ms;
};

int input_init(void);
void input_report_key(u8 code, int pressed);
void input_report_key_mod(u8 code, u8 mods, int pressed);
void input_report_hw_button(u8 btn, int pressed);
void input_report_pointer(u16 x, u16 y, int buttons);
int input_poll(struct input_event *ev);
char input_hid_translate(u8 hid_usage, u8 mods);
void input_inject_console(void);

#endif
