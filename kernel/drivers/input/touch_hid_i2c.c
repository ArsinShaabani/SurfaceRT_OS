/*
 * SurfaceRT_OS - Ultra-Smooth HID-over-I2C Touchscreen & Cover Driver
 *
 * Reads the real 30-byte HID-over-I2C 1.00 descriptor AND the full HID Report
 * Descriptor (wReportDescRegister / wReportDescLength) directly from Surface 2's
 * Atmel maXTouch mXT1664S so X, Y, Tip Switch bit offsets and Logical Maximum
 * are 100% exact (eliminating diagonal/misaligned coordinate parsing!).
 *
 * Also probes I2C-0 for the Surface 2 magnetic Touch/Type Cover HID device.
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
    u16 report_desc_len;
    u16 report_desc_reg;
    u16 input_reg;
    u16 max_input_len;
    u16 cmd_reg;
    u16 data_reg;
    u16 vid;
    u16 pid;
    u16 last_raw_x;
    u16 last_raw_y;
    int last_raw_down;
    u8 last_pkt[16];
    u16 last_rlen;
    struct hid_touch_layout layout;
    struct touch_cal cal;
    struct touch_filter filter;
    char status[64];
} T;

/* Optional Surface 2 Magnetic Touch/Type Cover on I2C-0 */
static struct {
    int present;
    int bus;
    u8 addr;
    u16 input_reg;
    u16 max_input_len;
    u16 cmd_reg;
    u8 last_keys[8];
} C;

const char *touch_status_str(void)
{
    return T.status[0] ? T.status : "not probed";
}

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

