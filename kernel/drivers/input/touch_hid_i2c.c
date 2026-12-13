/*
 * SurfaceRT_OS - HID-over-I2C touchscreen driver (Surface 2 / Surface RT)
 *
 * Probes the touchscreen I2C bus for a Microsoft HID-over-I2C 1.00 descriptor
 * (30 bytes at wHIDDescRegister = 0x0001 / 0x0000 / 0x0020), wakes the sensor
 * via SET_POWER(ON) + RESET, and translates multitouch / pointer input reports
 * into scaled framebuffer tap coordinates for the Control Center & shell.
 */
#include <srtos/kernel.h>
#include <srtos/i2c.h>
#include <srtos/input.h>
#include <srtos/fb.h>
#include <srtos/clock.h>
#include <srtos/sched.h>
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
    char status[64];
} T;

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

    snprintf(T.status, sizeof(T.status), "i2c%d/0x%02x %04x:%04x ok",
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
    u32 last_x = 0, last_y = 0;
    int was_down = 0;
    (void)arg;

    if (read_len > sizeof(pkt)) {
        read_len = sizeof(pkt);
    }
    reg_tx[0] = (u8)(T.input_reg & 0xFFu);
    reg_tx[1] = (u8)(T.input_reg >> 8);

    for (;;) {
        memset(pkt, 0, read_len);
        /* Most HID-over-I2C digitizers stream pending reports on plain read;
         * if length == 0 / 0xFFFF there is no touch event queued. */
        if (i2c_xfer_buf(T.bus, T.addr, 0, 0, pkt, read_len) == 0 ||
            i2c_xfer_buf(T.bus, T.addr, reg_tx, 2u, pkt, read_len) == 0) {
            u16 rlen = le16(pkt);
            if (rlen >= 7u && rlen <= read_len && rlen != 0xFFFFu) {
                /* Microsoft HID multitouch input report:
                 *   [2] = report ID, [3] = tip/in-range/contact_id, [4] = contact_id/status
                 *   [5..6] or [4..5] = X, [7..8] or [6..7] = Y */
                u8 status = pkt[3];
                int pressed = (status & 0x03u) != 0;
                u16 raw_x = (rlen >= 10u) ? le16(pkt + 5) : le16(pkt + 4);
                u16 raw_y = (rlen >= 10u) ? le16(pkt + 7) : le16(pkt + 6);
                if (raw_x > T.max_x) {
                    T.max_x = (raw_x > 16384u) ? 32767u :
                              (raw_x > 4095u) ? 16383u : 4095u;
                }
                if (raw_y > T.max_y) {
                    T.max_y = (raw_y > 16384u) ? 32767u :
                              (raw_y > 4095u) ? 16383u : 4095u;
                }
                {
                    u32 w = fb_width() ? fb_width() : 1920u;
                    u32 h = fb_height() ? fb_height() : 1080u;
                    u16 sx = (u16)(((u32)raw_x * w) / (T.max_x ? T.max_x : 1u));
                    u16 sy = (u16)(((u32)raw_y * h) / (T.max_y ? T.max_y : 1u));
                    if (pressed || was_down) {
                        last_x = sx;
                        last_y = sy;
                        input_report_pointer((u16)last_x, (u16)last_y, pressed);
                        was_down = pressed;
                    }
                }
            }
        }
        msleep(20);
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
