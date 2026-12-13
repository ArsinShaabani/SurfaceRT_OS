/*
 * SurfaceRT_OS - On-Screen Hardware Control Center (button + shell driven)
 *
 * Designed so a Surface 2 (Tegra 4) tablet with no UART cable and no USB
 * keyboard can still inspect hardware, run diagnostics, adjust backlight,
 * launch the Wireless Display sink, switch dual-boot target, or reboot using
 * the physical Volume-Up / Volume-Down / Windows buttons.
 */
#include <srtos/kernel.h>
#include <srtos/fb.h>
#include <srtos/gpio.h>
#include <srtos/i2c.h>
#include <srtos/pmic.h>
#include <srtos/mm.h>
#include <srtos/net.h>
#include <srtos/wlan.h>
#include <srtos/block.h>
#include <srtos/clock.h>
#include <srtos/sched.h>
#include <srtos/svc.h>
#include <srtos/vfs.h>
#include <srtos/srdp.h>
#include <srtos/srdp_core.h>
#include <srtos/input.h>
#include <srtos/string.h>
#include <srtos/soc.h>

int thermal_read_mc(int *board_c, int *cpu_c);
u32 tegra_chip_id(void);
u32 tegra_rtc_read(void);
void disp_show_idle(void);
const char *usb_status_str(void);
const char *touch_status_str(void);

static volatile int g_menu_open;
static int g_sel;
static int g_view; /* 0=main, 1=dashboard, 2=diag, 3=power, 4=wifi */

#define MENU_ITEMS 8

static const char *menu_labels[MENU_ITEMS] = {
    "1. System & Hardware Dashboard",
    "2. Wi-Fi & Network Manager (wlan0 / usb0)",
    "3. Wireless Display Sink (SRDP/1)",
    "4. Run Hardware & Network Diagnostics",
    "5. Backlight Brightness",
    "6. Toggle Dual-Boot Next Target",
    "7. Exit to Framebuffer Console",
    "8. Reboot / Power Off",
};

void ui_menu_open(void)
{
    g_view = 0;
    g_menu_open = 1;
}

int ui_menu_is_open(void)
{
    return g_menu_open;
}

int selftest_run_all(int verbose)
{
    int fails = 0;
    u64 t0, t1;
    int rtt;

    if (verbose) {
        printk("selftest: running on-device checks...\n");
    }
    if (heap_selftest() != 0) {
        if (verbose) printk("  [FAIL] heap_selftest\n");
        fails++;
    } else if (verbose) {
        printk("  [OK]   heap allocator (alloc/coalesce/free)\n");
    }

    t0 = clock_uptime_us();
    msleep(20);
    t1 = clock_uptime_us();
    if (t1 <= t0) {
        if (verbose) printk("  [FAIL] clock/scheduler tick\n");
        fails++;
    } else if (verbose) {
        printk("  [OK]   timer + scheduler (20 ms sleep = %llu us)\n", t1 - t0);
    }

    rtt = icmp_ping(NET_IPV4_ADDR(127, 0, 0, 1), 200);
    if (rtt < 0) {
        if (verbose) printk("  [FAIL] loopback ICMP ping 127.0.0.1\n");
        fails++;
    } else if (verbose) {
        printk("  [OK]   loopback ICMP ping 127.0.0.1 (%d ms)\n", rtt);
    }

    {
        static const u8 rle[6] = { 16, 0, 0x33, 0x22, 0x11, 0xFF };
        u32 px[16];
        if (srdp_rle_decode(rle, sizeof(rle), px, 16) != 0 || px[0] != 0xFF112233u) {
            if (verbose) printk("  [FAIL] SRDP RLE decoder\n");
            fails++;
        } else if (verbose) {
            printk("  [OK]   SRDP RLE decoder\n");
        }
    }

    if (verbose) {
        printk("selftest: %s (%d failure(s))\n", fails ? "FAILED" : "PASSED", fails);
    }
    return fails;
}

