/*
 * SurfaceRT_OS - Ultra-Smooth HID-over-I2C touchscreen driver (Surface 2 / RT)
 *
 * Probes the touchscreen I2C bus for a Microsoft HID-over-I2C 1.00 descriptor
 * (Atmel maXTouch mXT1664S on Surface 2 I2C-1 @ 0x4B), wakes the digitizer,
 * polls at adaptive 250 Hz (4 ms active / 12 ms idle), and feeds coordinates
 * through the velocity-adaptive EMA smoothing & gesture recognizer.
 */
#include <srtos/kernel.h>
#include <srtos/i2c.h>
#include <srtos/input.h>
#include <srtos/fb.h>
#include <srtos/clock.h>
#include <srtos/sched.h>
#include <srtos/vfs.h>
#include <srtos/string.h>
#include <srtos/soc.h>

#ifndef PLATFORM_TOUCH_I2C_BUS
#define PLATFORM_TOUCH_I2C_BUS 1
#endif
#ifndef PLATFORM_TOUCH_I2C_ADDR
#define PLATFORM_TOUCH_I2C_ADDR 0x4B
#endif

static struct {
    int present;
    int bus;
    u8 addr;
    u16 input_reg;
    u16 max_input_len;
    u16 cmd_reg;
    u16 data_reg;
    u16 vid;
    u16 pid;
    u32 max_x;
    u32 max_y;
    u16 last_raw_x;
    u16 last_raw_y;
    int last_raw_down;
    struct touch_cal cal;
    struct touch_filter filter;
    char status[64];
} T;

void touch_get_cal(struct touch_cal *out)
{
    if (out) *out = T.cal;
}

void touch_set_cal(const struct touch_cal *in)
{
    if (in && in->valid) {
        T.cal = *in;
        T.cal.magic = TOUCH_CAL_MAGIC;
    }
}

void touch_get_raw_last(u16 *rx, u16 *ry, int *down)
{
    if (rx) *rx = T.last_raw_x;
    if (ry) *ry = T.last_raw_y;
    if (down) *down = T.last_raw_down;
}

int touch_save_cal(void)
{
    return vfs_write_file("/srtos/touchcal.cfg", &T.cal, sizeof(T.cal));
}

int touch_load_cal(void)
{
    struct touch_cal c;
    u32 len = 0;
    if (vfs_read_file("/srtos/touchcal.cfg", &c, sizeof(c), &len) == 0 &&
        len == sizeof(c) && c.magic == TOUCH_CAL_MAGIC && c.valid) {
        T.cal = c;
        pr_info("touch: loaded calibration [%u..%u, %u..%u] swap=%u inv=%u/%u\n",
                c.min_x, c.max_x, c.min_y, c.max_y, c.swap_xy, c.inv_x, c.inv_y);
        return 0;
    }
    return -1;
}

const char *touch_status_str(void)
{
    return T.status[0] ? T.status : "not probed";
}

static inline u16 le16(const u8 *p)
{
    return (u16)p[0] | ((u16)p[1] << 8);
}

static int probe_hid_desc(int bus, u8 addr)
{
    static const u16 desc_regs[3] = { 0x0001u, 0x0000u, 0x0020u };
    u8 tx[2], desc[30];
    unsigned i;

    for (i = 0; i < ARRAY_SIZE(desc_regs); i++) {
        tx[0] = (u8)(desc_regs[i] & 0xFFu);
        tx[1] = (u8)(desc_regs[i] >> 8);
        memset(desc, 0, sizeof(desc));
        if (i2c_xfer_buf(bus, addr, tx, 2u, desc, sizeof(desc)) == 0) {
            u16 hlen = le16(desc + 0);
            u16 bcd = le16(desc + 2);
            u16 in_reg = le16(desc + 10);
            u16 max_in = le16(desc + 8);
            if (hlen == 30u && bcd == 0x0100u && max_in >= 4u && max_in <= 256u) {
                T.present = 1;
                T.bus = bus;
                T.addr = addr;
                T.input_reg = in_reg;
                T.max_input_len = max_in;
                T.cmd_reg = le16(desc + 16);
                T.data_reg = le16(desc + 18);
                T.vid = le16(desc + 20);
                T.pid = le16(desc + 22);
                T.max_x = 4095u;
                T.max_y = 4095u;
                return 0;
            }
        }
    }
    return -1;
}

static void hid_send_cmd(u8 opcode, u8 arg)
{
    u8 buf[4];
    if (!T.cmd_reg) {
        return;
    }
    buf[0] = (u8)(T.cmd_reg & 0xFFu);
    buf[1] = (u8)(T.cmd_reg >> 8);
    buf[2] = arg;
    buf[3] = opcode;
    (void)i2c_xfer_buf(T.bus, T.addr, buf, 4u, 0, 0);
}

