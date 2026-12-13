/*
 * SurfaceRT_OS - USB host transport & CDC-ECM / RNDIS networking helpers
 */
#ifndef SRTOS_USB_H
#define SRTOS_USB_H

#include <srtos/types.h>

#define USB_NET_NONE  0
#define USB_NET_ECM   1
#define USB_NET_RNDIS 2

struct usb_net_info {
    int present;
    int proto; /* USB_NET_ECM or USB_NET_RNDIS */
    int dev_addr;
    int ctrl_iface;
    int data_iface;
    int data_alt;
    u8  ep_in;
    u16 ep_in_mps;
    u8  ep_out;
    u16 ep_out_mps;
    u16 vendor_id;
    u16 product_id;
};

int usb_control_xfer(int addr, int mps, u8 request_type, u8 request,
                     u16 value, u16 index, void *data, u16 len);
int usb_bulk_xfer(int addr, int ep, int mps, int in, void *buf, u32 len,
                  u8 *toggle);
const struct usb_net_info *usb_get_net_info(void);
int usb_net_init(void);

/* Host-testable RNDIS protocol codecs (Microsoft/Android USB Tethering) */
u32 rndis_build_init_msg(u8 *out, u32 out_max, u32 req_id);
u32 rndis_build_set_filter_msg(u8 *out, u32 out_max, u32 req_id, u32 filter);
u32 rndis_encap_packet(u8 *out, u32 out_max, const u8 *eth, u32 eth_len);
int rndis_decap_packet(const u8 *in, u32 in_len, const u8 **eth_out,
                       u32 *eth_len_out);

#endif
