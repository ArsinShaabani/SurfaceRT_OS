/*
 * SurfaceRT_OS - Marvell Avastar SDIO Wi-Fi driver (88W8897 / 88W8797)
 *
 * Implements mainline Linux `mwifiex` SDIO transport, helper firmware download,
 * HostCmd control plane (FUNC_INIT, GET_HW_SPEC, MAC_CONTROL, SCAN,
 * SUPPLICANT_PMK, ASSOCIATE, DEAUTH), TxPD/RxPD data encapsulation, and `wlan0`
 * net_device integration.
 *
 * Firmware search paths on the mounted ESP (fetched via tools/fetch_wifi_firmware.py):
 *   Surface 2 (tegra114): /firmware/sd8897.bin or /firmware/sd8897_uapsta.bin
 *   Surface RT (tegra30): /firmware/88w8797.bin or /firmware/sd8797_uapsta.bin
 */
#include <srtos/wlan.h>
#include <srtos/kernel.h>
#include <srtos/net.h>
#include <srtos/vfs.h>
#include <srtos/mm.h>
#include <srtos/sched.h>
#include <srtos/arch.h>
#include <srtos/string.h>
#include <srtos/clock.h>

/* SDIO interface packet types (mwifiex_sdio_host_to_card) */
#define MWIFIEX_TYPE_DATA   0u
#define MWIFIEX_TYPE_CMD    1u
#define MWIFIEX_TYPE_EVENT  3u
#define MWIFIEX_INTF_HDR    4u
#define MWIFIEX_CMD_HDR     8u

/* HostCmd IDs (mwifiex fw.h) */
#define CMD_GET_HW_SPEC           0x0003u
#define CMD_802_11_SCAN           0x0006u
#define CMD_802_11_ASSOCIATE      0x0012u
#define CMD_802_11_DEAUTHENTICATE 0x0024u
#define CMD_MAC_CONTROL           0x0028u
#define CMD_FUNC_INIT             0x00A9u
#define CMD_SUPPLICANT_PMK        0x00C4u
#define CMD_RET_BIT               0x8000u

/* TLVs (mwifiex fw.h) */
#define EID_SSID                  0x0000u
#define EID_SUPP_RATES            0x0001u
#define EID_DS_PARAMS             0x0003u
#define EID_CF_PARAMS             0x0004u
#define EID_RSN                   0x0030u
#define TLV_CHANLIST              0x0101u
#define TLV_AUTH_TYPE             0x011Fu
#define TLV_WPA_PASSPHRASE        0x013Cu

#define MAC_ACT_RX_ON             BIT(0)
#define MAC_ACT_TX_ON             BIT(1)
#define MAC_ACT_ETHERNETII        BIT(4)
#define MAC_ACT_ALL_MULTICAST     BIT(8)

static inline void put_le16(u8 *p, u16 v)
{
    p[0] = (u8)(v & 0xFFu);
    p[1] = (u8)(v >> 8);
}

static inline void put_le32(u8 *p, u32 v)
{
    p[0] = (u8)(v & 0xFFu);
    p[1] = (u8)((v >> 8) & 0xFFu);
    p[2] = (u8)((v >> 16) & 0xFFu);
    p[3] = (u8)((v >> 24) & 0xFFu);
}

static inline u16 get_le16(const u8 *p)
{
    return (u16)p[0] | ((u16)p[1] << 8);
}

static u32 put_tlv(u8 *p, u16 type, const void *val, u16 len)
{
    put_le16(p + 0, type);
    put_le16(p + 2, len);
    if (len && val) {
        memcpy(p + 4, val, len);
    }
    return 4u + (u32)len;
}

/* ------------------------------------------------ Host-testable codecs --- */
u32 mwifiex_build_cmd_hdr(u8 *buf, u16 cmd, u16 seq, u16 cmd_size)
{
    put_le16(buf + 0, (u16)(MWIFIEX_INTF_HDR + cmd_size));
    put_le16(buf + 2, (u16)MWIFIEX_TYPE_CMD);
    put_le16(buf + 4, cmd);
    put_le16(buf + 6, cmd_size);
    put_le16(buf + 8, seq);
    put_le16(buf + 10, 0);
    return MWIFIEX_INTF_HDR + MWIFIEX_CMD_HDR;
}

u32 mwifiex_build_scan_cmd(u8 *buf, u16 seq, const char *ssid)
{
    u8 *p = buf + MWIFIEX_INTF_HDR + MWIFIEX_CMD_HDR;
    u8 ch;
    u32 body = 0;

    p[0] = 1u; /* BSS_MODE_INFRA */
    memset(p + 1, 0, 6); /* broadcast BSSID */
    p += 7;
    body += 7u;

    if (ssid && ssid[0]) {
        u16 slen = (u16)strlen(ssid);
        if (slen > 32u) slen = 32u;
        p += put_tlv(p, EID_SSID, ssid, slen);
        body += 4u + slen;
    }

    /* Channel list TLV covering 2.4 GHz channels 1..11 (7 bytes per entry). */
    put_le16(p + 0, TLV_CHANLIST);
    put_le16(p + 2, (u16)(11u * 7u));
    p += 4;
    for (ch = 1; ch <= 11; ch++) {
        p[0] = 0u; /* 2.4 GHz */
        p[1] = ch;
        p[2] = 0u; /* active scan */
        put_le16(p + 3, 20u);
        put_le16(p + 5, 100u);
        p += 7;
    }
    body += 4u + 11u * 7u;

    mwifiex_build_cmd_hdr(buf, CMD_802_11_SCAN, seq,
                          (u16)(MWIFIEX_CMD_HDR + body));
    return MWIFIEX_INTF_HDR + MWIFIEX_CMD_HDR + body;
}

