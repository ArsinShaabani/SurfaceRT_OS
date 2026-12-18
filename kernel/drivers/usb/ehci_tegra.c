/*
 * SurfaceRT_OS - Tegra EHCI host controller + USB HID boot keyboard
 *
 * Uses the real Tegra ChipIdea/EHCI register layout:
 *   CAP base = TEGRA_USB_BASE(n) + 0x100
 *   OP  base = CAP base + (readl(CAP) & 0xFF)
 *   USBMODE  = OP + 0x68 (must set 0x3 = Host Mode after controller reset)
 *
 * Performs proper D-cache clean/invalidate around DMA descriptors & buffers
 * and checks CAR clock/reset before touching USB1/USB3 MMIO.
 */
#include <srtos/kernel.h>
#include <srtos/mm.h>
#include <srtos/sched.h>
#include <srtos/input.h>
#include <srtos/clock.h>
#include <srtos/arch.h>
#include <srtos/string.h>
#include <srtos/gpio.h>
#include <srtos/soc.h>
#include <srtos/usb.h>

#define USB_TIMEOUT_MS 200u
#define TEGRA_EHCI_USBMODE 0x68u

struct __packed qtd {
    u32 next;
    u32 alt_next;
    u32 token;
    u32 buf[5];
};

struct __packed qh {
    u32 horiz_link;
    u32 ep_char;
    u32 ep_cap;
    u32 cur_qtd;
    u32 next_qtd;
    u32 alt_qtd;
    u32 token;
    u32 buf[5];
    u32 pad[4]; /* pad to 64 bytes for clean 32/64B cache-line alignment */
};

static uptr g_cap_base;
static uptr g_op_base;
static struct qh *g_async_head;
static struct qh *g_ep0_qh;
static struct qh *g_bulk_qh;
static struct qtd *g_qtd;
static u8 *g_dma;
static int g_usb_ready;
static u32 g_port_speed = 2u; /* 0=FS, 1=LS, 2=HS (from PORTSC PSPD[27:26]) */
static int g_kbd_addr = -1;
static int g_kbd_ep, g_kbd_mps, g_kbd_iface;
static u8 g_kbd_toggle;
static int g_mouse_addr = -1;
static int g_mouse_ep, g_mouse_mps, g_mouse_iface;
static u8 g_mouse_toggle;
static int g_pad_addr = -1;
static int g_pad_ep, g_pad_mps, g_pad_is_xinput;
static u8 g_pad_toggle;
static struct usb_net_info g_net_info;
static int g_dev0_mps = 8;
static char g_usb_status[96] = "not probed";

const char *usb_status_str(void)
{
    return g_usb_status;
}

static inline u32 usb_rd(u32 op_off)
{
    return readl(g_op_base + op_off);
}

static inline void usb_wr(u32 op_off, u32 v)
{
    writel(v, g_op_base + op_off);
}

static int usb_wait(u32 mask, u32 value, u32 timeout_ms)
{
    u32 start = (u32)clock_uptime_ms();
    while ((usb_rd(EHCI_USBSTS) & mask) != value) {
        if ((u32)clock_uptime_ms() - start > timeout_ms) {
            return -1;
        }
    }
    return 0;
}

static int usb_controller_reset(void)
{
    u32 caplen = readl(g_cap_base) & 0xFFu;
    u32 start;

    if (caplen < 0x20u || caplen > 0x80u) {
        caplen = 0x40u;
    }
    g_op_base = g_cap_base + caplen;

    usb_wr(EHCI_USBCMD, usb_rd(EHCI_USBCMD) & ~EHCI_USBCMD_RUN);
    (void)usb_wait(EHCI_USBSTS_HALTED, EHCI_USBSTS_HALTED, 50);
    usb_wr(EHCI_USBCMD, EHCI_USBCMD_RST);
    start = (u32)clock_uptime_ms();
    while (usb_rd(EHCI_USBCMD) & EHCI_USBCMD_RST) {
        if ((u32)clock_uptime_ms() - start > 250u) {
            return -1;
        }
    }

    /* Tegra ChipIdea EHCI requires explicit Host Mode selection after reset. */
    usb_wr(TEGRA_EHCI_USBMODE, 0x03u);
    mdelay(2);

    usb_wr(EHCI_USBINTR, 0);
    usb_wr(EHCI_CTRLDSSEGMENT, 0);
    return 0;
}