static void draw_header(const char *subtitle)
{
    char top[96];
    fb_clear(0x000B111A);
    fb_fill_rect(0, 0, fb_width(), 64, 0x00122238);
    fb_fill_rect(0, 64, fb_width(), 3, 0x003498DB);
    fb_draw_text(28, 14, "SurfaceRT_OS Control Center", 0x0060E0FF, 0, 3);
    snprintf(top, sizeof(top), "%s | %s | %s",
             SRTOS_BOARD_NAME, SRTOS_SOC_NAME, subtitle);
    fb_draw_text(28, 44, top, 0x00B8CCE0, 0, 1);
}

static void draw_footer(const char *hint)
{
    u32 y = fb_height() > 40 ? fb_height() - 32 : 0;
    fb_fill_rect(0, y, fb_width(), 32, 0x00122238);
    fb_draw_text(20, y + 10, hint, 0x0090B0C8, 0, 1);
}

static void draw_main_menu(void)
{
    int i;
    char boot_target[16] = "srtos";
    u32 len = 0;

    if (vfs_read_file("/srtos/default", boot_target, sizeof(boot_target) - 1,
                      &len) == 0) {
        boot_target[len] = 0;
    }

    draw_header("Main Menu");
    for (i = 0; i < MENU_ITEMS; i++) {
        u32 y = 96u + (u32)i * 54u;
        u32 fill = (i == g_sel) ? 0x001A3B5C : 0x00101A26;
        u32 border = (i == g_sel) ? 0x0058B8FF : 0x0024384E;
        u32 fg = (i == g_sel) ? 0x00FFFFFF : 0x00B0C4D8;
        char label[96];

        if (i == 1) {
            snprintf(label, sizeof(label), "%s  [%s]", menu_labels[i],
                     wlan_is_connected() ? wlan_connected_ssid()
                     : (wlan_is_ready() ? "ready" : "offline"));
        } else if (i == 4) {
            snprintf(label, sizeof(label), "%s  [%d%%]", menu_labels[i],
                     fb_get_backlight());
        } else if (i == 5) {
            snprintf(label, sizeof(label), "%s  [current: %s]", menu_labels[i],
                     boot_target);
        } else {
            strlcpy(label, menu_labels[i], sizeof(label));
        }

        fb_draw_box(32, y, fb_width() > 64 ? fb_width() - 64 : fb_width(), 44,
                    border, fill);
        fb_draw_text(52, y + 14, label, fg, 0, 2);
    }
    draw_footer("Buttons: Vol-Up/Down = Move | Windows Key = Select | Shell: 'menu'");
}

static void draw_dashboard(void)
{
    char line[128], ip[16];
    int bc = 0, cc = 0, temp_ok;
    size_t h_used = 0, h_peak = 0, h_tot = 0;
    struct net_device *nd = net_default_dev();
    u32 y = 88;

    draw_header("System & Hardware Dashboard");
    heap_stats(&h_used, &h_peak, &h_tot);
    temp_ok = (thermal_read_mc(&bc, &cc) == 0);

    snprintf(line, sizeof(line), "Board     : %s  (%s, chip_id 0x%02x)",
             SRTOS_BOARD_NAME, SRTOS_SOC_NAME, tegra_chip_id());
    fb_draw_text(32, y, line, 0x00FFFFFF, 0, 2); y += 28;

    snprintf(line, sizeof(line), "CPU/Timer : %d x %s | %s | uptime %llu s",
             PLATFORM_CPU_CORES, PLATFORM_CPU_NAME, PLATFORM_TIMER_NAME,
             clock_uptime_ms() / 1000ull);
    fb_draw_text(32, y, line, 0x00D0E4F8, 0, 2); y += 28;

    snprintf(line, sizeof(line), "Memory    : %u MiB free (%u / %u pages) | Heap %u/%u KiB",
             pmm_free_page_count() * 4u / 1024u, pmm_free_page_count(),
             pmm_total_pages(), (u32)(h_used / 1024u), (u32)(h_tot / 1024u));
    fb_draw_text(32, y, line, 0x00D0E4F8, 0, 2); y += 28;

    snprintf(line, sizeof(line), "Display   : %ux%u (stride %u) | Backlight %d%%",
             fb_width(), fb_height(), fb_stride(), fb_get_backlight());
    fb_draw_text(32, y, line, 0x00D0E4F8, 0, 2); y += 28;

    if (temp_ok) {
        snprintf(line, sizeof(line), "Thermal   : Board %d C | CPU Die %d C | Tegra RTC %u s",
                 bc, cc, tegra_rtc_read());
    } else {
        snprintf(line, sizeof(line), "Thermal   : NCT1008 absent | Tegra RTC %u s",
                 tegra_rtc_read());
    }
    fb_draw_text(32, y, line, 0x0080F0C0, 0, 2); y += 28;

    snprintf(line, sizeof(line), "Storage   : %d block device(s) | PMIC %s",
             block_count(), PLATFORM_PMIC_NAME);
    fb_draw_text(32, y, line, 0x00D0E4F8, 0, 2); y += 28;

    if (nd) {
        ip_to_str(nd->ip, ip);
        snprintf(line, sizeof(line), "Network   : %s ip %s (%u IFs)",
                 nd->name, ip, net_if_count());
    } else {
        snprintf(line, sizeof(line), "Network   : none");
    }
    fb_draw_text(32, y, line, 0x00D0E4F8, 0, 2); y += 36;

    fb_draw_bar(32, y, 400, 18, fb_get_backlight(), 0x003498DB, 0x001A2838);
    draw_footer("Press Windows Key or any button to return");
}