u32 mwifiex_build_pmk_cmd(u8 *buf, u16 seq, const char *ssid, const char *pass)
{
    u8 *p = buf + MWIFIEX_INTF_HDR + MWIFIEX_CMD_HDR;
    u16 slen = ssid ? (u16)strlen(ssid) : 0u;
    u16 plen = pass ? (u16)strlen(pass) : 0u;
    u32 body = 0;

    if (slen > 32u) slen = 32u;
    if (plen > 63u) plen = 63u;

    /* cache_result / action = SET (1) */
    put_le16(p, 1u);
    p += 2;
    body += 2u;

    p += put_tlv(p, EID_SSID, ssid, slen);
    body += 4u + slen;

    p += put_tlv(p, TLV_WPA_PASSPHRASE, pass, plen);
    body += 4u + plen;

    mwifiex_build_cmd_hdr(buf, CMD_SUPPLICANT_PMK, seq,
                          (u16)(MWIFIEX_CMD_HDR + body));
    return MWIFIEX_INTF_HDR + MWIFIEX_CMD_HDR + body;
}

u32 mwifiex_build_assoc_cmd(u8 *buf, u16 seq, const struct wlan_bss *bss)
{
    static const u8 std_rates[12] = {
        0x82, 0x84, 0x8B, 0x96, 0x0C, 0x12, 0x18, 0x24, 0x30, 0x48, 0x60, 0x6C
    };
    static const u8 cf_zero[6] = { 0, 0, 0, 0, 0, 0 };
    u8 *p = buf + MWIFIEX_INTF_HDR + MWIFIEX_CMD_HDR;
    u16 auth = 0;
    u16 slen;
    u8 ch;
    u32 body = 0;

    if (!bss) {
        return 0;
    }
    memcpy(p, bss->bssid, 6);
    put_le16(p + 6, bss->cap_info ? bss->cap_info : 0x0411u);
    put_le16(p + 8, 10u);  /* listen interval */
    put_le16(p + 10, 100u);
    p[12] = 1u;            /* dtim_period */
    p += 13;
    body += 13u;

    slen = (u16)strlen(bss->ssid);
    if (slen > 32u) slen = 32u;
    p += put_tlv(p, EID_SSID, bss->ssid, slen);
    body += 4u + slen;

    ch = bss->channel ? bss->channel : 1u;
    p += put_tlv(p, EID_DS_PARAMS, &ch, 1u);
    body += 5u;

    p += put_tlv(p, EID_CF_PARAMS, cf_zero, sizeof(cf_zero));
    body += 4u + sizeof(cf_zero);

    p += put_tlv(p, EID_SUPP_RATES, std_rates, sizeof(std_rates));
    body += 4u + sizeof(std_rates);

    p += put_tlv(p, TLV_AUTH_TYPE, &auth, sizeof(auth));
    body += 4u + sizeof(auth);

    if (bss->security == WLAN_SEC_WPA2_PSK && bss->rsn_len > 0 &&
        bss->rsn_len <= sizeof(bss->rsn_ie)) {
        p += put_tlv(p, EID_RSN, bss->rsn_ie, bss->rsn_len);
        body += 4u + bss->rsn_len;
    }

    mwifiex_build_cmd_hdr(buf, CMD_802_11_ASSOCIATE, seq,
                          (u16)(MWIFIEX_CMD_HDR + body));
    return MWIFIEX_INTF_HDR + MWIFIEX_CMD_HDR + body;
}

int mwifiex_parse_scan_rsp(const u8 *rsp, u32 rsp_len, struct wlan_bss *out,
                           int max_out)
{
    u32 bss_bytes, off;
    u8 sets, idx;
    int count = 0;

    if (!rsp || !out || max_out <= 0 || rsp_len < MWIFIEX_CMD_HDR + 3u) {
        return 0;
    }
    bss_bytes = get_le16(rsp + MWIFIEX_CMD_HDR);
    sets = rsp[MWIFIEX_CMD_HDR + 2u];
    off = MWIFIEX_CMD_HDR + 3u;
    if (off + bss_bytes > rsp_len) {
        bss_bytes = rsp_len - off;
    }

    for (idx = 0; idx < sets && count < max_out && off + 2u <= rsp_len; idx++) {
        u16 entry_len = get_le16(rsp + off);
        u32 end, pos;
        struct wlan_bss *b = &out[count];
        off += 2u;
        if (!entry_len || off + entry_len > rsp_len) {
            break;
        }
        end = off + entry_len;
        if (entry_len < 19u) {
            off = end;
            continue;
        }
        memset(b, 0, sizeof(*b));
        memcpy(b->bssid, rsp + off, 6);
        b->rssi = (s8)(-(int)rsp[off + 6u]);
        b->cap_info = get_le16(rsp + off + 17u);
        if (b->cap_info & 0x0010u) {
            b->security = WLAN_SEC_WEP;
        }
        pos = off + 19u;

        while (pos + 2u <= end) {
            u8 eid = rsp[pos];
            u8 elen = rsp[pos + 1u];
            const u8 *ed = rsp + pos + 2u;
            if (pos + 2u + elen > end) {
                break;
            }
            if (eid == EID_SSID && elen > 0u) {
                u8 cpy = elen > 32u ? 32u : elen;
                memcpy(b->ssid, ed, cpy);
                b->ssid[cpy] = 0;
            } else if (eid == EID_DS_PARAMS && elen >= 1u) {
                b->channel = ed[0];
            } else if (eid == EID_RSN && elen > 0u) {
                u8 cpy = elen > sizeof(b->rsn_ie) ? (u8)sizeof(b->rsn_ie) : elen;
                memcpy(b->rsn_ie, ed, cpy);
                b->rsn_len = cpy;
                b->security = WLAN_SEC_WPA2_PSK;
            }
            pos += 2u + elen;
        }
        count++;
        off = end;
    }
    return count;
}

u32 mwifiex_encap_txpd(u8 *out, u32 out_max, const u8 *eth, u32 eth_len)
{
    /* struct txpd is 20 bytes after the 4-byte SDIO interface header. */
    const u32 txpd_size = 20u;
    const u32 hdr_total = MWIFIEX_INTF_HDR + txpd_size;
    u8 *txpd;

    if (!out || !eth || !eth_len || hdr_total + eth_len > out_max) {
        return 0;
    }
    put_le16(out + 0, (u16)(hdr_total + eth_len));
    put_le16(out + 2, (u16)MWIFIEX_TYPE_DATA);

    txpd = out + MWIFIEX_INTF_HDR;
    memset(txpd, 0, txpd_size);
    put_le16(txpd + 2, (u16)eth_len);    /* tx_pkt_length */
    put_le16(txpd + 4, (u16)txpd_size);  /* tx_pkt_offset */
    memcpy(out + hdr_total, eth, eth_len);
    return hdr_total + eth_len;
}