static int usb_build_lists(void)
{
    if (!g_async_head) {
        g_async_head = (struct qh *)pmm_alloc_zeroed(1);
        g_ep0_qh = (struct qh *)pmm_alloc_zeroed(1);
        g_bulk_qh = (struct qh *)pmm_alloc_zeroed(1);
        g_qtd = (struct qtd *)pmm_alloc_zeroed(1);
        g_dma = (u8 *)pmm_alloc_zeroed(1);
    }
    if (!g_async_head || !g_ep0_qh || !g_bulk_qh || !g_qtd || !g_dma) {
        return -1;
    }

    memset(g_async_head, 0, sizeof(*g_async_head));
    memset(g_ep0_qh, 0, sizeof(*g_ep0_qh));
    memset(g_bulk_qh, 0, sizeof(*g_bulk_qh));

    /* Circular async schedule: g_async_head (H-bit) -> g_ep0_qh -> g_async_head */
    g_ep0_qh->horiz_link = (u32)(uptr)g_async_head | BIT(1);
    g_ep0_qh->next_qtd = 1u;
    g_ep0_qh->alt_qtd = 1u;

    g_bulk_qh->horiz_link = (u32)(uptr)g_async_head | BIT(1);
    g_bulk_qh->next_qtd = 1u;
    g_bulk_qh->alt_qtd = 1u;

    g_async_head->horiz_link = (u32)(uptr)g_ep0_qh | BIT(1);
    g_async_head->ep_char = BIT(15) | (64u << 16) | (2u << 12); /* H=1, HS */
    g_async_head->ep_cap = (1u << 30);
    g_async_head->next_qtd = 1u;
    g_async_head->alt_qtd = 1u;
    g_async_head->token = BIT(6); /* halted dummy head */

    dcache_clean_range((uptr)g_async_head, (uptr)g_async_head + 64u);
    dcache_clean_range((uptr)g_ep0_qh, (uptr)g_ep0_qh + 64u);

    usb_wr(EHCI_ASYNCLISTADDR, (u32)(uptr)g_async_head);
    usb_wr(EHCI_USBCMD, EHCI_USBCMD_RUN | EHCI_USBCMD_ASE);
    if (usb_wait(EHCI_USBSTS_HALTED, 0, 100) != 0) {
        return -1;
    }
    return 0;
}

static void usb_port_power(int port)
{
    u32 v = usb_rd(EHCI_PORTSC(port));
    usb_wr(EHCI_PORTSC(port), (v & ~EHCI_PORTSC_OWNER) | EHCI_PORTSC_POWER);
    mdelay(20);
}

static int usb_port_reset(int port)
{
    u32 v = usb_rd(EHCI_PORTSC(port));
    usb_wr(EHCI_PORTSC(port),
           (v & ~(EHCI_PORTSC_OWNER | EHCI_PORTSC_ENABLE)) | EHCI_PORTSC_RESET);
    mdelay(50);
    v = usb_rd(EHCI_PORTSC(port));
    usb_wr(EHCI_PORTSC(port), v & ~EHCI_PORTSC_RESET);
    mdelay(20);
    v = usb_rd(EHCI_PORTSC(port));
    if (!(v & EHCI_PORTSC_ENABLE)) {
        pr_warn("usb: port %d did not enable (portsc=0x%08x)\n", port, v);
        return -1;
    }
    /* Tegra ChipIdea EHCI PORTSC[27:26] = PSPD (0=FS, 1=LS, 2=HS) */
    g_port_speed = (v >> 26) & 0x03u;
    if (g_port_speed > 2u) {
        g_port_speed = 0u;
    }
    pr_info("usb: port %d enabled (speed=%s, portsc=0x%08x)\n", port,
            g_port_speed == 2u ? "HS" : (g_port_speed == 1u ? "LS" : "FS"), v);
    return 0;
}

#define QTD_PID_OUT   (0u << 8)
#define QTD_PID_IN    (1u << 8)
#define QTD_PID_SETUP (2u << 8)
#define QTD_STATUS_ACTIVE BIT(7)
#define QTD_STATUS_HALTED BIT(6)

static void qtd_init(struct qtd *q, u32 pid, u32 bytes, void *buf, int ioc,
                     int toggle)
{
    memset(q, 0, sizeof(*q));
    q->next = 1u;
    q->alt_next = 1u;
    q->token = QTD_STATUS_ACTIVE | pid | (3u << 10) |
               ((u32)(ioc ? 1 : 0) << 15) | ((bytes & 0x7FFFu) << 16) |
               ((u32)(toggle ? 1 : 0) << 31);
    q->buf[0] = (u32)(uptr)buf;
}

