/*
 * SurfaceRT_OS - Zero-firmware backup networking over USB:
 *   - Microsoft / Android RNDIS (Phone USB Tethering!)
 *   - USB CDC-ECM Ethernet dongles (ASIX/AX88179-ECM, RTL8153-ECM, Linux gadget)
 */
#include <srtos/usb.h>
#include <srtos/net.h>
#include <srtos/kernel.h>
#include <srtos/sched.h>
#include <srtos/clock.h>
#include <srtos/string.h>

#define RNDIS_MSG_PACKET    0x00000001u
#define RNDIS_MSG_INIT      0x00000002u
#define RNDIS_MSG_SET       0x00000005u
#define RNDIS_OID_PKT_FILT  0x0001010Eu
#define RNDIS_HDR_LEN       44u

static inline void le32_put(u8 *p, u32 v)
{
    p[0] = (u8)(v & 0xFFu);
    p[1] = (u8)((v >> 8) & 0xFFu);
    p[2] = (u8)((v >> 16) & 0xFFu);
    p[3] = (u8)((v >> 24) & 0xFFu);
}

static inline u32 le32_get(const u8 *p)
{
    return (u32)p[0] | ((u32)p[1] << 8) | ((u32)p[2] << 16) |
           ((u32)p[3] << 24);
}

/* ------------------------------------------- Host-testable RNDIS codecs --- */
u32 rndis_build_init_msg(u8 *out, u32 out_max, u32 req_id)
{
    if (!out || out_max < 24u) {
        return 0;
    }
    memset(out, 0, 24u);
    le32_put(out + 0, RNDIS_MSG_INIT);
    le32_put(out + 4, 24u);
    le32_put(out + 8, req_id);
    le32_put(out + 12, 1u);     /* MajorVersion */
    le32_put(out + 16, 0u);     /* MinorVersion */
    le32_put(out + 20, 4096u);  /* MaxTransferSize */
    return 24u;
}

u32 rndis_build_set_filter_msg(u8 *out, u32 out_max, u32 req_id, u32 filter)
{
    if (!out || out_max < 32u) {
        return 0;
    }
    memset(out, 0, 32u);
    le32_put(out + 0, RNDIS_MSG_SET);
    le32_put(out + 4, 32u);
    le32_put(out + 8, req_id);
    le32_put(out + 12, RNDIS_OID_PKT_FILT);
    le32_put(out + 16, 4u);     /* InformationBufferLength */
    le32_put(out + 20, 20u);    /* Offset from RequestId field (byte 8) */
    le32_put(out + 28, filter);
    return 32u;
}

u32 rndis_encap_packet(u8 *out, u32 out_max, const u8 *eth, u32 eth_len)
{
    if (!out || !eth || !eth_len || RNDIS_HDR_LEN + eth_len > out_max) {
        return 0;
    }
    memset(out, 0, RNDIS_HDR_LEN);
    le32_put(out + 0, RNDIS_MSG_PACKET);
    le32_put(out + 4, RNDIS_HDR_LEN + eth_len);
    le32_put(out + 8, 36u);     /* DataOffset relative to byte 8 */
    le32_put(out + 12, eth_len);
    memcpy(out + RNDIS_HDR_LEN, eth, eth_len);
    return RNDIS_HDR_LEN + eth_len;
}

int rndis_decap_packet(const u8 *in, u32 in_len, const u8 **eth_out,
                       u32 *eth_len_out)
{
    u32 msg_type, msg_len, data_off, data_len, abs_off;

    if (!in || in_len < RNDIS_HDR_LEN) {
        return -1;
    }
    msg_type = le32_get(in + 0);
    msg_len = le32_get(in + 4);
    data_off = le32_get(in + 8);
    data_len = le32_get(in + 12);
    if (msg_type != RNDIS_MSG_PACKET || msg_len > in_len) {
        return -1;
    }
    abs_off = 8u + data_off;
    if (abs_off + data_len > msg_len || data_len < 14u) {
        return -1;
    }
    if (eth_out) {
        *eth_out = in + abs_off;
    }
    if (eth_len_out) {
        *eth_len_out = data_len;
    }
    return 0;
}

/* ------------------------------------------- Runtime USB net_device --- */
#ifndef SRTOS_HOST