int mwifiex_decap_rxpd(const u8 *in, u32 in_len, const u8 **eth_out,
                       u32 *eth_len_out)
{
    u16 sdio_len, sdio_type, pkt_len, pkt_off;
    const u8 *rxpd;

    if (!in || in_len < MWIFIEX_INTF_HDR + 12u) {
        return -1;
    }
    sdio_len = get_le16(in + 0);
    sdio_type = get_le16(in + 2);
    if (sdio_type != MWIFIEX_TYPE_DATA || sdio_len > in_len) {
        return -1;
    }
    rxpd = in + MWIFIEX_INTF_HDR;
    pkt_len = get_le16(rxpd + 2);
    pkt_off = get_le16(rxpd + 4);
    if (MWIFIEX_INTF_HDR + (u32)pkt_off + (u32)pkt_len > sdio_len || pkt_len < 14u) {
        return -1;
    }
    if (eth_out) {
        *eth_out = rxpd + pkt_off;
    }
    if (eth_len_out) {
        *eth_len_out = pkt_len;
    }
    return 0;
}

int mwifiex_parse_cis_manfid(const u8 *cis, u32 cis_len, u16 *vid_out,
                             u16 *pid_out)
{
    u32 pos = 0;

    if (!cis || cis_len < 2u) {
        return -1;
    }
    while (pos < cis_len) {
        u8 code = cis[pos++];
        u8 len;
        if (code == 0x00u) {
            continue; /* CISTPL_NULL */
        }
        if (code == 0xFFu || pos >= cis_len) {
            break;    /* CISTPL_END */
        }
        len = cis[pos++];
        if (pos + len > cis_len) {
            break;
        }
        if (code == 0x20u && len >= 4u) { /* CISTPL_MANFID */
            if (vid_out) *vid_out = get_le16(cis + pos);
            if (pid_out) *pid_out = get_le16(cis + pos + 2u);
            return 0;
        }
        pos += len;
    }
    return -1;
}

/* ------------------------------------------- Hardware SDIO / FW driver --- */
#ifndef SRTOS_HOST
#include <srtos/soc.h>

int sdio_cmd(int host_index, u32 cmd, u32 arg, u32 flags, u32 *resp);
int sdio_readb(int host_index, u8 fn, u32 addr, u8 *out);
int sdio_writeb(int host_index, u8 fn, u32 addr, u8 val);
int sdio_set_clock(int host_index, u32 hz);
int sdio_set_bus_width(int host_index, int width);
int sdio_cmd53_fn(int host_index, u8 fn, int write, int incr_addr, u32 addr,
                  void *buf, u32 blocks, u32 block_size);

#define SDIO_HOST_INDEX PLATFORM_SDMMC_WIFI
#define SDIO_BLOCK_SZ   256u
#define FW_MAX_SIZE     (1024u * 1024u)
#define FW_READY_MAGIC  0xFEDCu

/* Marvell SDIO card register maps (verified against mainline mwifiex/sdio.c) */
struct mwifiex_reg_map {
    u8 poll_reg;
    u8 base0, base1;
    u8 status0, status1;
    u8 int_rsr, int_mask, int_status;
    u8 rd_bitmap_l, rd_bitmap_u, rd_bitmap_1l, rd_bitmap_1u;
    u8 wr_bitmap_l, wr_bitmap_u, wr_bitmap_1l, wr_bitmap_1u;
    u8 rd_len_p0_l;
    u8 io_port0, io_port1, io_port2;
    u8 card_misc, card_cfg_2_1;
    u8 cmd_rd_len0, cmd_cfg0, cmd_cfg1;
    int new_mode;
    u8 max_ports;
};

static const struct mwifiex_reg_map reg_sd8897 = {
    .poll_reg = 0xC0,
    .base0 = 0x60, .base1 = 0x61,
    .status0 = 0xC0, .status1 = 0xC1,
    .int_rsr = 0x01, .int_mask = 0x02, .int_status = 0x03,
    .rd_bitmap_l = 0x04, .rd_bitmap_u = 0x05,
    .rd_bitmap_1l = 0x06, .rd_bitmap_1u = 0x07,
    .wr_bitmap_l = 0x08, .wr_bitmap_u = 0x09,
    .wr_bitmap_1l = 0x0A, .wr_bitmap_1u = 0x0B,
    .rd_len_p0_l = 0x0C,
    .card_misc = 0xCC, .card_cfg_2_1 = 0xCD,
    .cmd_rd_len0 = 0xB4, .cmd_cfg0 = 0xB8, .cmd_cfg1 = 0xB9,
    .new_mode = 1, .max_ports = 32
};

static const struct mwifiex_reg_map reg_sd87xx = {
    .poll_reg = 0x30,
    .base0 = 0x40, .base1 = 0x41,
    .status0 = 0x60, .status1 = 0x61,
    .int_rsr = 0x01, .int_mask = 0x02, .int_status = 0x03,
    .rd_bitmap_l = 0x04, .rd_bitmap_u = 0x05,
    .wr_bitmap_l = 0x06, .wr_bitmap_u = 0x07,
    .rd_len_p0_l = 0x08,
    .io_port0 = 0x78, .io_port1 = 0x79, .io_port2 = 0x7A,
    .card_misc = 0x6C,
    .new_mode = 0, .max_ports = 16
};

struct wlan_state {
    int present;
    int fw_ready;
    int connected;
    int is_8897;
    u16 sdio_vid;
    u16 sdio_pid;
    u16 rca;
    u8 cccr_rev;
    u32 ioport;
    u16 cmd_seq;
    u8 mac[6];
    char ssid[33];
    const struct mwifiex_reg_map *reg;
    struct wlan_bss scan_list[WLAN_MAX_BSS];
    int scan_count;
    struct net_device nd;
    int nd_registered;
};

static struct wlan_state W;
static u8 g_sdio_xfer[2048] __aligned(32);
static char g_last_err[96] = "not probed";

static void set_wlan_err(const char *msg)
{
    strlcpy(g_last_err, msg ? msg : "error", sizeof(g_last_err));
}