static int qh_wait_idle(u32 timeout_ms)
{
    u32 start = (u32)clock_uptime_ms();
    for (;;) {
        dcache_invalidate_range((uptr)g_ep0_qh, (uptr)g_ep0_qh + 64u);
        if (!(g_ep0_qh->token & QTD_STATUS_ACTIVE)) {
            return 0;
        }
        if ((u32)clock_uptime_ms() - start > timeout_ms) {
            return -1;
        }
    }
}

static int usb_control(int addr, int mps, u8 request_type, u8 request,
                       u16 value, u16 index, void *data, u16 len)
{
    u8 *setup = g_dma;
    u8 *stage = g_dma + 64u;
    struct qtd *q_setup = &g_qtd[0];
    struct qtd *q_data = &g_qtd[1];
    struct qtd *q_status = &g_qtd[2];
    int in = (request_type & 0x80u) ? 1 : 0;

    setup[0] = request_type;
    setup[1] = request;
    setup[2] = (u8)(value & 0xFFu);
    setup[3] = (u8)(value >> 8);
    setup[4] = (u8)(index & 0xFFu);
    setup[5] = (u8)(index >> 8);
    setup[6] = (u8)(len & 0xFFu);
    setup[7] = (u8)(len >> 8);

    if (len && !in && data) {
        memcpy(stage, data, len);
    }
    dcache_clean_invalidate_range((uptr)g_dma, (uptr)g_dma + 512u);

    qtd_init(q_setup, QTD_PID_SETUP, 8u, setup, 0, 0);
    if (len) {
        qtd_init(q_data, in ? QTD_PID_IN : QTD_PID_OUT, len, stage, 0, 1);
        q_setup->next = (u32)(uptr)q_data;
        qtd_init(q_status, in ? QTD_PID_OUT : QTD_PID_IN, 0, 0, 1, 1);
        q_data->next = (u32)(uptr)q_status;
    } else {
        qtd_init(q_status, in ? QTD_PID_OUT : QTD_PID_IN, 0, 0, 1, 1);
        q_setup->next = (u32)(uptr)q_status;
    }
    dcache_clean_range((uptr)g_qtd, (uptr)g_qtd + 3u * sizeof(struct qtd));

    {
        u32 ctrl_flag = (g_port_speed != 2u) ? BIT(27) : 0u;
        g_ep0_qh->horiz_link = (u32)(uptr)g_async_head | BIT(1);
        g_ep0_qh->ep_char = ctrl_flag | ((u32)mps << 16) | BIT(14) |
                            ((g_port_speed & 3u) << 12) | ((u32)addr & 0x7Fu);
    }
    g_ep0_qh->ep_cap = (1u << 30);
    g_ep0_qh->cur_qtd = 0;
    g_ep0_qh->next_qtd = (u32)(uptr)q_setup;
    g_ep0_qh->alt_qtd = 1u;
    g_ep0_qh->token = 0;
    dcache_clean_range((uptr)g_ep0_qh, (uptr)g_ep0_qh + 64u);

    if (qh_wait_idle(USB_TIMEOUT_MS) != 0) {
        pr_debug("usb: control timeout (req %u)\n", request);
        return -1;
    }
    if (g_ep0_qh->token & QTD_STATUS_HALTED) {
        return -1;
    }
    if (len && in && data) {
        dcache_invalidate_range((uptr)stage, (uptr)stage + len);
        memcpy(data, stage, len);
    }
    return 0;
}

static int usb_get_descriptor(int addr, int mps, u8 type, u8 index, void *buf,
                              u16 len)
{
    return usb_control(addr, mps, 0x80, 6, (u16)((type << 8) | index), 0, buf, len);
}

struct __packed usb_device_desc {
    u8 len, type;
    u16 bcd_usb;
    u8 cls, sub, proto, max_packet;
    u16 vendor, product, bcd_device;
    u8 imanufacturer, iproduct, iserial;
    u8 configurations;
};

struct __packed usb_config_desc {
    u8 len, type;
    u16 total_len;
    u8 interfaces, config_value, iconfig, attributes, max_power;
};

struct __packed usb_iface_desc {
    u8 len, type, number, alt, endpoints, cls, sub, proto, iface_string;
};

struct __packed usb_ep_desc {
    u8 len, type, address, attributes;
    u16 max_packet;
    u8 interval;
};