static void draw_diagnostics(void)
{
    char line[128];
    int fails;
    int bus;
    u32 y = 88;

    draw_header("Hardware & Network Diagnostics");
    fails = selftest_run_all(0);
    snprintf(line, sizeof(line), "Core Self-Test (Heap, Timer, Loopback ICMP, SRDP): %s",
             fails == 0 ? "PASS" : "FAIL");
    fb_draw_text(32, y, line, fails == 0 ? 0x0050F090 : 0x00FF6060, 0, 2);
    y += 34;

    for (bus = 0; bus < 5; bus++) {
        int addr, found = 0, pos = 0;
        pos += snprintf(line + pos, sizeof(line) - (size_t)pos, "I2C-%d: ", bus);
        for (addr = 0x03; addr <= 0x77; addr++) {
            if (i2c_probe(bus, (u8)addr) == 0) {
                pos += snprintf(line + pos, sizeof(line) - (size_t)pos,
                                "0x%02x ", addr);
                found++;
            }
        }
        if (!found) {
            snprintf(line + pos, sizeof(line) - (size_t)pos, "(no ACKs / inactive)");
        }
        fb_draw_text(32, y, line, 0x00C8DCF0, 0, 2);
        y += 28;
    }

    snprintf(line, sizeof(line), "USB  : %s", usb_status_str());
    fb_draw_text(32, y, line, 0x0080E0FF, 0, 2); y += 26;
    snprintf(line, sizeof(line), "Touch: %s", touch_status_str());
    fb_draw_text(32, y, line, 0x0080E0FF, 0, 2); y += 28;

    y += 10;
    for (int i = 0; i < 12; i++) {
        fb_fill_rect(32 + (u32)i * 48u, y, 42, 36,
                     FB_RGB(i * 21, 255 - i * 21, 140));
    }
    draw_footer("Press Windows Key to return to Menu");
}