const char *wlan_last_error(void)
{
    return g_last_err;
}

static int fn1_rd(u32 reg, u8 *v) { return sdio_readb(SDIO_HOST_INDEX, 1u, reg, v); }
static int fn1_wr(u32 reg, u8 v)  { return sdio_writeb(SDIO_HOST_INDEX, 1u, reg, v); }

static u8 g_last_poll_val;

static int poll_card_status(u8 mask, u32 timeout_ms)
{
    u32 start = (u32)clock_uptime_ms();
    u8 v = 0;
    for (;;) {
        if (fn1_rd(W.reg->poll_reg, &v) == 0) {
            g_last_poll_val = v;
            if ((v & mask) == mask) {
                return 0;
            }
        }
        if ((u32)clock_uptime_ms() - start > timeout_ms) {
            return -1;
        }
        udelay(50);
    }
}

static u16 read_fw_status(void)
{
    u8 s0 = 0, s1 = 0;
    if (fn1_rd(W.reg->status0, &s0) != 0 || fn1_rd(W.reg->status1, &s1) != 0) {
        return 0;
    }
    return (u16)s0 | ((u16)s1 << 8);
}

static int init_sdio_ioport(void)
{
    u8 reg = 0;
    if (W.reg->new_mode) {
        W.ioport = 0x10000u;
        if (fn1_rd(W.reg->card_cfg_2_1, &reg) != 0 ||
            fn1_wr(W.reg->card_cfg_2_1, (u8)(reg | 0x01u)) != 0) {
            return -1;
        }
        if (fn1_rd(W.reg->cmd_cfg0, &reg) != 0 ||
            fn1_wr(W.reg->cmd_cfg0, (u8)(reg | 0x04u)) != 0) {
            return -1;
        }
        if (fn1_rd(W.reg->cmd_cfg1, &reg) != 0 ||
            fn1_wr(W.reg->cmd_cfg1, (u8)(reg | 0x01u)) != 0) {
            return -1;
        }
    } else {
        u8 p0 = 0, p1 = 0, p2 = 0;
        if (fn1_rd(W.reg->io_port0, &p0) != 0 ||
            fn1_rd(W.reg->io_port1, &p1) != 0 ||
            fn1_rd(W.reg->io_port2, &p2) != 0) {
            return -1;
        }
        W.ioport = (u32)p0 | ((u32)p1 << 8) | ((u32)p2 << 16);
    }

    if (fn1_rd(W.reg->int_rsr, &reg) == 0) {
        (void)fn1_wr(W.reg->int_rsr, (u8)(reg | 0xFFu));
    }
    if (fn1_rd(W.reg->card_misc, &reg) == 0) {
        (void)fn1_wr(W.reg->card_misc, (u8)(reg | BIT(4))); /* AUTO_RE_ENABLE_INT */
    }
    /* Wake Marvell SD8797/SD8897 card CPU out of sleep (CONFIGURATION_REG 0x00
     * = HOST_POWER_UP BIT(1) = 0x02) so reg 0x30 asserts IO_READY|DN_LD_CARD_RDY
     * instead of staying asleep at 0x04 (CIS_CARD_RDY only)! */
    (void)fn1_wr(W.reg->int_mask, 0x00u);
    (void)fn1_wr(0x00u, 0x02u); /* HOST_POWER_UP */
    mdelay(25);
    return 0;
}

static int load_fw_file(u8 *buf, u32 max_sz, u32 *out_sz, const char **used_path)
{
    static const char *const paths_87xx[] = {
        "/firmware/88w8797.bin",
        "/usb/firmware/88w8797.bin",
        "/firmware/sd8797_uapsta.bin",
        "/firmware/sd8897.bin",
        "/usb/firmware/sd8897.bin",
        "/firmware/sd8897_uapsta.bin",
    };
    static const char *const paths_8897[] = {
        "/firmware/sd8897.bin",
        "/usb/firmware/sd8897.bin",
        "/firmware/sd8897_uapsta.bin",
        "/firmware/88w8797.bin",
        "/usb/firmware/88w8797.bin",
        "/firmware/sd8797_uapsta.bin",
    };
    const struct srt_bootinfo *bi = bootinfo();
    const char *const *paths = W.is_8897 ? paths_8897 : paths_87xx;
    unsigned count = W.is_8897 ? ARRAY_SIZE(paths_8897) : ARRAY_SIZE(paths_87xx);
    unsigned i;

    if (bi && bi->wifi_fw_phys && bi->wifi_fw_size > 16384u &&
        bi->wifi_fw_size <= max_sz) {
        memcpy(buf, (const void *)(uptr)bi->wifi_fw_phys, bi->wifi_fw_size);
        *out_sz = bi->wifi_fw_size;
        *used_path = "ram:/firmware/wifi.bin";
        return 0;
    }

    for (i = 0; i < count; i++) {
        u32 sz = 0;
        if (vfs_read_file(paths[i], buf, max_sz, &sz) == 0 && sz > 16384u) {
            *out_sz = sz;
            *used_path = paths[i];
            return 0;
        }
    }
    return -1;
}