static int usb_set_address(int addr, int mps)
{
    return usb_control(0, mps, 0x00, 5, (u16)addr, 0, 0, 0);
}

static int usb_set_config(int addr, int mps, u8 config)
{
    return usb_control(addr, mps, 0x00, 9, config, 0, 0, 0);
}

static int usb_scan_configuration(int addr, int mps, const u8 *cfg, u32 len)
{
    u32 pos = 0;
    int iface = -1, alt = 0, cls = -1, sub = -1, proto = -1;
    int net_ctrl_iface = -1, net_proto = USB_NET_NONE;
    int net_data_iface = -1, net_data_alt = 0;
    u8 net_in = 0, net_out = 0;
    u16 net_in_mps = 512, net_out_mps = 512;

    while (pos + 2 <= len) {
        u8 dlen = cfg[pos];
        u8 dtype = cfg[pos + 1];
        if (dlen < 2) {
            break;
        }
        if (dtype == 4 && pos + 9 <= len) {
            const struct usb_iface_desc *ifd =
                (const struct usb_iface_desc *)(cfg + pos);
            iface = ifd->number;
            alt = ifd->alt;
            cls = ifd->cls;
            sub = ifd->sub;
            proto = ifd->proto;
            if (cls == 3) {
                pr_info("usb: HID interface %d (proto %d)\n", iface, proto);
            } else if ((cls == 0xE0 && sub == 0x01 && proto == 0x03) ||
                       (cls == 0x02 && sub == 0x02 && proto == 0xFF)) {
                net_ctrl_iface = iface;
                net_proto = USB_NET_RNDIS;
            } else if (cls == 0x02 && sub == 0x06) {
                net_ctrl_iface = iface;
                net_proto = USB_NET_ECM;
            } else if (cls == 0x0A && net_proto != USB_NET_NONE &&
                       ifd->endpoints >= 2) {
                net_data_iface = iface;
                net_data_alt = alt;
            }
        } else if (dtype == 5 && pos + 7 <= len) {
            const struct usb_ep_desc *ep = (const struct usb_ep_desc *)(cfg + pos);
            if ((ep->attributes & 0x03) == 3 && (ep->address & 0x80u) &&
                cls == 0xFF && sub == 0x5D && proto == 0x01 && g_pad_addr < 0) {
                g_pad_addr = addr;
                g_pad_ep = ep->address & 0x0Fu;
                g_pad_mps = ep->max_packet ? ep->max_packet : 32;
                g_pad_is_xinput = 1;
                g_pad_toggle = 0;
                pr_info("usb: XBOX 360 / XInput Gamepad ep 0x%02x (%u B)\n",
                        ep->address, ep->max_packet);
            } else if ((ep->attributes & 0x03) == 3 && (ep->address & 0x80u) &&
                cls == 3 && iface >= 0) {
                if (proto == 2 && g_mouse_addr < 0) {
                    g_mouse_addr = addr;
                    g_mouse_ep = ep->address & 0x0Fu;
                    g_mouse_mps = ep->max_packet ? ep->max_packet : 8;
                    g_mouse_iface = iface;
                    g_mouse_toggle = 0;
                    pr_info("usb: HID MOUSE iface %d ep 0x%02x (%u B)\n",
                            iface, ep->address, ep->max_packet);
                } else if (proto == 1 && g_kbd_addr < 0) {
                    g_kbd_addr = addr;
                    g_kbd_ep = ep->address & 0x0Fu;
                    g_kbd_mps = ep->max_packet ? ep->max_packet : 8;
                    g_kbd_iface = iface;
                    g_kbd_toggle = 0;
                    pr_info("usb: HID KEYBOARD iface %d ep 0x%02x (%u B)\n",
                            iface, ep->address, ep->max_packet);
                } else if (proto == 0 && g_pad_addr < 0) {
                    g_pad_addr = addr;
                    g_pad_ep = ep->address & 0x0Fu;
                    g_pad_mps = ep->max_packet ? ep->max_packet : 8;
                    g_pad_is_xinput = 0;
                    g_pad_toggle = 0;
                    pr_info("usb: HID GAMEPAD iface %d ep 0x%02x (%u B)\n",
                            iface, ep->address, ep->max_packet);
                }
                (void)mps;
            } else if ((ep->attributes & 0x03) == 2 &&
                       (cls == 0x0A || net_proto != USB_NET_NONE)) {
                if (ep->address & 0x80u) {
                    net_in = ep->address;
                    net_in_mps = ep->max_packet ? ep->max_packet : 512u;
                } else {
                    net_out = ep->address;
                    net_out_mps = ep->max_packet ? ep->max_packet : 512u;
                }
            }
        }
        pos += dlen;
    }

    if (net_proto != USB_NET_NONE && net_in && net_out) {
        g_net_info.present = 1;
        g_net_info.proto = net_proto;
        g_net_info.dev_addr = addr;
        g_net_info.ctrl_iface = net_ctrl_iface;
        g_net_info.data_iface = net_data_iface >= 0 ? net_data_iface : net_ctrl_iface;
        g_net_info.data_alt = net_data_alt;
        g_net_info.ep_in = net_in;
        g_net_info.ep_in_mps = net_in_mps;
        g_net_info.ep_out = net_out;
        g_net_info.ep_out_mps = net_out_mps;
        pr_info("usb: detected %s adapter (ep in=0x%02x out=0x%02x)\n",
                net_proto == USB_NET_RNDIS ? "RNDIS" : "CDC-ECM",
                net_in, net_out);
    }
    return 0;
}