static struct net_device g_usb_nd;
static const struct usb_net_info *g_info;
static u8 g_toggle_in;
static u8 g_toggle_out;
static int g_usb_net_up;

static int usb_net_send(struct net_device *nd, const void *data, u32 len)
{
    u8 buf[1600];
    const void *tx = data;
    u32 tx_len = len;
    (void)nd;

    if (!g_usb_net_up || !g_info || len > ETH_MTU + ETH_HDR_LEN) {
        return -1;
    }
    if (g_info->proto == USB_NET_RNDIS) {
        tx_len = rndis_encap_packet(buf, sizeof(buf), (const u8 *)data, len);
        if (!tx_len) {
            return -1;
        }
        tx = buf;
    }
    return usb_bulk_xfer(g_info->dev_addr, g_info->ep_out, g_info->ep_out_mps,
                         0, (void *)tx, tx_len, &g_toggle_out) >= 0 ? 0 : -1;
}

static void usb_net_rx_thread(void *arg)
{
    static u8 rx[2048];
    (void)arg;
    for (;;) {
        if (g_usb_net_up && g_info) {
            int n = usb_bulk_xfer(g_info->dev_addr, g_info->ep_in,
                                  g_info->ep_in_mps, 1, rx, sizeof(rx),
                                  &g_toggle_in);
            if (n > 14) {
                if (g_info->proto == USB_NET_RNDIS) {
                    const u8 *eth = 0;
                    u32 eth_len = 0;
                    if (rndis_decap_packet(rx, (u32)n, &eth, &eth_len) == 0) {
                        net_rx(&g_usb_nd, eth, eth_len);
                    }
                } else {
                    net_rx(&g_usb_nd, rx, (u32)n);
                }
            }
        }
        msleep(10);
    }
}

int usb_net_init(void)
{
    u8 ctrl_buf[64];
    u32 n;

    g_info = usb_get_net_info();
    if (!g_info || !g_info->present) {
        return -1;
    }

    if (g_info->proto == USB_NET_RNDIS) {
        n = rndis_build_init_msg(ctrl_buf, sizeof(ctrl_buf), 1u);
        if (usb_control_xfer(g_info->dev_addr, 64, 0x21, 0x00, 0,
                             (u16)g_info->ctrl_iface, ctrl_buf, (u16)n) != 0) {
            return -1;
        }
        mdelay(10);
        (void)usb_control_xfer(g_info->dev_addr, 64, 0xA1, 0x01, 0,
                               (u16)g_info->ctrl_iface, ctrl_buf,
                               sizeof(ctrl_buf));
        /* RNDIS packet filter: DIRECTED (1) | MULTICAST (2) | BROADCAST (8) */
        n = rndis_build_set_filter_msg(ctrl_buf, sizeof(ctrl_buf), 2u, 0x0Bu);
        (void)usb_control_xfer(g_info->dev_addr, 64, 0x21, 0x00, 0,
                               (u16)g_info->ctrl_iface, ctrl_buf, (u16)n);
    } else {
        (void)usb_control_xfer(g_info->dev_addr, 64, 0x01, 11,
                               (u16)g_info->data_alt, (u16)g_info->data_iface,
                               0, 0);
    }

    memset(&g_usb_nd, 0, sizeof(g_usb_nd));
    strlcpy(g_usb_nd.name, "usb0", sizeof(g_usb_nd.name));
    g_usb_nd.mac[0] = 0x02;
    g_usb_nd.mac[1] = 0x55;
    g_usb_nd.mac[2] = 0x53;
    g_usb_nd.mac[3] = 0x42;
    g_usb_nd.mac[4] = (u8)(g_info->vendor_id >> 8);
    g_usb_nd.mac[5] = (u8)(g_info->product_id & 0xFFu);
    g_usb_nd.mtu = ETH_MTU;
    g_usb_nd.send = usb_net_send;

    g_usb_net_up = 1;
    net_register_device(&g_usb_nd);
    thread_create("usb0", usb_net_rx_thread, 0, 8192);
    pr_info("usbnet: %s ready on usb0 (%04x:%04x)\n",
            g_info->proto == USB_NET_RNDIS ? "RNDIS" : "CDC-ECM",
            g_info->vendor_id, g_info->product_id);
    dhcp_start(&g_usb_nd);
    return 0;
}

#endif /* !SRTOS_HOST */