static int prog_firmware_w_helper(void)
{
    u8 *fw, *blk;
    const char *path = 0;
    u32 fw_len = 0, offset = 0, retries = 0, i;
    u16 len = 0;

    if (read_fw_status() == FW_READY_MAGIC) {
        pr_info("wlan: firmware already active on card\n");
        return 0;
    }

    fw = (u8 *)pmm_alloc_pages(FW_MAX_SIZE / PAGE_SIZE);
    if (!fw) {
        return -1;
    }
    if (load_fw_file(fw, FW_MAX_SIZE, &fw_len, &path) != 0) {
        pmm_free_pages(fw, FW_MAX_SIZE / PAGE_SIZE);
        set_wlan_err("missing /firmware/88w8797.bin");
        pr_warn("wlan: missing firmware blob (run tools/fetch_wifi_firmware.py and re-build USB/ESP)\n");
        return -1;
    }
    blk = g_sdio_xfer;
    pr_info("wlan: downloading %u KiB from %s ...\n", fw_len / 1024u, path);

    while (offset < fw_len) {
        u8 b0 = 0, b1 = 0;
        u32 txlen, blocks;

        if (poll_card_status(0x09u, 400u) != 0) {
            /* On offset 0, retry wakeup pulse on CONFIGURATION_REG (0x00) */
            int recovered = 0;
            if (offset == 0u) {
                (void)fn1_wr(0x00u, 0x00u);
                mdelay(10);
                (void)fn1_wr(0x00u, 0x02u); /* HOST_POWER_UP */
                mdelay(30);
                if (poll_card_status(0x09u, 500u) == 0) {
                    recovered = 1;
                } else if (poll_card_status(0x01u, 200u) == 0) {
                    /* Some SD8797 bootROM revs assert DN_LD_CARD_RDY (0x01) */
                    recovered = 1;
                }
            }
            if (!recovered) {
                u8 r00 = 0, r60 = 0, r61 = 0;
                (void)fn1_rd(0x00u, &r00);
                (void)fn1_rd(W.reg->status0, &r60);
                (void)fn1_rd(W.reg->status1, &r61);
                snprintf(g_last_err, sizeof(g_last_err),
                         "FW poll@%u r30=%02x r00=%02x fw=%02x%02x io=%x",
                         offset, g_last_poll_val, r00, r61, r60, W.ioport);
                pr_err("wlan: %s\n", g_last_err);
                pmm_free_pages(fw, FW_MAX_SIZE / PAGE_SIZE);
                return -1;
            }
        }
        len = 0;
        for (i = 0; i < 200u; i++) {
            if (fn1_rd(W.reg->base0, &b0) == 0 &&
                fn1_rd(W.reg->base1, &b1) == 0) {
                len = (u16)b0 | ((u16)b1 << 8);
                if (len) break;
            }
            udelay(15);
        }
        if (!len || len > sizeof(g_sdio_xfer)) {
            pr_err("wlan: bad FW helper chunk len=%u @ %u\n", len, offset);
            pmm_free_pages(fw, FW_MAX_SIZE / PAGE_SIZE);
            return -1;
        }
        if (len & BIT(0)) {
            if (++retries > 5u) {
                pmm_free_pages(fw, FW_MAX_SIZE / PAGE_SIZE);
                return -1;
            }
            len &= (u16)~BIT(0);
            txlen = 0;
        } else {
            retries = 0;
            txlen = (fw_len - offset < len) ? (fw_len - offset) : len;
            memset(blk, 0, sizeof(g_sdio_xfer));
            memcpy(blk, fw + offset, txlen);
        }
        blocks = (len + SDIO_BLOCK_SZ - 1u) / SDIO_BLOCK_SZ;
        if (sdio_cmd53_fn(SDIO_HOST_INDEX, 1u, 1, 1, W.ioport, blk, blocks,
                          SDIO_BLOCK_SZ) != 0) {
            pmm_free_pages(fw, FW_MAX_SIZE / PAGE_SIZE);
            return -1;
        }
        offset += txlen;
    }
    pmm_free_pages(fw, FW_MAX_SIZE / PAGE_SIZE);

    for (i = 0; i < 30u; i++) {
        if (read_fw_status() == FW_READY_MAGIC) {
            pr_info("wlan: firmware active (%u bytes loaded)\n", offset);
            return 0;
        }
        mdelay(50);
    }
    set_wlan_err("FW ready magic timeout");
    pr_warn("wlan: firmware downloaded (%u bytes) but ready magic=0x%04x\n",
            offset, read_fw_status());
    return -1;
}

static volatile int g_sdio_cmd_busy;

static int send_host_cmd(u8 *pkt, u32 len, u8 *rsp_buf, u32 *rsp_len_out)
{
    u32 port = W.reg->new_mode ? (W.ioport | 0x8000u) : W.ioport;
    u32 blocks = (len + SDIO_BLOCK_SZ - 1u) / SDIO_BLOCK_SZ;
    u32 start = (u32)clock_uptime_ms();
    u8 isr = 0;
    u32 rlen = SDIO_BLOCK_SZ;

    if (len > sizeof(g_sdio_xfer)) {
        return -1;
    }
    g_sdio_cmd_busy = 1;
    if (sdio_cmd53_fn(SDIO_HOST_INDEX, 1u, 1, 1, port, pkt, blocks,
                      SDIO_BLOCK_SZ) != 0) {
        g_sdio_cmd_busy = 0;
        return -1;
    }

    for (;;) {
        if (fn1_rd(W.reg->int_status, &isr) == 0) {
            u8 ready = W.reg->new_mode ? (BIT(6) | BIT(0)) : BIT(0);
            if (isr & ready) {
                (void)fn1_wr(W.reg->int_status, (u8)~isr);
                break;
            }
        }
        if ((u32)clock_uptime_ms() - start > 1500u) {
            g_sdio_cmd_busy = 0;
            return -1;
        }
        msleep(5);
    }

    if (W.reg->new_mode) {
        u8 l0 = 0, l1 = 0;
        if (fn1_rd(W.reg->cmd_rd_len0, &l0) == 0 &&
            fn1_rd((u32)W.reg->cmd_rd_len0 + 1u, &l1) == 0) {
            u32 v = (u32)l0 | ((u32)l1 << 8);
            if (v >= 12u && v <= sizeof(g_sdio_xfer)) {
                rlen = ((v + SDIO_BLOCK_SZ - 1u) / SDIO_BLOCK_SZ) * SDIO_BLOCK_SZ;
            }
        }
    } else {
        u8 l0 = 0, l1 = 0;
        if (fn1_rd(W.reg->rd_len_p0_l, &l0) == 0 &&
            fn1_rd((u32)W.reg->rd_len_p0_l + 1u, &l1) == 0) {
            u32 v = (u32)l0 | ((u32)l1 << 8);
            if (v >= 12u && v <= sizeof(g_sdio_xfer)) {
                rlen = ((v + SDIO_BLOCK_SZ - 1u) / SDIO_BLOCK_SZ) * SDIO_BLOCK_SZ;
            }
        }
    }

    if (sdio_cmd53_fn(SDIO_HOST_INDEX, 1u, 0, 1, port, rsp_buf,
                      rlen / SDIO_BLOCK_SZ, SDIO_BLOCK_SZ) != 0) {
        g_sdio_cmd_busy = 0;
        return -1;
    }
    g_sdio_cmd_busy = 0;
    if (rsp_len_out) {
        u16 pkt_sz = get_le16(rsp_buf);
        *rsp_len_out = (pkt_sz > 4u && pkt_sz <= rlen) ? (pkt_sz - 4u) : (rlen - 4u);
    }
    return 0;
}