static int usb_enumerate_port(int port)
{
    struct usb_device_desc dev;
    u8 cfg_buf[512];
    int mps = 8;

    g_kbd_addr = -1;
    g_mouse_addr = -1;
    g_pad_addr = -1;
    usb_port_power(port);
    if (!(usb_rd(EHCI_PORTSC(port)) & EHCI_PORTSC_CONN)) {
        return -1;
    }
    if (usb_port_reset(port) != 0) {
        return -1;
    }
    mps = (g_port_speed == 2u) ? 64 : 8;
    if (usb_get_descriptor(0, mps, 1, 0, &dev, 8) != 0) {
        pr_warn("usb: no device descriptor on port %d\n", port);
        return -1;
    }
    mps = dev.max_packet ? dev.max_packet : 8;
    if (usb_get_descriptor(0, mps, 1, 0, &dev, sizeof(dev)) != 0) {
        return -1;
    }
    g_dev0_mps = mps;
    g_net_info.vendor_id = dev.vendor;
    g_net_info.product_id = dev.product;
    pr_info("usb: device %04x:%04x class %u on port %d (mps %d)\n",
            dev.vendor, dev.product, dev.cls, port, mps);
    if (usb_set_address(1, mps) != 0) {
        return -1;
    }
    mdelay(5);
    if (usb_get_descriptor(1, mps, 2, 0, cfg_buf, 9) != 0) {
        return -1;
    }
    {
        const struct usb_config_desc *cd = (const struct usb_config_desc *)cfg_buf;
        u32 total = cd->total_len > sizeof(cfg_buf) ? sizeof(cfg_buf) : cd->total_len;
        if (usb_get_descriptor(1, mps, 2, 0, cfg_buf, (u16)total) != 0) {
            return -1;
        }
        usb_scan_configuration(1, mps, cfg_buf, total);
        if (usb_set_config(1, mps, cd->config_value) != 0) {
            return -1;
        }
    }
    if (g_kbd_addr == 1) {
        /* SET_PROTOCOL(0=Boot), SET_IDLE(0) */
        (void)usb_control(1, mps, 0x21, 11, 0, (u16)g_kbd_iface, 0, 0);
        (void)usb_control(1, mps, 0x21, 10, 0, (u16)g_kbd_iface, 0, 0);
    }
    if (g_mouse_addr == 1) {
        (void)usb_control(1, mps, 0x21, 11, 0, (u16)g_mouse_iface, 0, 0);
        (void)usb_control(1, mps, 0x21, 10, 0, (u16)g_mouse_iface, 0, 0);
    }
    snprintf(g_usb_status, sizeof(g_usb_status),
             "%04x:%04x %s %s%s%s", dev.vendor, dev.product,
             g_port_speed == 2u ? "HS" : (g_port_speed == 1u ? "LS" : "FS"),
             g_kbd_addr > 0 ? "KBD " : "",
             g_mouse_addr > 0 ? "MOUSE " : "",
             g_pad_addr > 0 ? (g_pad_is_xinput ? "XBOX-PAD" : "HID-PAD") : "");
    return 0;
}

