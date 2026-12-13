/*
 * SurfaceRT_OS - Marvell Avastar SDIO Wi-Fi driver API & mwifiex wire codecs
 */
#ifndef SRTOS_WLAN_H
#define SRTOS_WLAN_H

#include <srtos/types.h>

#define WLAN_MAX_BSS        16
#define WLAN_SEC_OPEN       0
#define WLAN_SEC_WEP        1
#define WLAN_SEC_WPA2_PSK   2

struct wlan_bss {
    u8   bssid[6];
    char ssid[33];
    s8   rssi;
    u8   channel;
    u16  cap_info;
    u8   security;
    u8   rsn_ie[64];
    u8   rsn_len;
};

int  wlan_init(void);
int  wlan_reload(void);
int  wlan_scan(struct wlan_bss *out, int max_out);
int  wlan_connect(const char *ssid, const char *passphrase);
int  wlan_disconnect(void);
void wlan_dump(void);

int  wlan_is_ready(void);
int  wlan_is_connected(void);
const char *wlan_connected_ssid(void);
const char *wlan_last_error(void);
int  wlan_bss_count(void);
const struct wlan_bss *wlan_get_bss(int idx);

/* Host-testable mwifiex SDIO + HostCmd helpers (shared with tests/test_main.c) */
u32  mwifiex_build_cmd_hdr(u8 *buf, u16 cmd, u16 seq, u16 total_len);
u32  mwifiex_build_scan_cmd(u8 *buf, u16 seq, const char *ssid);
u32  mwifiex_build_pmk_cmd(u8 *buf, u16 seq, const char *ssid, const char *pass);
u32  mwifiex_build_assoc_cmd(u8 *buf, u16 seq, const struct wlan_bss *bss);
int  mwifiex_parse_scan_rsp(const u8 *rsp, u32 rsp_len, struct wlan_bss *out,
                            int max_out);
u32  mwifiex_encap_txpd(u8 *out, u32 out_max, const u8 *eth, u32 eth_len);
int  mwifiex_decap_rxpd(const u8 *in, u32 in_len, const u8 **eth_out,
                        u32 *eth_len_out);
int  mwifiex_parse_cis_manfid(const u8 *cis, u32 cis_len, u16 *vid_out,
                              u16 *pid_out);

#endif