int touch_init(void)
{
    static const int buses[] = { PLATFORM_TOUCH_I2C_BUS, 0 };
    static const u8 cands[] = {
        PLATFORM_TOUCH_I2C_ADDR, 0x4Au, 0x10u, 0x20u, 0x38u, 0x5Du,
        0x2Cu, 0x01u, 0x09u
    };
    unsigned b, i;
    int addr;

    memset(&T, 0, sizeof(T));
    touch_cal_default(&T.cal);
    touch_filter_init(&T.filter);
    strlcpy(T.status, "probing", sizeof(T.status));

    for (b = 0; b < ARRAY_SIZE(buses) && !T.present; b++) {
        int bus = buses[b];
        for (i = 0; i < ARRAY_SIZE(cands) && !T.present; i++) {
            (void)probe_hid_desc(bus, cands[i]);
        }
    }
    if (!T.present) {
        for (b = 0; b < ARRAY_SIZE(buses) && !T.present; b++) {
            int bus = buses[b];
            for (addr = 0x08; addr <= 0x77; addr++) {
                if (i2c_probe(bus, (u8)addr) == 0 &&
                    probe_hid_desc(bus, (u8)addr) == 0) {
                    break;
                }
            }
        }
    }
    if (!T.present) {
        strlcpy(T.status, "no HID-I2C descriptor on i2c1/i2c0", sizeof(T.status));
        pr_info("touch: %s\n", T.status);
        return -1;
    }

    /* Wake controller: SET_POWER(ON = 0x00, opcode 0x08) then RESET (opcode 0x01). */
    hid_send_cmd(0x08u, 0x00u);
    mdelay(5);
    hid_send_cmd(0x01u, 0x00u);
    mdelay(15);

    snprintf(T.status, sizeof(T.status), "i2c%d/0x%02x %04x:%04x 250Hz smooth",
             T.bus, T.addr, T.vid, T.pid);
    pr_info("touch: HID-over-I2C ready on i2c%d/0x%02x (vid=%04x pid=%04x max=%u)\n",
            T.bus, T.addr, T.vid, T.pid, T.max_input_len);
    return 0;
}

static void touch_poll_thread(void *arg)
{
    u8 pkt[128];
    u8 reg_tx[2];
    u32 read_len = T.max_input_len;
    u32 idle_ticks = 0;
    (void)arg;

    if (read_len > sizeof(pkt)) {
        read_len = sizeof(pkt);
    }
    reg_tx[0] = (u8)(T.input_reg & 0xFFu);
    reg_tx[1] = (u8)(T.input_reg >> 8);

    for (;;) {
        int got_report = 0;
        u32 now = (u32)clock_uptime_ms();
        u32 w = fb_width() ? fb_width() : 1920u;
        u32 h = fb_height() ? fb_height() : 1080u;

        memset(pkt, 0, read_len);
        if (i2c_xfer_buf(T.bus, T.addr, 0, 0, pkt, read_len) == 0 ||
            i2c_xfer_buf(T.bus, T.addr, reg_tx, 2u, pkt, read_len) == 0) {
            u16 rlen = le16(pkt);
            if (rlen >= 7u && rlen <= read_len && rlen != 0xFFFFu) {
                /* Microsoft HID multitouch input report (Atmel mXT1664S):
                 *   [2] = report ID, [3] = tip/in-range/contact_id
                 *   [5..6] or [4..5] = X, [7..8] or [6..7] = Y */
                u8 status = pkt[3];
                int pressed = (status & 0x03u) != 0;
                u16 raw_x = (rlen >= 10u) ? le16(pkt + 5) : le16(pkt + 4);
                u16 raw_y = (rlen >= 10u) ? le16(pkt + 7) : le16(pkt + 6);
                u16 sx, sy;
                u8 gesture;

                T.last_raw_x = raw_x;
                T.last_raw_y = raw_y;
                T.last_raw_down = pressed;
                if (raw_x > T.max_x) {
                    T.max_x = (raw_x > 16384u) ? 32767u :
                              (raw_x > 4095u) ? 16383u : 4095u;
                    if (T.cal.min_x == 0 && T.cal.max_x < T.max_x) {
                        T.cal.max_x = (u16)T.max_x;
                    }
                }
                if (raw_y > T.max_y) {
                    T.max_y = (raw_y > 16384u) ? 32767u :
                              (raw_y > 4095u) ? 16383u : 4095u;
                    if (T.cal.min_y == 0 && T.cal.max_y < T.max_y) {
                        T.cal.max_y = (u16)T.max_y;
                    }
                }
                touch_cal_apply(&T.cal, raw_x, raw_y, (u16)w, (u16)h, &sx, &sy);

                gesture = touch_filter_update(&T.filter, sx, sy, pressed,
                                              now, (u16)w, (u16)h);
                if (pressed || gesture != TOUCH_GESTURE_NONE || !T.filter.down) {
                    input_report_touch(T.filter.x, T.filter.y,
                                       T.filter.down, gesture);
                }
                got_report = 1;
                idle_ticks = 0;
            }
        }

        /* Long-press tick while finger is held stationary */
        if (!got_report && T.filter.down) {
            u8 g = touch_filter_update(&T.filter, T.filter.x, T.filter.y,
                                       1, now, (u16)w, (u16)h);
            if (g != TOUCH_GESTURE_NONE) {
                input_report_touch(T.filter.x, T.filter.y, 1, g);
            }
        }

        /* Adaptive 250 Hz active polling (4 ms) vs 83 Hz idle (12 ms) */
        if (T.filter.down || got_report || idle_ticks < 25u) {
            idle_ticks++;
            msleep(4);
        } else {
            msleep(12);
        }
    }
}

void touch_start_thread(void)
{
    static int started;
    if (!started && T.present) {
        started = 1;
        thread_create("touch0", touch_poll_thread, 0, 4096);
    }
}