static int cmd_simple(u16 cmd, const void *body, u16 body_len, u8 *rsp_out,
                      u32 *rsp_len_out)
{
    u32 rlen = 0;
    u16 res;
    memset(g_sdio_xfer, 0, sizeof(g_sdio_xfer));
    if (body && body_len) {
        memcpy(g_sdio_xfer + MWIFIEX_INTF_HDR + MWIFIEX_CMD_HDR, body, body_len);
    }
    mwifiex_build_cmd_hdr(g_sdio_xfer, cmd, ++W.cmd_seq,
                          (u16)(MWIFIEX_CMD_HDR + body_len));
    if (send_host_cmd(g_sdio_xfer, MWIFIEX_INTF_HDR + MWIFIEX_CMD_HDR + body_len,
                      g_sdio_xfer, &rlen) != 0) {
        return -1;
    }
    res = get_le16(g_sdio_xfer + MWIFIEX_INTF_HDR + 6u);
    if (rsp_out && rsp_len_out) {
        memcpy(rsp_out, g_sdio_xfer + MWIFIEX_INTF_HDR, rlen);
        *rsp_len_out = rlen;
    }
    return res == 0 ? 0 : -1;
}

static int wlan_net_send(struct net_device *nd, const void *data, u32 len)
{
    u8 buf[1600] __aligned(4);
    u32 total, blocks, port;
    u8 wr0 = 0;
    (void)nd;

    if (!W.fw_ready || !W.connected || len > ETH_MTU + ETH_HDR_LEN) {
        return -1;
    }
    total = mwifiex_encap_txpd(buf, sizeof(buf), (const u8 *)data, len);
    if (!total) {
        return -1;
    }
    if (fn1_rd(W.reg->wr_bitmap_l, &wr0) != 0 || !wr0) {
        return -1;
    }
    port = W.ioport + (u32)__builtin_ctz(wr0);
    blocks = (total + SDIO_BLOCK_SZ - 1u) / SDIO_BLOCK_SZ;
    return sdio_cmd53_fn(SDIO_HOST_INDEX, 1u, 1, 1, port, buf, blocks,
                         SDIO_BLOCK_SZ);
}

static void wlan_rx_thread(void *arg)
{
    static u8 rxbuf[2048] __aligned(4);
    (void)arg;
    for (;;) {
        if (W.fw_ready && !g_sdio_cmd_busy) {
            u8 isr = 0, rd0 = 0;
            if (fn1_rd(W.reg->int_status, &isr) == 0 && (isr & BIT(0))) {
                if (fn1_rd(W.reg->rd_bitmap_l, &rd0) == 0 && rd0) {
                    u32 pnum = (u32)__builtin_ctz(rd0);
                    u8 l0 = 0, l1 = 0;
                    u32 rlen, blocks;
                    const u8 *eth = 0;
                    u32 eth_len = 0;

                    (void)fn1_rd((u32)W.reg->rd_len_p0_l + pnum * 2u, &l0);
                    (void)fn1_rd((u32)W.reg->rd_len_p0_l + pnum * 2u + 1u, &l1);
                    rlen = (u32)l0 | ((u32)l1 << 8);
                    if (rlen >= 24u && rlen <= sizeof(rxbuf)) {
                        blocks = (rlen + SDIO_BLOCK_SZ - 1u) / SDIO_BLOCK_SZ;
                        if (sdio_cmd53_fn(SDIO_HOST_INDEX, 1u, 0, 1,
                                          W.ioport + pnum, rxbuf, blocks,
                                          SDIO_BLOCK_SZ) == 0 &&
                            mwifiex_decap_rxpd(rxbuf, blocks * SDIO_BLOCK_SZ,
                                               &eth, &eth_len) == 0) {
                            net_rx(&W.nd, eth, eth_len);
                        }
                    }
                }
                (void)fn1_wr(W.reg->int_status, (u8)~isr);
            }
        }
        msleep(10);
    }
}

int wlan_scan(struct wlan_bss *out, int max_out)
{
    u32 txlen, rlen = 0;
    static u8 scan_rsp[2048];
    if (!W.fw_ready) {
        return -1;
    }
    memset(g_sdio_xfer, 0, sizeof(g_sdio_xfer));
    txlen = mwifiex_build_scan_cmd(g_sdio_xfer, ++W.cmd_seq, 0);
    if (send_host_cmd(g_sdio_xfer, txlen, scan_rsp, &rlen) != 0) {
        return -1;
    }
    W.scan_count = mwifiex_parse_scan_rsp(scan_rsp + MWIFIEX_INTF_HDR, rlen,
                                          W.scan_list, WLAN_MAX_BSS);
    if (out && max_out > 0) {
        int n = W.scan_count < max_out ? W.scan_count : max_out;
        memcpy(out, W.scan_list, (size_t)n * sizeof(struct wlan_bss));
        return n;
    }
    return W.scan_count;
}

