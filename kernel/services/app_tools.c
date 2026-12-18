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

static int g_tab; /* 0=NET, 1=I2C, 2=HW, 3=PLUGINS */
static char g_ping_result[96] = "Tap a Ping button to measure RTT";
static int g_selftest_fails = -1;

static const char *s2_i2c_name(int bus, u8 addr)
{
    if (bus == 4 && addr == 0x58) return "TPS65913";
    if (bus == 4 && addr == 0x48) return "TPS65090";
    if (bus == 2 && addr == 0x4C) return "NCT1008";
    if (bus == 1 && addr == 0x4B) return "mXT1664S";
    if (bus == 0 && addr == 0x09) return "Cover";
    return 0;
}

static void tools_draw_tabs(void)
{
    static const char *labels[4] = { "1. NETWORK", "2. I2C SCAN", "3. HARDWARE", "4. PLUGINS" };
    int i;
    for (i = 0; i < 4; i++) {
        u32 tx = 32u + (u32)i * 196u;
        fb_draw_box(tx, 80, 184, 40,
                    g_tab == i ? 0x0060E0FF : 0x00263A50,
                    g_tab == i ? 0x001A3B5C : 0x00101A26);
        fb_draw_text(tx + 18, 92, labels[i], 0x00FFFFFF, 0, 2);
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

        y += 72;
        fb_draw_text(32, y, g_ping_result, 0x0080E0FF, 0, 2);
    } else if (g_tab == 1) {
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
    } else if (g_tab == 2) {
        int bc = 0, cc = 0, tok = (thermal_read_mc(&bc, &cc) == 0);
        size_t hu = 0, hp = 0, ht = 0;
        heap_stats(&hu, &hp, &ht);

        snprintf(line, sizeof(line), "SoC / Chip : %s (chip_id 0x%02x) | %d x %s",
                 SRTOS_SOC_NAME, tegra_chip_id(), PLATFORM_CPU_CORES, PLATFORM_CPU_NAME);
        fb_draw_text(32, y, line, 0x00FFFFFF, 0, 2); y += 32;

        snprintf(line, sizeof(line), "Memory     : %u MiB free | Heap %u/%u KiB (peak %u)",
                 pmm_free_page_count() * 4u / 1024u, (u32)(hu / 1024u),
                 (u32)(ht / 1024u), (u32)(hp / 1024u));
        fb_draw_text(32, y, line, 0x00D0E4F8, 0, 2); y += 32;

        snprintf(line, sizeof(line), "Thermal    : %s (Board %d C | CPU Die %d C) | RTC %u s",
                 tok ? "NCT1008 OK" : "standby", bc, cc, tegra_rtc_read());
        fb_draw_text(32, y, line, 0x0080F0C0, 0, 2); y += 32;

        snprintf(line, sizeof(line), "USB        : %s", usb_status_str());
        fb_draw_text(32, y, line, 0x0080E0FF, 0, 2); y += 32;

        snprintf(line, sizeof(line), "Touch      : %s", touch_status_str());
        fb_draw_text(32, y, line, 0x0080E0FF, 0, 2); y += 32;

        {
            u32 pus = 0, pcnt = 0;
            int bb = 0;
            fb_gfx_stats(&pus, &pcnt, &bb);
            snprintf(line, sizeof(line), "Graphics   : %s (blit %u us, %u frames)",
                     dc_gfx_status_str(), pus, pcnt);
            fb_draw_text(32, y, line, 0x0060F0B0, 0, 2); y += 32;
        }

        snprintf(line, sizeof(line), "Storage    : %d block dev(s) | GR2D@0x%08x | AHUB@0x%08x",
                 block_count(), TEGRA_GR2D_BASE, TEGRA_AHUB_BASE);
        fb_draw_text(32, y, line, 0x00D0E4F8, 0, 2); y += 44;

        fb_draw_box(32, y, 260, 48, 0x002ECC71, 0x00103020);
        fb_draw_text(52, y + 16, "RUN CORE SELFTEST", 0x00FFFFFF, 0, 2);
        if (g_selftest_fails >= 0) {
            snprintf(line, sizeof(line), "Result: %s (%d failure(s))",
                     g_selftest_fails == 0 ? "ALL PASS" : "FAIL", g_selftest_fails);
            fb_draw_text(312, y + 16, line,
                         g_selftest_fails == 0 ? 0x0050F090 : 0x00FF6060, 0, 2);
        }
    } else {
        int i;
        snprintf(line, sizeof(line), "Modular App Registry: %d apps | Module ABI v%d | Loaded .SVC: %d",
                 app_count(), SRT_MODULE_ABI, svc_module_count());
        fb_draw_text(32, y, line, 0x0060E0FF, 0, 2); y += 38;

        for (i = 0; i < app_count() && i < 10; i++) {
            const struct srt_app *a = app_at(i);
            snprintf(line, sizeof(line), "  [%d] %-10s  %s  (%s)",
                     i + 1, a->id, a->title, a->subtitle ? a->subtitle : "");
            fb_draw_text(32, y, line, 0x00D0E4F8, 0, 2);
            y += 28;
        }
        y += 14;
        for (i = 0; i < svc_module_count(); i++) {
            struct srt_module *m = svc_module_at(i);
            snprintf(line, sizeof(line), "  .SVC: %-16s path=%s ABI=%u",
                     m->name, m->path, m->abi);
            fb_draw_text(32, y, line, 0x0080F0C0, 0, 2);
            y += 28;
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
        if (ui_hit_rect(x, y, 32u + (u32)i * 196u, 80, 184, 40)) {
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
    } else if (g_tab == 2 && ui_hit_rect(x, y, 32, 340, 260, 56)) {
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
    .title = "Eng & Network Toolbox",
    .subtitle = "Ping, I2C Scan, HW & Plugins",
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