static int usb_intr_in(int addr, int ep, int mps, void *buf, u32 len, u8 *toggle)
{
    u8 *stage = g_dma + 256u;
    struct qtd *q = &g_qtd[3];
    u32 xfer_len = len > 64u ? 64u : len;
    u32 rem;
    int t = (toggle && *toggle) ? 1 : 0;

    if (!g_usb_ready || !g_ep0_qh || !g_qtd || !g_dma || !buf || !xfer_len) {
        return -1;
    }
    memset(stage, 0, xfer_len);
    dcache_clean_invalidate_range((uptr)stage, (uptr)stage + xfer_len);
    qtd_init(q, QTD_PID_IN, xfer_len, stage, 1, t);
    dcache_clean_range((uptr)q, (uptr)q + sizeof(*q));

    g_ep0_qh->horiz_link = (u32)(uptr)g_async_head | BIT(1);
    g_ep0_qh->ep_char = ((u32)(mps ? mps : 8) << 16) | BIT(14) |
                        ((g_port_speed & 3u) << 12) |
                        ((u32)(ep & 0x0Fu) << 8) | ((u32)addr & 0x7Fu);
    g_ep0_qh->ep_cap = (1u << 30);
    g_ep0_qh->cur_qtd = 0;
    g_ep0_qh->next_qtd = (u32)(uptr)q;
    g_ep0_qh->alt_qtd = 1u;
    g_ep0_qh->token = 0;
    dcache_clean_range((uptr)g_ep0_qh, (uptr)g_ep0_qh + 64u);

    if (qh_wait_idle(15u) != 0) {
        return -1;
    }
    if (g_ep0_qh->token & QTD_STATUS_HALTED) {
        return -1;
    }
    if (toggle) {
        *toggle = (u8)((g_ep0_qh->token >> 31) & 1u);
    }
    rem = (g_ep0_qh->token >> 16) & 0x7FFFu;
    xfer_len = (rem <= xfer_len) ? (xfer_len - rem) : 0u;
    if (xfer_len) {
        dcache_invalidate_range((uptr)stage, (uptr)stage + xfer_len);
        memcpy(buf, stage, xfer_len);
    }
    return (int)xfer_len;
}

static void usb_kbd_thread(void *arg)
{
    u8 last[8];
    int i;
    (void)arg;

    memset(last, 0, sizeof(last));
    pr_info("usb: HID keyboard & mouse poller running\n");
    for (;;) {
        if (g_kbd_addr > 0) {
            u8 report[8];
            int ok = 0;
            memset(report, 0, sizeof(report));
            if (usb_intr_in(g_kbd_addr, g_kbd_ep, g_kbd_mps, report,
                            sizeof(report), &g_kbd_toggle) >= 3) {
                ok = 1;
            } else if (usb_control(g_kbd_addr, g_dev0_mps, 0xA1, 1, 0x0100,
                                   (u16)g_kbd_iface, report, sizeof(report)) == 0) {
                ok = 1;
            }
            if (ok) {
                u8 mods = report[0];
                for (i = 2; i < 8; i++) {
                    if (report[i] && report[i] != last[i]) {
                        input_report_key_mod(report[i], mods, 1);
                    } else if (!report[i] && last[i]) {
                        input_report_key_mod(last[i], mods, 0);
                    }
                }
                memcpy(last, report, sizeof(last));
            }
        }
        if (g_mouse_addr > 0) {
            u8 mrep[8];
            int n;
            memset(mrep, 0, sizeof(mrep));
            n = usb_intr_in(g_mouse_addr, g_mouse_ep, g_mouse_mps, mrep,
                            sizeof(mrep), &g_mouse_toggle);
            if (n < 3) {
                if (usb_control(g_mouse_addr, g_dev0_mps, 0xA1, 1, 0x0100,
                                (u16)g_mouse_iface, mrep, 4u) == 0) {
                    n = 4;
                }
            }
            if (n >= 3) {
                input_report_mouse_rel((s8)mrep[1], (s8)mrep[2], mrep[0] & 0x07u);
            }
        }
        if (g_pad_addr > 0) {
            u8 prep[32];
            int n;
            struct gamepad_state gp;
            memset(prep, 0, sizeof(prep));
            memset(&gp, 0, sizeof(gp));
            n = usb_intr_in(g_pad_addr, g_pad_ep, g_pad_mps, prep,
                            g_pad_is_xinput ? 20u : 8u, &g_pad_toggle);
            if (n > 0) {
                int ok = g_pad_is_xinput
                         ? gamepad_decode_xinput(prep, (u32)n, &gp)
                         : gamepad_decode_hid(prep, (u32)n, &gp);
                if (ok == 0) {
                    input_report_gamepad(&gp);
                }
            }
        }
        msleep(10);
    }
}