int wlan_connect(const char *ssid, const char *passphrase)
{
    int i, found = -1;
    u32 txlen, rlen = 0;
    u16 res;

    if (!W.fw_ready || !ssid || !ssid[0]) {
        return -1;
    }
    if (W.scan_count == 0) {
        (void)wlan_scan(0, 0);
    }
    for (i = 0; i < W.scan_count; i++) {
        if (!strcmp(W.scan_list[i].ssid, ssid)) {
            found = i;
            break;
        }
    }
    if (found < 0) {
        pr_warn("wlan: SSID '%s' not seen in scan\n", ssid);
        return -1;
    }
    if (passphrase && passphrase[0]) {
        memset(g_sdio_xfer, 0, sizeof(g_sdio_xfer));
        txlen = mwifiex_build_pmk_cmd(g_sdio_xfer, ++W.cmd_seq, ssid, passphrase);
        (void)send_host_cmd(g_sdio_xfer, txlen, g_sdio_xfer, &rlen);
    }
    memset(g_sdio_xfer, 0, sizeof(g_sdio_xfer));
    txlen = mwifiex_build_assoc_cmd(g_sdio_xfer, ++W.cmd_seq, &W.scan_list[found]);
    if (send_host_cmd(g_sdio_xfer, txlen, g_sdio_xfer, &rlen) != 0) {
        return -1;
    }
    res = get_le16(g_sdio_xfer + MWIFIEX_INTF_HDR + 6u);
    if (res != 0) {
        pr_warn("wlan: association rejected (result=%u)\n", res);
        return -1;
    }
    W.connected = 1;
    strlcpy(W.ssid, ssid, sizeof(W.ssid));
    pr_info("wlan: associated to '%s' (ch %u, %d dBm)\n", W.ssid,
            W.scan_list[found].channel, W.scan_list[found].rssi);
    dhcp_start(&W.nd);
    return 0;
}

int wlan_disconnect(void)
{
    u8 body[8];
    if (!W.fw_ready || !W.connected) {
        return -1;
    }
    memset(body, 0, sizeof(body));
    body[6] = 3u; /* reason_code = 3 (deauth leaving) */
    (void)cmd_simple(CMD_802_11_DEAUTHENTICATE, body, sizeof(body), 0, 0);
    W.connected = 0;
    W.ssid[0] = 0;
    return 0;
}

static void try_auto_connect(void)
{
    char cfg[160], ssid[33], pass[65];
    u32 len = 0;
    const struct srt_bootinfo *bi = bootinfo();
    const char *p;

    if (bi && bi->wifi_cfg_phys && bi->wifi_cfg_size &&
        bi->wifi_cfg_size < sizeof(cfg)) {
        memcpy(cfg, (const void *)(uptr)bi->wifi_cfg_phys, bi->wifi_cfg_size);
        len = bi->wifi_cfg_size;
    } else if (vfs_read_file("/srtos/wifi.cfg", cfg, sizeof(cfg) - 1, &len) != 0 || !len) {
        return;
    }
    cfg[len] = 0;
    ssid[0] = 0;
    pass[0] = 0;
    p = cfg;
    while (*p) {
        char line[96];
        u32 n = 0;
        while (p[n] && p[n] != '\n' && p[n] != '\r' && n + 1 < sizeof(line)) {
            line[n] = p[n];
            n++;
        }
        line[n] = 0;
        if (!strncmp(line, "ssid=", 5)) strlcpy(ssid, line + 5, sizeof(ssid));
        if (!strncmp(line, "pass=", 5)) strlcpy(pass, line + 5, sizeof(pass));
        p += n;
        while (*p == '\r' || *p == '\n') p++;
    }
    if (ssid[0]) {
        pr_info("wlan: auto-connecting from /srtos/wifi.cfg (%s)\n", ssid);
        (void)wlan_scan(0, 0);
        (void)wlan_connect(ssid, pass);
    }
}

static void probe_sdio_chip_id(void)
{
    u8 c0 = 0, c1 = 0, c2 = 0, cis[128];
    u32 cis_ptr = 0, i;

    /* CCCR 0x09..0x0B holds the 24-bit Common CIS Pointer in function 0 space. */
    if (sdio_readb(SDIO_HOST_INDEX, 0u, 0x09u, &c0) == 0 &&
        sdio_readb(SDIO_HOST_INDEX, 0u, 0x0Au, &c1) == 0 &&
        sdio_readb(SDIO_HOST_INDEX, 0u, 0x0Bu, &c2) == 0) {
        cis_ptr = (u32)c0 | ((u32)c1 << 8) | ((u32)c2 << 16);
    }
    if (cis_ptr >= 0x1000u && cis_ptr < 0x1F000u) {
        for (i = 0; i < sizeof(cis); i++) {
            if (sdio_readb(SDIO_HOST_INDEX, 0u, cis_ptr + i, &cis[i]) != 0) {
                break;
            }
        }
        if (i >= 6u && mwifiex_parse_cis_manfid(cis, i, &W.sdio_vid,
                                                &W.sdio_pid) == 0) {
            pr_info("wlan: SDIO CIS VID=0x%04x PID=0x%04x (%s)\n",
                    W.sdio_vid, W.sdio_pid,
                    W.sdio_pid == 0x912Du ? "Marvell 88W8897"
                                          : "Marvell 88W8797");
        }
    }

    if (W.sdio_pid == 0x912Du) {
        W.is_8897 = 1;
        W.reg = &reg_sd8897;
    } else {
        /* Surface 2 factory mrvlsd8797.inf confirms SD\VID_02DF&PID_9129
         * (Marvell Avastar 88W8797), using the reg_sd87xx SDIO map. */
        W.is_8897 = 0;
        W.reg = &reg_sd87xx;
    }
}