static void draw_wifi_manager(int do_scan)
{
    char line[128], ip[16];
    struct net_device *wdev = net_get("wlan0");
    struct net_device *udev = net_get("usb0");
    u32 y = 88;
    int n, i;

    draw_header("Wi-Fi & USB Network Manager");
    snprintf(line, sizeof(line), "Radio     : %s | Firmware: %s | Connected: %s",
             PLATFORM_WIFI_NAME, wlan_is_ready() ? "ACTIVE" : "missing/unloaded",
             wlan_is_connected() ? wlan_connected_ssid() : "no");
    fb_draw_text(32, y, line, 0x00FFFFFF, 0, 2); y += 28;

    if (wdev) {
        ip_to_str(wdev->ip, ip);
        snprintf(line, sizeof(line), "wlan0     : UP  ip=%s  mac=%02x:%02x:%02x:%02x:%02x:%02x",
                 ip, wdev->mac[0], wdev->mac[1], wdev->mac[2],
                 wdev->mac[3], wdev->mac[4], wdev->mac[5]);
        fb_draw_text(32, y, line, 0x0080F0C0, 0, 2);
    } else {
        snprintf(line, sizeof(line), "wlan0     : offline (%s)", wlan_last_error());
        fb_draw_text(32, y, line, 0x00FFC060, 0, 2);
    }
    y += 28;

    if (udev) {
        ip_to_str(udev->ip, ip);
        snprintf(line, sizeof(line), "usb0      : UP  ip=%s (USB RNDIS/ECM Tethering)", ip);
        fb_draw_text(32, y, line, 0x0080F0C0, 0, 2);
    } else {
        fb_draw_text(32, y, "usb0      : plug phone (USB Tethering) or USB-Eth adapter",
                     0x00A0B8D0, 0, 2);
    }
    y += 36;

    if (do_scan && wlan_is_ready()) {
        fb_draw_text(32, y, "Scanning 2.4 GHz channels...", 0x0060E0FF, 0, 2);
        (void)wlan_scan(0, 0);
        fb_fill_rect(32, y, 500, 24, 0x000B111A);
    }

    n = wlan_bss_count();
    snprintf(line, sizeof(line), "Nearby Access Points (%d):", n);
    fb_draw_text(32, y, line, 0x00B8CCE0, 0, 2); y += 26;
    for (i = 0; i < n && i < 6; i++) {
        const struct wlan_bss *b = wlan_get_bss(i);
        if (!b) break;
        snprintf(line, sizeof(line), "  %-22s ch=%2u  %4d dBm  %s",
                 b->ssid[0] ? b->ssid : "<hidden>", b->channel, b->rssi,
                 b->security == WLAN_SEC_WPA2_PSK ? "WPA2" : "OPEN");
        fb_draw_text(32, y, line, 0x00E0F0FF, 0, 2); y += 24;
    }
    if (n == 0) {
        fb_draw_text(32, y, "  (No APs scanned yet; shell: wifi scan | wifi connect <ssid> <pass>)",
                     0x0090A8C0, 0, 1);
    }
    draw_footer("Shell: wifi scan / wifi connect <ssid> [pass] | Any Button = Back");
}

static void toggle_boot_target(void)
{
    char cur[16] = "srtos", nxt[16];
    u32 len = 0;
    if (vfs_read_file("/srtos/default", cur, sizeof(cur) - 1, &len) == 0) {
        cur[len] = 0;
    }
    memset(nxt, 0, sizeof(nxt));
    if (!strncasecmp(cur, "windows", 7)) {
        strlcpy(nxt, "srtos", sizeof(nxt));
    } else {
        strlcpy(nxt, "windows", sizeof(nxt));
    }
    (void)vfs_write_file("/srtos/default", nxt, sizeof(nxt));
}

static void handle_select(void)
{
    if (g_view != 0) {
        g_view = 0;
        draw_main_menu();
        return;
    }
    switch (g_sel) {
    case 0:
        g_view = 1;
        draw_dashboard();
        break;
    case 1:
        g_view = 4;
        draw_wifi_manager(wlan_is_ready());
        break;
    case 2:
        g_menu_open = 0;
        disp_show_idle();
        break;
    case 3:
        g_view = 2;
        draw_diagnostics();
        break;
    case 4: {
        int b = fb_get_backlight() + 20;
        if (b > 100) {
            b = 20;
        }
        fb_set_backlight(b);
        draw_main_menu();
        break;
    }
    case 5:
        toggle_boot_target();
        draw_main_menu();
        break;
    case 6:
        g_menu_open = 0;
        fb_console_set_enabled(1);
        fb_console_clear();
        printk("SurfaceRT_OS shell console active.\n");
        break;
    case 7:
        g_view = 3;
        draw_header("Power Options");
        fb_draw_text(40, 120, "Vol-Up   : Reboot tablet", 0x00FFFFFF, 0, 2);
        fb_draw_text(40, 160, "Vol-Down : Power off tablet", 0x00FFC060, 0, 2);
        fb_draw_text(40, 200, "Win Key  : Cancel", 0x0080C0FF, 0, 2);
        draw_footer("Choose power action with physical buttons");
        break;
    default:
        break;
    }
}

