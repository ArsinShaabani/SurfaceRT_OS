/*
 * SurfaceRT_OS - Portable Engineering & Network Toolbox (Modular App)
 *
 * Tabs:
 *   0: Network & Ping (wlan0/usb0/lo0 stats + One-Tap ICMP Ping)
 *   1: I2C Bus Scanner (all 5 Tegra 4 buses + Surface 2 chip decoder)
 *   2: Hardware & Thermal Diagnostics (Chip ID, PMM/Heap, USB/Touch/SelfTest)
 *   3: Modular Services & .SVC Plugins Inspector
 */
#include <srtos/app.h>
#include <srtos/kernel.h>
#include <srtos/fb.h>
#include <srtos/input.h>
#include <srtos/i2c.h>
#include <srtos/mm.h>
#include <srtos/net.h>
#include <srtos/wlan.h>
#include <srtos/svc.h>
#include <srtos/block.h>
#include <srtos/clock.h>
#include <srtos/string.h>
#include <srtos/soc.h>

int selftest_run_all(int verbose);
int thermal_read_mc(int *board_c, int *cpu_c);
u32 tegra_chip_id(void);
u32 tegra_rtc_read(void);
const char *usb_status_str(void);
const char *touch_status_str(void);
u32 wol_build_magic_packet(const u8 mac[6], u8 out[102]);

static int g_tab; /* 0=NET/LAN/WOL, 1=WIFI ANALYZER, 2=I2C SCAN, 3=HW/ROMDROP */
static char g_ping_result[112] = "Tap Ping, LAN Sweep, or Wake-on-LAN Magic Packet";
static char g_lan_hosts[160] = "Tap [LAN SCAN] to discover active hosts (.1 .. .12)";
static int g_selftest_fails = -1;

static const char *s2_i2c_name(int bus, u8 addr)
{
    if (bus == 4 && addr == 0x58) return "TPS65913";
    if (bus == 4 && addr == 0x48) return "TPS65090";
    if (bus == 2 && addr == 0x4C) return "NCT1008";
    if (bus == 1 && addr == 0x4B) return "mXT1664S";
    if (bus == 0 && addr == 0x09) return "Cover";
    if (addr == 0x1A) return "WM8962";
    return 0;
}

static void tools_draw_tabs(void)
{
    static const char *labels[4] = { "1. NET / WOL", "2. WIFI RSSI", "3. I2C BUS", "4. HW / DROP" };
    int i;
    for (i = 0; i < 4; i++) {
        u32 tx = 32u + (u32)i * 212u;
        fb_draw_box(tx, 80, 200, 40,
                    g_tab == i ? 0x0060E0FF : 0x00263A50,
                    g_tab == i ? 0x001A3B5C : 0x00101A26);
        fb_draw_text(tx + 16, 92, labels[i], 0x00FFFFFF, 0, 2);
    }
}