static int usb_hotplug_enumerate(void)
{
    int usb_net_init(void);
    if (!g_usb_ready) {
        return -1;
    }
    if (usb_enumerate_port(0) != 0) {
        return -1;
    }
    if (g_kbd_addr > 0 || g_mouse_addr > 0 || g_pad_addr > 0) {
        static int g_kbd_spawned;
        if (!g_kbd_spawned) {
            g_kbd_spawned = 1;
            thread_create("usbhid", usb_kbd_thread, 0, 4096);
        }
    }
    if (g_net_info.present) {
        (void)usb_net_init();
    }
    return 0;
}

static void usb_poll_thread(void *arg)
{
    int was_conn = (usb_rd(EHCI_PORTSC(0)) & EHCI_PORTSC_CONN) ? 1 : 0;
    (void)arg;
    for (;;) {
        msleep(500);
        if (!g_usb_ready) {
            continue;
        }
        {
            u32 sc = usb_rd(EHCI_PORTSC(0));
            int now_conn = (sc & EHCI_PORTSC_CONN) ? 1 : 0;
            if (now_conn && !was_conn) {
                pr_info("usb: hotplug connect (portsc=0x%08x)\n", sc);
                mdelay(50);
                (void)usb_hotplug_enumerate();
            } else if (!now_conn && was_conn) {
                struct gamepad_state empty;
                memset(&empty, 0, sizeof(empty));
                input_report_gamepad(&empty);
                pr_info("usb: device disconnected\n");
                g_kbd_addr = -1;
                g_mouse_addr = -1;
                g_pad_addr = -1;
            }
            was_conn = now_conn;
        }
    }
}

int usb_init(void)
{
    static const struct {
        int id;
        int idx;
        int clk;
    } cands[3] = {
        { 3, 2, TEGRA_CLK_USB3 },
        { 2, 1, TEGRA_CLK_USB2 },
        { 1, 0, TEGRA_CLK_USB1 },
    };
    int i, first_ok = -1, conn_ok = -1, pos = 0;

    memset(g_usb_status, 0, sizeof(g_usb_status));
#ifdef PLATFORM_GPIO_USB3_VBUS
    gpio_direction_output(PLATFORM_GPIO_USB3_VBUS, 1);
#endif
    if (tegra_dev_accessible(TEGRA_CLK_XUSB_HOST)) {
        u32 xsc = readl(TEGRA_XUSB_BASE + 0x420u);
        u32 mux = readl(TEGRA_XUSB_PADCTL_BASE + XUSB_PADCTL_USB2_PAD_MUX);
        /* TRM p.1649-1650: bits [3:0] select USB2 OTG Pad Port 0/1 owner
         * (0 = SNPS/EHCI, 1 = XUSB). Route USB2 pads to EHCI so keyboards,
         * mice, gamepads, and RNDIS work without XUSB Falcon firmware. */
        if (mux & 0x0Fu) {
            writel(mux & ~0x0Fu, TEGRA_XUSB_PADCTL_BASE + XUSB_PADCTL_USB2_PAD_MUX);
            mdelay(2);
            pr_info("usb: XUSB_PADCTL_USB2_PAD_MUX 0x%08x -> 0x%08x (EHCI)\n",
                    mux, mux & ~0x0Fu);
        }
        pos += snprintf(g_usb_status + pos, sizeof(g_usb_status) - (size_t)pos,
                        "XUSB(%08x) ", xsc);
        pr_info("usb: Tegra XUSB xHCI clocked @ 0x%08x (portsc=0x%08x)\n",
                TEGRA_XUSB_BASE, xsc);
    } else {
        pos += snprintf(g_usb_status + pos, sizeof(g_usb_status) - (size_t)pos,
                        "XUSB=off ");
    }

    for (i = 0; i < 3; i++) {
        uptr cap;
        u32 sc;
        if (!tegra_dev_accessible(cands[i].clk)) {
            continue;
        }
        cap = TEGRA_USB_BASE(cands[i].idx) + TEGRA_USB_CAP_OFFSET;
        g_cap_base = cap;
        if (usb_controller_reset() != 0) {
            continue;
        }
        usb_port_power(0);
        sc = usb_rd(EHCI_PORTSC(0));
        if (pos < (int)sizeof(g_usb_status) - 16) {
            pos += snprintf(g_usb_status + pos, sizeof(g_usb_status) - (size_t)pos,
                            "U%d=%s ", cands[i].id,
                            (sc & EHCI_PORTSC_CONN) ? "CONN" : "empty");
        }
        pr_info("usb: EHCI USB%d @ 0x%08x portsc=0x%08x (%s)\n",
                cands[i].id, (u32)TEGRA_USB_BASE(cands[i].idx), sc,
                (sc & EHCI_PORTSC_CONN) ? "connected" : "empty");
        if (first_ok < 0) {
            first_ok = i;
        }
        if ((sc & EHCI_PORTSC_CONN) && conn_ok < 0) {
            conn_ok = i;
            break;
        }
    }

    i = (conn_ok >= 0) ? conn_ok : first_ok;
    if (i < 0) {
        if (!pos) {
            strlcpy(g_usb_status, "no EHCI/XUSB clocked", sizeof(g_usb_status));
        }
        pr_info("usb: EHCI controllers unclocked\n");
        return -1;
    }

    g_cap_base = TEGRA_USB_BASE(cands[i].idx) + TEGRA_USB_CAP_OFFSET;
    if (usb_controller_reset() != 0 || usb_build_lists() != 0) {
        pr_warn("usb: EHCI USB%d init failed\n", cands[i].id);
        return -1;
    }
    g_usb_ready = 1;
    usb_port_power(0);
    (void)usb_enumerate_port(0);
    pr_info("usb: EHCI USB%d ready @ 0x%08x\n", cands[i].id,
            (u32)(g_cap_base - TEGRA_USB_CAP_OFFSET));
    return 0;
}