void touch_get_debug_info(char *buf, u32 cap)
{
    if (!buf || !cap) return;
    snprintf(buf, cap,
             "HID(%s id=%u tip@%u X@%u:%u[%u] Y@%u:%u[%u]) raw=(%u,%u) pkt[%u]=%02x %02x %02x %02x %02x %02x %02x %02x",
             T.layout.valid ? "DESC" : "FALLBACK",
             T.layout.report_id, T.layout.tip_bit,
             T.layout.x_bit, T.layout.x_bits, (u32)T.layout.x_max,
             T.layout.y_bit, T.layout.y_bits, (u32)T.layout.y_max,
             T.last_raw_x, T.last_raw_y, T.last_rlen,
             T.last_pkt[2], T.last_pkt[3], T.last_pkt[4], T.last_pkt[5],
             T.last_pkt[6], T.last_pkt[7], T.last_pkt[8], T.last_pkt[9]);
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

static inline u16 le16(const u8 *p)
{
    return (u16)p[0] | ((u16)p[1] << 8);
}

static int probe_hid_desc_raw(int bus, u8 addr, u8 desc_out[30])
{
    static const u16 desc_regs[3] = { 0x0001u, 0x0000u, 0x0020u };
    u8 tx[2];
    unsigned i;

    for (i = 0; i < ARRAY_SIZE(desc_regs); i++) {
        tx[0] = (u8)(desc_regs[i] & 0xFFu);
        tx[1] = (u8)(desc_regs[i] >> 8);
        memset(desc_out, 0, 30);
        if (i2c_xfer_buf(bus, addr, tx, 2u, desc_out, 30u) == 0) {
            u16 hlen = le16(desc_out + 0);
            u16 bcd = le16(desc_out + 2);
            u16 max_in = le16(desc_out + 8);
            if (hlen == 30u && bcd == 0x0100u && max_in >= 4u && max_in <= 256u) {
                return 0;
            }
        }
    }
    return -1;
}

static void hid_send_cmd_to(int bus, u8 addr, u16 cmd_reg, u8 opcode, u8 arg)
{
    u8 buf[4];
    if (!cmd_reg) return;
    buf[0] = (u8)(cmd_reg & 0xFFu);
    buf[1] = (u8)(cmd_reg >> 8);
    buf[2] = arg;
    buf[3] = opcode;
    (void)i2c_xfer_buf(bus, addr, buf, 4u, 0, 0);
}

static void touch_read_report_descriptor(void)
{
    static u8 rdesc[1024];
    u8 tx[2];
    u32 rlen = T.report_desc_len;

    if (!rlen || rlen > sizeof(rdesc)) {
        rlen = sizeof(rdesc);
    }
    tx[0] = (u8)(T.report_desc_reg & 0xFFu);
    tx[1] = (u8)(T.report_desc_reg >> 8);
    memset(rdesc, 0, rlen);

    if (i2c_xfer_buf(T.bus, T.addr, tx, 2u, rdesc, rlen) == 0) {
        if (hid_parse_touch_report_desc(rdesc, rlen, &T.layout) == 0) {
            T.cal.min_x = (u16)T.layout.x_min;
            T.cal.max_x = (u16)(T.layout.x_max > 65535u ? 65535u : T.layout.x_max);
            T.cal.min_y = (u16)T.layout.y_min;
            T.cal.max_y = (u16)(T.layout.y_max > 65535u ? 65535u : T.layout.y_max);
            T.cal.valid = 1;
            pr_info("touch: parsed HID report desc (id=%u tip@%u X@%u:%u[%u..%u] Y@%u:%u[%u..%u])\n",
                    T.layout.report_id, T.layout.tip_bit,
                    T.layout.x_bit, T.layout.x_bits, T.layout.x_min, T.layout.x_max,
                    T.layout.y_bit, T.layout.y_bits, T.layout.y_min, T.layout.y_max);
            return;
        }
    }
    pr_info("touch: HID report desc parse fallback (len=%u reg=0x%04x)\n",
            T.report_desc_len, T.report_desc_reg);
}

static void probe_surface_cover(void)
{
    static const u8 cover_addrs[] = { 0x09u, 0x01u, 0x2Cu, 0x38u };
    u8 desc[30];
    unsigned i;

    memset(&C, 0, sizeof(C));
    for (i = 0; i < ARRAY_SIZE(cover_addrs); i++) {
        if (T.present && T.bus == 0 && T.addr == cover_addrs[i]) continue;
        if (probe_hid_desc_raw(0, cover_addrs[i], desc) == 0) {
            C.present = 1;
            C.bus = 0;
            C.addr = cover_addrs[i];
            C.input_reg = le16(desc + 10);
            C.max_input_len = le16(desc + 8);
            C.cmd_reg = le16(desc + 16);
            hid_send_cmd_to(C.bus, C.addr, C.cmd_reg, 0x08u, 0x00u);
            mdelay(5);
            pr_info("cover: Surface Touch/Type Cover ready on i2c0/0x%02x (max=%u)\n",
                    C.addr, C.max_input_len);
            return;
        }
    }
}

int touch_init(void)
{
    static const int buses[] = { PLATFORM_TOUCH_I2C_BUS, 0 };
    static const u8 cands[] = {
        PLATFORM_TOUCH_I2C_ADDR, 0x4Au, 0x10u, 0x20u, 0x38u, 0x5Du,
        0x2Cu, 0x01u, 0x09u
    };
    u8 desc[30];
    unsigned b, i;
    int addr;

    memset(&T, 0, sizeof(T));
    touch_cal_default(&T.cal);
    touch_filter_init(&T.filter);
    strlcpy(T.status, "probing", sizeof(T.status));

    for (b = 0; b < ARRAY_SIZE(buses) && !T.present; b++) {
        int bus = buses[b];
        for (i = 0; i < ARRAY_SIZE(cands) && !T.present; i++) {
            if (probe_hid_desc_raw(bus, cands[i], desc) == 0) {
                T.present = 1;
                T.bus = bus;
                T.addr = cands[i];
            }
        }
    }
    if (!T.present) {
        for (b = 0; b < ARRAY_SIZE(buses) && !T.present; b++) {
            int bus = buses[b];
            for (addr = 0x08; addr <= 0x77; addr++) {
                if (i2c_probe(bus, (u8)addr) == 0 &&
                    probe_hid_desc_raw(bus, (u8)addr, desc) == 0) {
                    T.present = 1;
                    T.bus = bus;
                    T.addr = (u8)addr;
                    break;
                }
            }
        }
    }

    if (T.present) {
        T.report_desc_len = le16(desc + 4);
        T.report_desc_reg = le16(desc + 6);
        T.max_input_len   = le16(desc + 8);
        T.input_reg       = le16(desc + 10);
        T.cmd_reg         = le16(desc + 16);
        T.data_reg        = le16(desc + 18);
        T.vid             = le16(desc + 20);
        T.pid             = le16(desc + 22);

        /* Wake controller: SET_POWER(ON) then RESET */
        hid_send_cmd_to(T.bus, T.addr, T.cmd_reg, 0x08u, 0x00u);
        mdelay(5);
        hid_send_cmd_to(T.bus, T.addr, T.cmd_reg, 0x01u, 0x00u);
        mdelay(15);

        /* Parse real HID Report Descriptor for exact X/Y/Tip bit offsets! */
        touch_read_report_descriptor();

        snprintf(T.status, sizeof(T.status), "i2c%d/0x%02x %04x:%04x %s",
                 T.bus, T.addr, T.vid, T.pid,
                 T.layout.valid ? "HID-DESC ok" : "fallback");
        pr_info("touch: HID-over-I2C ready on i2c%d/0x%02x (vid=%04x pid=%04x max=%u)\n",
                T.bus, T.addr, T.vid, T.pid, T.max_input_len);
    } else {
        strlcpy(T.status, "no HID-I2C descriptor on i2c1/i2c0", sizeof(T.status));
        pr_info("touch: %s\n", T.status);
    }

    /* Also probe Surface 2 magnetic Touch/Type Cover on I2C-0 */
    probe_surface_cover();
    return T.present ? 0 : -1;
}

static void cover_poll_once(void)
{
    u8 pkt[32];
    u32 rlen;
    int i;
    if (!C.present) return;
    rlen = C.max_input_len > sizeof(pkt) ? sizeof(pkt) : C.max_input_len;
    memset(pkt, 0, rlen);
    if (i2c_xfer_buf(C.bus, C.addr, 0, 0, pkt, rlen) == 0) {
        u16 len = le16(pkt);
        if (len >= 10u && len <= rlen && len != 0xFFFFu) {
            /* Standard HID boot keyboard report inside HID-I2C:
             * [2]=report_id, [3]=mods, [4]=res, [5..10]=6 keys */
            u8 mods = pkt[3];
            for (i = 0; i < 6; i++) {
                u8 k = pkt[5 + i];
                if (k && k != C.last_keys[i]) {
                    input_report_key_mod(k, mods, 1);
                } else if (!k && C.last_keys[i]) {
                    input_report_key_mod(C.last_keys[i], mods, 0);
                }
                C.last_keys[i] = k;
            }
        }
    }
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

        if (T.present) {
            memset(pkt, 0, read_len);
            if (i2c_xfer_buf(T.bus, T.addr, 0, 0, pkt, read_len) == 0 ||
                i2c_xfer_buf(T.bus, T.addr, reg_tx, 2u, pkt, read_len) == 0) {
                u16 rlen = le16(pkt);
                if (rlen >= 6u && rlen <= read_len && rlen != 0xFFFFu) {
                    const u8 *payload = pkt + 2;
                    u32 plen = (u32)rlen - 2u;
                    int pressed = 0;
                    u16 raw_x = 0, raw_y = 0;
                    int accept = 1;

                    memcpy(T.last_pkt, pkt, sizeof(T.last_pkt));
                    T.last_rlen = rlen;

                    if (T.layout.valid) {
                        if (T.layout.report_id && payload[0] != T.layout.report_id) {
                            accept = 0;
                        } else {
                            pressed = T.layout.has_tip
                                      ? (int)hid_extract_bits(payload, plen, T.layout.tip_bit, 1u)
                                      : ((payload[1] & 0x03u) != 0);
                            raw_x = (u16)hid_extract_bits(payload, plen,
                                                          T.layout.x_bit, T.layout.x_bits);
                            raw_y = (u16)hid_extract_bits(payload, plen,
                                                          T.layout.y_bit, T.layout.y_bits);
                        }
                    } else {
                        /* Fallback for Windows 8 HID-I2C touch reports:
                         * [0]=rid, [1]=tip/in-range, [2]=contact_id, [3..4]=X, [5..6]=Y */
                        pressed = (payload[1] & 0x03u) != 0;
                        if (plen >= 7u) {
                            raw_x = le16(payload + 3);
                            raw_y = le16(payload + 5);
                        } else {
                            accept = 0;
                        }
                    }

                    if (accept) {
                        u16 sx, sy;
                        u8 gesture;
                        T.last_raw_x = raw_x;
                        T.last_raw_y = raw_y;
                        T.last_raw_down = pressed;
                        if (raw_x > T.cal.max_x && T.cal.min_x == 0) {
                            T.cal.max_x = (raw_x > 16384u) ? 32767u :
                                          (raw_x > 4095u) ? 16383u : 4095u;
                        }
                        if (raw_y > T.cal.max_y && T.cal.min_y == 0) {
                            T.cal.max_y = (raw_y > 16384u) ? 32767u :
                                          (raw_y > 4095u) ? 16383u : 4095u;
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
            }

            if (!got_report && T.filter.down) {
                u8 g = touch_filter_update(&T.filter, T.filter.x, T.filter.y,
                                           1, now, (u16)w, (u16)h);
                if (g != TOUCH_GESTURE_NONE) {
                    input_report_touch(T.filter.x, T.filter.y, 1, g);
                }
            }
        }

        /* Poll Surface Touch/Type Cover if attached on I2C-0 */
        if (C.present && (idle_ticks & 3u) == 0u) {
            cover_poll_once();
        }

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
    if (!started && (T.present || C.present)) {
        started = 1;
        thread_create("touch0", touch_poll_thread, 0, 4096);
    }
}