static void tools_draw(void)
{
    char line[128], ip[16];
    u32 y = 140;

    ui_draw_app_chrome("Engineering & Network Toolbox",
                       "Real-time Surface 2 Hardware, I2C, Ping & Module Inspector",
                       0x001ABC9C,
                       "Tap tabs or use Vol-Up/Down | Windows Key / < HOME to return");
    tools_draw_tabs();

    if (g_tab == 0) {
        struct net_device *nd;
        const char *ifnames[3] = { "wlan0", "usb0", "lo0" };
        int i;
        for (i = 0; i < 3; i++) {
            nd = net_get(ifnames[i]);
            if (nd) {
                ip_to_str(nd->ip, ip);
                snprintf(line, sizeof(line), "%-6s UP   IP=%-15s MAC=%02x:%02x:%02x:%02x:%02x:%02x",
                         nd->name, ip, nd->mac[0], nd->mac[1], nd->mac[2],
                         nd->mac[3], nd->mac[4], nd->mac[5]);
                fb_draw_text(32, y, line, 0x0060F0B0, 0, 2);
            } else {
                snprintf(line, sizeof(line), "%-6s DOWN (%s)", ifnames[i],
                         i == 0 ? wlan_last_error() : "not attached");
                fb_draw_text(32, y, line, 0x00B0A080, 0, 2);
            }
            y += 34;
        }
        y += 16;
        fb_draw_box(32, y, 220, 48, 0x001ABC9C, 0x00102A28);
        fb_draw_text(48, y + 16, "PING 127.0.0.1", 0x00FFFFFF, 0, 2);

        fb_draw_box(268, y, 220, 48, 0x003498DB, 0x00102438);
        fb_draw_text(284, y + 16, "PING GATEWAY", 0x00FFFFFF, 0, 2);

        fb_draw_box(504, y, 220, 48, 0x009B59B6, 0x00201430);
        fb_draw_text(520, y + 16, "PING 1.1.1.1", 0x00FFFFFF, 0, 2);

        fb_draw_box(740, y, 210, 48, 0x00F59E0B, 0x002A2010);
        fb_draw_text(764, y + 16, "SCAN LAN", 0x00FFFFFF, 0, 2);

        fb_draw_box(966, y, 240, 48, 0x00EC4899, 0x002E1226);
        fb_draw_text(984, y + 16, "WAKE-ON-LAN", 0x00FFFFFF, 0, 2);

        y += 72;
        fb_draw_text(32, y, g_ping_result, 0x0080E0FF, 0, 2);
        y += 38;
        fb_draw_text(32, y, g_lan_hosts, 0x0060F0B0, 0, 2);
    } else if (g_tab == 1) {
        /* Wi-Fi Signal & Channel Analyzer */
        int bcnt = wlan_bss_count();
        fb_draw_box(32, y, 260, 44, 0x0010B981, 0x00102D22);
        fb_draw_text(48, y + 14, "RESCAN WI-FI RF", 0x00FFFFFF, 0, 2);
        snprintf(line, sizeof(line), "Wi-Fi APs visible: %d  |  Status: %s",
                 bcnt, wlan_is_ready() ? "Radio Active" : wlan_last_error());
        fb_draw_text(312, y + 14, line, 0x0093C5FD, 0, 2);
        y += 62;
        if (bcnt == 0) {
            fb_draw_text(32, y, "No APs scanned yet - tap [RESCAN WI-FI RF] when wlan0 is active.",
                         0x0094A3B8, 0, 2);
        } else {
            for (int i = 0; i < bcnt && i < 10; i++) {
                const struct wlan_bss *b = wlan_get_bss(i);
                if (!b) continue;
                int pct = (b->rssi + 100) * 2;
                if (pct < 5) pct = 5;
                if (pct > 100) pct = 100;
                snprintf(line, sizeof(line), "CH %-2u  %-22s  %4d dBm  %s",
                         b->channel, b->ssid[0] ? b->ssid : "<hidden>", b->rssi,
                         b->security == WLAN_SEC_OPEN ? "OPEN" : "WPA2");
                fb_draw_text(32, y, line, 0x00E2E8F0, 0, 2);
                fb_draw_bar(660, y, 240, 18, pct,
                            pct > 60 ? 0x0022C55E : (pct > 30 ? 0x00F59E0B : 0x00EF4444),
                            0x000F172A);
                y += 34;
            }
        }
    } else if (g_tab == 2) {
        int bus;
        for (bus = 0; bus < 5; bus++) {
            int addr, found = 0, pos = 0;
            pos += snprintf(line + pos, sizeof(line) - (size_t)pos, "I2C-%d: ", bus);
            for (addr = 0x03; addr <= 0x77; addr++) {
                if (i2c_probe(bus, (u8)addr) == 0) {
                    const char *cname = s2_i2c_name(bus, (u8)addr);
                    if (cname) {
                        pos += snprintf(line + pos, sizeof(line) - (size_t)pos,
                                        "0x%02x(%s) ", addr, cname);
                    } else {
                        pos += snprintf(line + pos, sizeof(line) - (size_t)pos,
                                        "0x%02x ", addr);
                    }
                    found++;
                }
            }
            if (!found) {
                snprintf(line + pos, sizeof(line) - (size_t)pos, "(no ACKs)");
            }
            fb_draw_text(32, y, line, found ? 0x0070F0B0 : 0x0090A0B0, 0, 2);
            y += 38;
        }
    } else {
        int bc = 0, cc = 0, tok = (thermal_read_mc(&bc, &cc) == 0);
        size_t hu = 0, hp = 0, ht = 0;
        char smp[96], rdrop[96];
        heap_stats(&hu, &hp, &ht);
        tegra_smp_status_str(smp, sizeof(smp));
        romdrop_status_str(rdrop, sizeof(rdrop));

        snprintf(line, sizeof(line), "SoC / SMP  : %s (id 0x%02x) | %s",
                 SRTOS_SOC_NAME, tegra_chip_id(), smp);
        fb_draw_text(32, y, line, 0x00FFFFFF, 0, 2); y += 32;

        snprintf(line, sizeof(line), "ROM Drop   : %s", rdrop);
        fb_draw_text(32, y, line, 0x00FBBF24, 0, 2); y += 32;

        snprintf(line, sizeof(line), "Memory     : %u MiB free | Heap %u/%u KiB (peak %u)",
                 pmm_free_page_count() * 4u / 1024u, (u32)(hu / 1024u),
                 (u32)(ht / 1024u), (u32)(hp / 1024u));
        fb_draw_text(32, y, line, 0x00D0E4F8, 0, 2); y += 32;

        snprintf(line, sizeof(line), "Thermal    : %s (Board %d C | CPU Die %d C) | RTC %u s",
                 tok ? "NCT1008 OK" : "standby", bc, cc, tegra_rtc_read());
        fb_draw_text(32, y, line, 0x0080F0C0, 0, 2); y += 32;

        snprintf(line, sizeof(line), "USB / HID  : %s | Touch: %s", usb_status_str(), touch_status_str());
        fb_draw_text(32, y, line, 0x0080E0FF, 0, 2); y += 32;

        {
            u32 pus = 0, pcnt = 0;
            int bb = 0;
            fb_gfx_stats(&pus, &pcnt, &bb);
            snprintf(line, sizeof(line), "Graphics   : %s (blit %u us, %u frames)",
                     dc_gfx_status_str(), pus, pcnt);
            fb_draw_text(32, y, line, 0x0060F0B0, 0, 2); y += 32;
        }

        snprintf(line, sizeof(line), "Modules    : %d apps | Module ABI v%d | .SVC: %d | Blocks: %d",
                 app_count(), SRT_MODULE_ABI, svc_module_count(), block_count());
        fb_draw_text(32, y, line, 0x00D0E4F8, 0, 2); y += 44;

        fb_draw_box(32, y, 260, 48, 0x002ECC71, 0x00103020);
        fb_draw_text(52, y + 16, "RUN CORE SELFTEST", 0x00FFFFFF, 0, 2);
        if (g_selftest_fails >= 0) {
            snprintf(line, sizeof(line), "Result: %s (%d failure(s))",
                     g_selftest_fails == 0 ? "ALL PASS" : "FAIL", g_selftest_fails);
            fb_draw_text(312, y + 16, line,
                         g_selftest_fails == 0 ? 0x0050F090 : 0x00FF6060, 0, 2);
        }
    }
}