void usb_start_threads(void)
{
    static int g_started;
    if (g_started || !g_usb_ready) {
        return;
    }
    g_started = 1;
    if (g_kbd_addr > 0 || g_mouse_addr > 0 || g_pad_addr > 0) {
        thread_create("usbhid", usb_kbd_thread, 0, 4096);
    }
    thread_create("usbpoll", usb_poll_thread, 0, 4096);
}

int usb_control_xfer(int addr, int mps, u8 request_type, u8 request,
                     u16 value, u16 index, void *data, u16 len)
{
    if (!g_usb_ready) {
        return -1;
    }
    return usb_control(addr, mps ? mps : g_dev0_mps, request_type, request,
                       value, index, data, len);
}

int usb_bulk_xfer(int addr, int ep, int mps, int in, void *buf, u32 len,
                  u8 *toggle)
{
    u8 *stage = g_dma + 512u;
    struct qtd *q = &g_qtd[3];
    u32 xfer_len = len > 2048u ? 2048u : len;
    u32 rem;
    int t = (toggle && *toggle) ? 1 : 0;

    if (!g_usb_ready || !g_ep0_qh || !g_qtd || !g_dma || !buf || !xfer_len) {
        return -1;
    }
    if (!in) {
        memcpy(stage, buf, xfer_len);
    }
    dcache_clean_invalidate_range((uptr)stage, (uptr)stage + xfer_len);
    qtd_init(q, in ? QTD_PID_IN : QTD_PID_OUT, xfer_len, stage, 1, t);
    dcache_clean_range((uptr)q, (uptr)q + sizeof(*q));

    g_ep0_qh->horiz_link = (u32)(uptr)g_async_head | BIT(1);
    g_ep0_qh->ep_char = ((u32)(mps ? mps : 512) << 16) | BIT(14) | (2u << 12) |
                        ((u32)(ep & 0x0Fu) << 8) | ((u32)addr & 0x7Fu);
    g_ep0_qh->ep_cap = (1u << 30);
    g_ep0_qh->cur_qtd = 0;
    g_ep0_qh->next_qtd = (u32)(uptr)q;
    g_ep0_qh->alt_qtd = 1u;
    g_ep0_qh->token = 0;
    dcache_clean_range((uptr)g_ep0_qh, (uptr)g_ep0_qh + 64u);

    if (qh_wait_idle(60u) != 0) {
        return -1;
    }
    if (g_ep0_qh->token & QTD_STATUS_HALTED) {
        return -1;
    }
    if (toggle) {
        *toggle = (u8)((g_ep0_qh->token >> 31) & 1u);
    }
    rem = (g_ep0_qh->token >> 16) & 0x7FFFu;
    xfer_len = (rem <= xfer_len) ? (xfer_len - rem) : 0u;
    if (in && xfer_len) {
        dcache_invalidate_range((uptr)stage, (uptr)stage + xfer_len);
        memcpy(buf, stage, xfer_len);
    }
    return (int)xfer_len;
}

const struct usb_net_info *usb_get_net_info(void)
{
    return g_net_info.present ? &g_net_info : 0;
}