void ui_menu_thread(void *arg)
{
    int prev_up = 0, prev_dn = 0, prev_win = 0, prev_touch = 0;
    struct input_event ev;
    (void)arg;

#ifdef PLATFORM_GPIO_BTN_VOLUP
    gpio_direction_input(PLATFORM_GPIO_BTN_VOLUP);
    gpio_direction_input(PLATFORM_GPIO_BTN_VOLDN);
    gpio_direction_input(PLATFORM_GPIO_BTN_WIN);
    /* Baseline initial pin states so a stuck/boot-held button never triggers
     * a spurious menu edge on startup. */
    prev_up = (gpio_get_value(PLATFORM_GPIO_BTN_VOLUP) == 0);
    prev_dn = (gpio_get_value(PLATFORM_GPIO_BTN_VOLDN) == 0);
    prev_win = (gpio_get_value(PLATFORM_GPIO_BTN_WIN) == 1);
#endif

    for (;;) {
        int up = 0, dn = 0, win = 0;
#ifdef PLATFORM_GPIO_BTN_VOLUP
        /* DTS: VolUp/VolDn active-low (0 = pressed), Win active-high (1 = pressed). */
        up = (gpio_get_value(PLATFORM_GPIO_BTN_VOLUP) == 0);
        dn = (gpio_get_value(PLATFORM_GPIO_BTN_VOLDN) == 0);
        win = (gpio_get_value(PLATFORM_GPIO_BTN_WIN) == 1);
#endif
        if (g_menu_open && g_view == 0 && !fb_console_is_enabled()) {
            /* already drawn */
        } else if (g_menu_open && fb_console_is_enabled()) {
            fb_console_set_enabled(0);
            draw_main_menu();
        }

        if ((up && !prev_up) || (dn && !prev_dn) || (win && !prev_win)) {
            if (!g_menu_open) {
                g_menu_open = 1;
                g_view = 0;
                fb_console_set_enabled(0);
                draw_main_menu();
            } else if (g_view == 3) {
                if (up && !prev_up) {
                    reboot_now();
                } else if (dn && !prev_dn) {
                    poweroff_now();
                } else if (win && !prev_win) {
                    g_view = 0;
                    draw_main_menu();
                }
            } else if (win && !prev_win) {
                handle_select();
            } else if (up && !prev_up && g_view == 0) {
                g_sel = (g_sel + MENU_ITEMS - 1) % MENU_ITEMS;
                draw_main_menu();
            } else if (dn && !prev_dn && g_view == 0) {
                g_sel = (g_sel + 1) % MENU_ITEMS;
                draw_main_menu();
            } else if (g_view != 0) {
                g_view = 0;
                draw_main_menu();
            }
        }
        prev_up = up;
        prev_dn = dn;
        prev_win = win;

        while (input_poll(&ev)) {
            if (ev.type == INPUT_POINTER_MOVE || ev.type == INPUT_TOUCH) {
                int down = (ev.code != 0) || (ev.pressed != 0);
                if (down && !prev_touch) {
                    if (!g_menu_open) {
                        g_menu_open = 1;
                        g_view = 0;
                        fb_console_set_enabled(0);
                        draw_main_menu();
                    } else if (g_view == 0) {
                        int i;
                        for (i = 0; i < MENU_ITEMS; i++) {
                            u32 y0 = 96u + (u32)i * 54u;
                            if (ev.y >= y0 && ev.y <= y0 + 48u) {
                                g_sel = i;
                                handle_select();
                                break;
                            }
                        }
                    } else {
                        g_view = 0;
                        draw_main_menu();
                    }
                }
                prev_touch = down;
            }
        }
        msleep(40);
    }
}