static void tools_touch(u16 x, u16 y, int pressed, u8 gesture)
{
    int i;
    if (gesture == TOUCH_GESTURE_EDGE_BACK ||
        (!pressed && ui_hit_rect(x, y, 12, 12, 112, 40))) {
        app_return_home();
        return;
    }
    if (pressed) {
        return;
    }
    for (i = 0; i < 4; i++) {
        if (ui_hit_rect(x, y, 32u + (u32)i * 212u, 80, 200, 40)) {
            g_tab = i;
            app_request_redraw();
            return;
        }
    }
    if (g_tab == 0 && y >= 250 && y <= 315) {
        u32 target = 0;
        const char *tname = "";
        if (ui_hit_rect(x, y, 32, 258, 220, 48)) {
            target = NET_IPV4_ADDR(127, 0, 0, 1); tname = "127.0.0.1";
        } else if (ui_hit_rect(x, y, 268, 258, 220, 48)) {
            struct net_device *nd = net_default_dev();
            target = (nd && nd->gateway) ? nd->gateway : NET_IPV4_ADDR(192, 168, 1, 1);
            tname = "gateway";
        } else if (ui_hit_rect(x, y, 504, 258, 220, 48)) {
            target = NET_IPV4_ADDR(1, 1, 1, 1); tname = "1.1.1.1";
        } else if (ui_hit_rect(x, y, 740, 258, 210, 48)) {
            struct net_device *nd = net_default_dev();
            u32 base = (nd && nd->ip) ? (nd->ip & 0xFFFFFF00u) : NET_IPV4_ADDR(192, 168, 1, 0);
            int pos = snprintf(g_lan_hosts, sizeof(g_lan_hosts), "Live LAN hosts: ");
            int found = 0;
            for (u32 h = 1; h <= 12; h++) {
                if (icmp_ping(base | h, 90) >= 0) {
                    pos += snprintf(g_lan_hosts + pos, sizeof(g_lan_hosts) - (size_t)pos,
                                    ".%u ", h);
                    found++;
                }
            }
            if (!found) strlcpy(g_lan_hosts, "LAN scan: no hosts responded (.1..12)", sizeof(g_lan_hosts));
            app_request_redraw();
            return;
        } else if (ui_hit_rect(x, y, 966, 258, 240, 48)) {
            u8 bmac[6] = { 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF };
            u8 pkt[102];
            wol_build_magic_packet(bmac, pkt);
            (void)udp_send(0xFFFFFFFFu, 9u, 47781u, pkt, sizeof(pkt));
            snprintf(g_ping_result, sizeof(g_ping_result),
                     "Wake-on-LAN Magic Packet (102 B) broadcast to UDP :9 [OK]");
            app_request_redraw();
            return;
        }
        if (target) {
            int rtt = icmp_ping(target, 600);
            if (rtt >= 0) {
                snprintf(g_ping_result, sizeof(g_ping_result),
                         "ICMP reply from %s: time=%d ms [OK]", tname, rtt);
            } else {
                snprintf(g_ping_result, sizeof(g_ping_result),
                         "ICMP timeout from %s (network offline or unreachable)", tname);
            }
            app_request_redraw();
        }
    } else if (g_tab == 1 && ui_hit_rect(x, y, 32, 140, 260, 44)) {
        if (wlan_is_ready()) {
            (void)wlan_scan(0, 0);
        } else {
            (void)wlan_reload();
        }
        app_request_redraw();
    } else if (g_tab == 3 && ui_hit_rect(x, y, 32, 340, 260, 64)) {
        g_selftest_fails = selftest_run_all(0);
        app_request_redraw();
    }
}

static void tools_button(u8 hw_btn)
{
    if (hw_btn == HW_BTN_VOL_UP) { g_tab = (g_tab + 3) % 4; app_request_redraw(); }
    else if (hw_btn == HW_BTN_VOL_DOWN) { g_tab = (g_tab + 1) % 4; app_request_redraw(); }
    else if (hw_btn == HW_BTN_WINDOWS) { app_return_home(); }
}

static const struct srt_app g_app_tools = {
    .id = "tools",
    .title = "Net & IT Toolbox",
    .subtitle = "LAN Scan, WOL, Wi-Fi, ROMDrop",
    .badge = "TOOL",
    .accent = 0x001ABC9C,
    .on_draw = tools_draw,
    .on_touch = tools_touch,
    .on_button = tools_button,
};

void app_tools_register(void)
{
    app_register(&g_app_tools);
}