int wlan_init(void)
{
    u32 resp[4], rlen = 0, ocr = 0, want_ocr;
    u8 v = 0, hw_rsp[128];
    int tries, fn_ready = 0;

    memset(&W, 0, sizeof(W));
    W.reg = &reg_sd87xx;
    set_wlan_err("probing sdmmc");
    pr_info("wlan: probing %s on sdmmc%d (SDIO)\n", PLATFORM_WIFI_NAME,
            SDIO_HOST_INDEX);

    /* Always reset bus to 400 kHz / 1-bit & SDIO soft-reset so RELOAD FW works cleanly */
    (void)sdio_set_bus_width(SDIO_HOST_INDEX, 1);
    (void)sdio_set_clock(SDIO_HOST_INDEX, 400000u);
    (void)sdio_writeb(SDIO_HOST_INDEX, 0u, 0x06u, 0x08u);
    mdelay(15);

    if (sdio_cmd(SDIO_HOST_INDEX, 5, 0, 0, resp) != 0) {
        (void)sdio_cmd(SDIO_HOST_INDEX, 0, 0, 0, 0);
        mdelay(10);
        if (sdio_cmd(SDIO_HOST_INDEX, 5, 0, 0, resp) != 0) {
            set_wlan_err("SDIO CMD5(0) no response");
            pr_warn("wlan: SDIO CMD5(0) failed on sdmmc%d\n", SDIO_HOST_INDEX);
            return -1;
        }
    }
    ocr = resp[0];
    pr_info("wlan: SDIO CMD5(0) ocr=0x%08x\n", ocr);
    want_ocr = (ocr & 0x00FF8000u) ? (ocr & 0x00FF8000u) : 0x00300000u;

    for (tries = 0; tries < 40; tries++) {
        if (sdio_cmd(SDIO_HOST_INDEX, 5, want_ocr, 0, resp) == 0 &&
            (resp[0] & 0x80000000u)) {
            break;
        }
        mdelay(10);
    }
    if (!(resp[0] & 0x80000000u)) {
        set_wlan_err("SDIO OCR not ready");
        pr_warn("wlan: SDIO card OCR ready timeout (resp=0x%08x)\n", resp[0]);
        return -1;
    }

    W.present = 1;
    if (sdio_cmd(SDIO_HOST_INDEX, 3, 0, 0, resp) != 0) {
        set_wlan_err("SDIO CMD3 RCA failed");
        pr_warn("wlan: SDIO CMD3 failed\n");
        return -1;
    }
    W.rca = (u16)(resp[0] >> 16);
    if (sdio_cmd(SDIO_HOST_INDEX, 7, (u32)W.rca << 16, 0, resp) != 0) {
        set_wlan_err("SDIO CMD7 select failed");
        pr_warn("wlan: SDIO CMD7 failed (rca=0x%04x)\n", W.rca);
        return -1;
    }

    (void)sdio_readb(SDIO_HOST_INDEX, 0u, 0x00u, &W.cccr_rev);
    probe_sdio_chip_id();

    /* Enable SDIO Function 1 and wait for IO_RDY (CCCR 0x03 bit 1). */
    (void)sdio_writeb(SDIO_HOST_INDEX, 0u, 0x02u, 0x02u);
    for (tries = 0; tries < 50; tries++) {
        if (sdio_readb(SDIO_HOST_INDEX, 0u, 0x03u, &v) == 0 && (v & 0x02u)) {
            fn_ready = 1;
            break;
        }
        mdelay(10);
    }
    if (!fn_ready) {
        set_wlan_err("SDIO Fn1 IOR timeout");
        pr_warn("wlan: SDIO Fn1 I/O ready timeout\n");
        return -1;
    }
    if (sdio_readb(SDIO_HOST_INDEX, 0u, 0x07u, &v) == 0) {
        (void)sdio_writeb(SDIO_HOST_INDEX, 0u, 0x07u, (u8)((v & ~3u) | 2u));
        (void)sdio_set_bus_width(SDIO_HOST_INDEX, 4);
    }
    (void)sdio_writeb(SDIO_HOST_INDEX, 0u, 0x110u, (u8)(SDIO_BLOCK_SZ & 0xFFu));
    (void)sdio_writeb(SDIO_HOST_INDEX, 0u, 0x111u, (u8)(SDIO_BLOCK_SZ >> 8));
    (void)sdio_set_clock(SDIO_HOST_INDEX, 25000000u);

    if (init_sdio_ioport() != 0) {
        set_wlan_err("SDIO ioport init failed");
        pr_warn("wlan: init_sdio_ioport failed\n");
        return -1;
    }
    if (prog_firmware_w_helper() != 0) {
        return -1;
    }

    (void)cmd_simple(CMD_FUNC_INIT, 0, 0, 0, 0);
    if (cmd_simple(CMD_GET_HW_SPEC, hw_rsp, 48u, hw_rsp, &rlen) == 0 &&
        rlen >= 22u) {
        memcpy(W.mac, hw_rsp + MWIFIEX_CMD_HDR + 8u, 6);
    } else {
        W.mac[0] = 0x02; W.mac[1] = 0x53; W.mac[2] = 0x52;
        W.mac[3] = 0x54; W.mac[4] = 0x11; W.mac[5] = 0x04;
    }
    {
        u32 action = MAC_ACT_RX_ON | MAC_ACT_TX_ON | MAC_ACT_ETHERNETII |
                     MAC_ACT_ALL_MULTICAST;
        (void)cmd_simple(CMD_MAC_CONTROL, &action, 4u, 0, 0);
    }
    (void)fn1_wr(W.reg->int_mask, 0xFFu);
    W.fw_ready = 1;
    set_wlan_err("ok");

    strlcpy(W.nd.name, "wlan0", sizeof(W.nd.name));
    memcpy(W.nd.mac, W.mac, 6);
    W.nd.mtu = ETH_MTU;
    W.nd.send = wlan_net_send;
    net_register_device(&W.nd);
    W.nd_registered = 1;

    thread_create("wlan0", wlan_rx_thread, 0, 8192);
    pr_info("wlan: wlan0 ready (%02x:%02x:%02x:%02x:%02x:%02x)\n",
            W.mac[0], W.mac[1], W.mac[2], W.mac[3], W.mac[4], W.mac[5]);
    try_auto_connect();
    return 0;
}

int wlan_reload(void)       { return wlan_init(); }
int wlan_is_ready(void)     { return W.fw_ready; }
int wlan_is_connected(void) { return W.connected; }
const char *wlan_connected_ssid(void) { return W.ssid; }
int wlan_bss_count(void)    { return W.scan_count; }
const struct wlan_bss *wlan_get_bss(int idx)
{
    return (idx >= 0 && idx < W.scan_count) ? &W.scan_list[idx] : 0;
}

void wlan_dump(void)
{
    printk("wlan: %s (sdmmc%d) card=%s id=%04x:%04x rca=0x%04x fw=%s conn=%s",
           PLATFORM_WIFI_NAME, SDIO_HOST_INDEX,
           W.present ? "present" : "absent", W.sdio_vid, W.sdio_pid,
           W.rca, W.fw_ready ? "active" : "not-loaded",
           W.connected ? W.ssid : "disconnected");
    if (W.nd_registered) {
        printk(" mac=%02x:%02x:%02x:%02x:%02x:%02x",
               W.mac[0], W.mac[1], W.mac[2], W.mac[3], W.mac[4], W.mac[5]);
    }
    printk("\n");
}
#endif /* !SRTOS_HOST */
