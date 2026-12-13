/*
 * SurfaceRT_OS - input core with genuine USB HID Usage Page 0x07 scancodes
 */
#include <srtos/input.h>
#include <srtos/kernel.h>
#include <srtos/clock.h>
#include <srtos/console.h>
#include <srtos/string.h>

#define INPUT_QUEUE 64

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

#ifndef SRTOS_HOST

static struct input_event queue[INPUT_QUEUE];
static volatile u32 head, tail;

int input_init(void)
{
    head = tail = 0;
    pr_info("input: core ready (%d event queue, USB HID page 0x07)\n",
            INPUT_QUEUE);
    return 0;
}

static void queue_push(const struct input_event *ev)
{
    u32 next = (head + 1u) % INPUT_QUEUE;
    if (next == tail) {
        return;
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
    ev.timestamp_ms = (u32)clock_uptime_ms();
    queue_push(&ev);
}

void input_inject_console(void)
{
}

#endif /* !SRTOS_HOST */
