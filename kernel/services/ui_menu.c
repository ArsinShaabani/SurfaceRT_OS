/*
 * SurfaceRT_OS - Modular Touch-First Tile Launcher & Control Center (v2.0)
 *
 * Hosts all built-in modular apps (Pro Display + Touch-Back PC Control,
 * Retro Console + TV/HDMI, Stream Deck & Smart Desk Hub, File Explorer,
 * Engineering & Network Toolbox, Wi-Fi Kernel OTA, Wi-Fi Manager, System)
 * plus any dynamically loaded .SVC plugin in /SERVICES that calls app_register().
 *
 * Driven simultaneously by 250 Hz smooth touch, USB/Type Cover keyboards,
 * and Surface 2 physical buttons (Vol-Up / Vol-Down / Windows).
 */
#include <srtos/kernel.h>
#include <srtos/app.h>
#include <srtos/ota.h>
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

static volatile int g_menu_open = 1;
static int g_sel;

void ui_menu_open(void)
{
    app_return_home();
    g_menu_open = 1;
    app_request_redraw();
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

/* --------------------------------------- Built-in App: Wi-Fi Manager --- */
static void wifi_draw(void)
{
    char line[128], ip[16];
    struct net_device *wdev = net_get("wlan0");
    struct net_device *udev = net_get("usb0");
    u32 y = 92;
    int n, i;

    ui_draw_app_chrome("Wi-Fi & USB Network",
                       "Marvell 88W8797 SDIO + USB RNDIS/CDC-ECM",
                       0x003498DB,
                       "Tap SCAN to search APs | Shell: wifi connect <ssid> [pass]");

    snprintf(line, sizeof(line), "Radio : %s | FW: %s | Connected: %s",
             PLATFORM_WIFI_NAME, wlan_is_ready() ? "ACTIVE" : "offline",
             wlan_is_connected() ? wlan_connected_ssid() : "no");
    fb_draw_text(32, y, line, 0x00FFFFFF, 0, 2); y += 30;

    if (wdev) {
        ip_to_str(wdev->ip, ip);
        snprintf(line, sizeof(line), "wlan0 : UP  ip=%s  mac=%02x:%02x:%02x:%02x:%02x:%02x",
                 ip, wdev->mac[0], wdev->mac[1], wdev->mac[2],
                 wdev->mac[3], wdev->mac[4], wdev->mac[5]);
        fb_draw_text(32, y, line, 0x0080F0C0, 0, 2);
    } else {
        snprintf(line, sizeof(line), "wlan0 : offline (%s)", wlan_last_error());
        fb_draw_text(32, y, line, 0x00FFC060, 0, 2);
    }
    y += 30;

    if (udev) {
        ip_to_str(udev->ip, ip);
        snprintf(line, sizeof(line), "usb0  : UP  ip=%s (USB RNDIS/ECM)", ip);
        fb_draw_text(32, y, line, 0x0080F0C0, 0, 2);
    } else {
        fb_draw_text(32, y, "usb0  : plug phone USB tethering or USB-Ethernet",
                     0x00A0B8D0, 0, 2);
    }
    y += 40;

    fb_draw_box(32, y, 220, 44, 0x003498DB, 0x00102840);
    fb_draw_text(50, y + 14, "SCAN WI-FI APs", 0x00FFFFFF, 0, 2);
    y += 60;

    n = wlan_bss_count();
    snprintf(line, sizeof(line), "Nearby Access Points (%d):", n);
    fb_draw_text(32, y, line, 0x00B8CCE0, 0, 2); y += 28;
    for (i = 0; i < n && i < 8; i++) {
        const struct wlan_bss *b = wlan_get_bss(i);
        if (!b) break;
        snprintf(line, sizeof(line), "  %-24s ch=%2u  %4d dBm  %s",
                 b->ssid[0] ? b->ssid : "<hidden>", b->channel, b->rssi,
                 b->security == WLAN_SEC_WPA2_PSK ? "WPA2" : "OPEN");
        fb_draw_text(32, y, line, 0x00E0F0FF, 0, 2); y += 26;
    }
}

static void wifi_touch(u16 x, u16 y, int pressed, u8 gesture)
{
    if (gesture == TOUCH_GESTURE_EDGE_BACK ||
        (!pressed && ui_hit_rect(x, y, 12, 12, 112, 40))) {
        app_return_home();
        return;
    }
    if (!pressed && ui_hit_rect(x, y, 32, 190, 220, 48)) {
        if (wlan_is_ready()) {
            (void)wlan_scan(0, 0);
        }
        app_request_redraw();
    }
}

static void wifi_button(u8 hw_btn)
{
    if (hw_btn == HW_BTN_WINDOWS) app_return_home();
}

static const struct srt_app g_app_wifi = {
    .id = "wifi",
    .title = "Wi-Fi & USB Net",
    .subtitle = "88W8797 Scan + RNDIS Status",
    .badge = "WIFI",
    .accent = 0x003498DB,
    .on_draw = wifi_draw,
    .on_touch = wifi_touch,
    .on_button = wifi_button,
};

void app_wifi_register(void) { app_register(&g_app_wifi); }

/* ------------------------------------- Built-in App: System & Power --- */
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

static void sys_draw(void)
{
    char boot_target[16] = "srtos";
    char line[96];
    u32 len = 0;

    if (vfs_read_file("/srtos/default", boot_target, sizeof(boot_target) - 1,
                      &len) == 0) {
        boot_target[len] = 0;
    }

    ui_draw_app_chrome("System, Dual-Boot & Power",
                       "Backlight, Console Shell, Dual-Boot Target & Power Controls",
                       0x00E74C3C,
                       "Tap any button | Vol-Up=Reboot, Vol-Down=PowerOff, Win=Home");

    snprintf(line, sizeof(line), "Backlight Brightness: %d%% (tap bar to adjust)",
             fb_get_backlight());
    fb_draw_text(36, 96, line, 0x00FFFFFF, 0, 2);
    fb_draw_bar(36, 128, 480, 34, fb_get_backlight(), 0x003498DB, 0x00162432);

    snprintf(line, sizeof(line), "DUAL-BOOT NEXT TARGET: %s (TAP TO TOGGLE)", boot_target);
    fb_draw_box(36, 190, 560, 56, 0x003498DB, 0x00122840);
    fb_draw_text(56, 208, line, 0x00FFFFFF, 0, 2);

    fb_draw_box(36, 268, 270, 56, 0x001ABC9C, 0x00102A28);
    fb_draw_text(56, 286, "OPEN SHELL CONSOLE", 0x00FFFFFF, 0, 2);

    fb_draw_box(326, 268, 270, 56, 0x009B59B6, 0x00221630);
    fb_draw_text(346, 286, "LOAD ALL .SVC PLUGINS", 0x00FFFFFF, 0, 2);

    fb_draw_box(36, 348, 270, 58, 0x00E67E22, 0x00342010);
    fb_draw_text(90, 368, "REBOOT TABLET", 0x00FFFFFF, 0, 2);

    fb_draw_box(326, 348, 270, 58, 0x00E74C3C, 0x00361414);
    fb_draw_text(380, 368, "POWER OFF", 0x00FFFFFF, 0, 2);
}

static void sys_touch(u16 x, u16 y, int pressed, u8 gesture)
{
    if (gesture == TOUCH_GESTURE_EDGE_BACK ||
        (!pressed && ui_hit_rect(x, y, 12, 12, 112, 40))) {
        app_return_home();
        return;
    }
    if (pressed && ui_hit_rect(x, y, 36, 120, 480, 48)) {
        int pct = (int)(((u32)(x - 36) * 100u) / 480u);
        if (pct < 10) pct = 10;
        if (pct > 100) pct = 100;
        fb_set_backlight(pct);
        app_request_redraw();
        return;
    }
    if (pressed) return;

    if (ui_hit_rect(x, y, 36, 190, 560, 56)) {
        toggle_boot_target();
        app_request_redraw();
    } else if (ui_hit_rect(x, y, 36, 268, 270, 56)) {
        app_return_home();
        g_menu_open = 0;
        fb_console_set_enabled(1);
        fb_console_clear();
        printk("SurfaceRT_OS shell console active. Type 'menu' to return.\n");
    } else if (ui_hit_rect(x, y, 326, 268, 270, 56)) {
        (void)svc_load_all();
        app_request_redraw();
    } else if (ui_hit_rect(x, y, 36, 348, 270, 58)) {
        reboot_now();
    } else if (ui_hit_rect(x, y, 326, 348, 270, 58)) {
        poweroff_now();
    }
}

static void sys_button(u8 hw_btn)
{
    if (hw_btn == HW_BTN_VOL_UP) reboot_now();
    else if (hw_btn == HW_BTN_VOL_DOWN) poweroff_now();
    else if (hw_btn == HW_BTN_WINDOWS) app_return_home();
}

static const struct srt_app g_app_sys = {
    .id = "system",
    .title = "System & Power",
    .subtitle = "Backlight, Dual-Boot, Console",
    .badge = "SYS",
    .accent = 0x00E74C3C,
    .on_draw = sys_draw,
    .on_touch = sys_touch,
    .on_button = sys_button,
};

void app_system_register(void) { app_register(&g_app_sys); }

/* ------------------------------------------- Modular Touch Tile Home --- */
static void compute_tile_rect(int idx, u32 *x, u32 *y, u32 *tw, u32 *th)
{
    u32 w = fb_width(), h = fb_height();
    u32 cols = 4;
    u32 gap = 18;
    u32 margin = 32;
    u32 tile_w = (w > margin * 2 + gap * (cols - 1))
                 ? (w - margin * 2 - gap * (cols - 1)) / cols : 160;
    u32 tile_h = (h > 260) ? (h - 210) / 2 : 130;
    if (tile_h > 190) tile_h = 190;
    *tw = tile_w;
    *th = tile_h;
    *x = margin + (u32)(idx % (int)cols) * (tile_w + gap);
    *y = 92u + (u32)(idx / (int)cols) * (tile_h + gap);
}

static void draw_home_launcher(void)
{
    u32 w = fb_width(), h = fb_height();
    int i, cnt = app_count();
    int bc = 0, cc = 0, tok = (thermal_read_mc(&bc, &cc) == 0);
    struct net_device *nd = net_default_dev();
    char ip[16] = "offline";
    char bar[128];

    if (nd && nd->ip) {
        ip_to_str(nd->ip, ip);
    }

    fb_clear(0x00080D16);
    fb_fill_rect(0, 0, w, 68, 0x00101B2B);
    fb_fill_rect(0, 68, w, 3, 0x003498DB);

    fb_draw_text(32, 12, "SurfaceRT_OS v2.0", 0x0060E0FF, 0, 3);
    snprintf(bar, sizeof(bar), "%s | %s | %d Apps | IP %s | %s",
             SRTOS_BOARD_NAME, SRTOS_SOC_NAME, cnt, ip,
             tok ? "Thermal OK" : "Tegra4");
    fb_draw_text(32, 44, bar, 0x00A8C4DC, 0, 1);

    if (tok && w > 500) {
        snprintf(bar, sizeof(bar), "CPU %dC | RAM %u MiB | BL %d%%",
                 cc, pmm_free_page_count() * 4u / 1024u, fb_get_backlight());
        fb_draw_text(w - 320, 26, bar, 0x0060F0B0, 0, 1);
    }

    for (i = 0; i < cnt && i < 12; i++) {
        const struct srt_app *a = app_at(i);
        u32 tx, ty, tw, th;
        u32 fill, border;
        compute_tile_rect(i, &tx, &ty, &tw, &th);
        fill = (i == g_sel) ? 0x0019304A : 0x00111A28;
        border = (i == g_sel) ? 0x00FFFFFF : a->accent;

        fb_draw_box(tx, ty, tw, th, border, fill);
        fb_fill_rect(tx + 2, ty + 2, tw - 4, 8, a->accent);

        /* Badge pill */
        fb_draw_box(tx + 18, ty + 24, 84, 34, a->accent, 0x000B131F);
        fb_draw_text(tx + 30, ty + 34, a->badge ? a->badge : "APP", a->accent, 0, 2);

        fb_draw_text(tx + 18, ty + 76, a->title, 0x00FFFFFF, 0, 2);
        if (a->subtitle) {
            fb_draw_text(tx + 18, ty + 106, a->subtitle, 0x009BB4CC, 0, 1);
        }
    }

    if (h > 48) {
        fb_fill_rect(0, h - 38, w, 38, 0x00101B2B);
        fb_draw_text(24, h - 24,
                     "Touch any tile (250Hz smooth) | Vol-Up/Down + Win Key | Drop .SVC in /SERVICES to add apps",
                     0x0090B0C8, 0, 1);
    }
}

static void draw_current_screen(void)
{
    const struct srt_app *act = app_active();
    if (!g_menu_open) {
        return;
    }
    fb_console_set_enabled(0);
    if (act && act->on_draw) {
        act->on_draw();
    } else {
        draw_home_launcher();
    }
}

void ui_menu_thread(void *arg)
{
    int prev_up = 0, prev_dn = 0, prev_win = 0;
    struct input_event ev;
    (void)arg;

    /* Initialize modular app registry and register all built-in apps */
    app_mgr_init();
    app_display_register();
    app_retro_register();
    app_desk_register();
    app_files_register();
    app_tools_register();
    app_ota_register();
    app_wifi_register();
    app_system_register();

    /* Start background Wi-Fi OTA listener (UDP 47780) */
    ota_service_start();

#ifdef PLATFORM_GPIO_BTN_VOLUP
    gpio_direction_input(PLATFORM_GPIO_BTN_VOLUP);
    gpio_direction_input(PLATFORM_GPIO_BTN_VOLDN);
    gpio_direction_input(PLATFORM_GPIO_BTN_WIN);
    prev_up = (gpio_get_value(PLATFORM_GPIO_BTN_VOLUP) == 0);
    prev_dn = (gpio_get_value(PLATFORM_GPIO_BTN_VOLDN) == 0);
    prev_win = (gpio_get_value(PLATFORM_GPIO_BTN_WIN) == 1);
#endif

    app_request_redraw();

    for (;;) {
        int up = 0, dn = 0, win = 0;
        u32 now = (u32)clock_uptime_ms();
        const struct srt_app *act = app_active();

#ifdef PLATFORM_GPIO_BTN_VOLUP
        up = (gpio_get_value(PLATFORM_GPIO_BTN_VOLUP) == 0);
        dn = (gpio_get_value(PLATFORM_GPIO_BTN_VOLDN) == 0);
        win = (gpio_get_value(PLATFORM_GPIO_BTN_WIN) == 1);
#endif

        /* Hardware buttons */
        if ((up && !prev_up) || (dn && !prev_dn) || (win && !prev_win)) {
            u8 btn = (win && !prev_win) ? HW_BTN_WINDOWS
                     : (up && !prev_up) ? HW_BTN_VOL_UP : HW_BTN_VOL_DOWN;
            if (!g_menu_open) {
                g_menu_open = 1;
                app_return_home();
            } else if (act) {
                if (act->on_button) {
                    act->on_button(btn);
                } else if (btn == HW_BTN_WINDOWS) {
                    app_return_home();
                }
            } else {
                int cnt = app_count();
                if (btn == HW_BTN_VOL_UP && cnt > 0) {
                    g_sel = (g_sel + cnt - 1) % cnt;
                    app_request_redraw();
                } else if (btn == HW_BTN_VOL_DOWN && cnt > 0) {
                    g_sel = (g_sel + 1) % cnt;
                    app_request_redraw();
                } else if (btn == HW_BTN_WINDOWS && cnt > 0) {
                    const struct srt_app *pick = app_at(g_sel);
                    if (pick) app_launch(pick->id);
                }
            }
        }
        prev_up = up;
        prev_dn = dn;
        prev_win = win;

        /* Smooth touch & keyboard input queue */
        while (input_poll(&ev)) {
            act = app_active();
            if (ev.type == INPUT_TOUCH || ev.type == INPUT_POINTER_MOVE) {
                int pressed = (ev.type == INPUT_TOUCH) ? ev.pressed : (ev.code != 0);
                u8 gesture = (ev.type == INPUT_TOUCH) ? ev.code : TOUCH_GESTURE_NONE;
                if (!g_menu_open) {
                    if (!pressed) {
                        g_menu_open = 1;
                        app_return_home();
                    }
                } else if (act) {
                    if (act->on_touch) {
                        act->on_touch(ev.x, ev.y, pressed, gesture);
                    }
                } else if (!pressed) {
                    int i, cnt = app_count();
                    for (i = 0; i < cnt && i < 12; i++) {
                        u32 tx, ty, tw, th;
                        compute_tile_rect(i, &tx, &ty, &tw, &th);
                        if (ui_hit_rect(ev.x, ev.y, tx, ty, tw, th)) {
                            const struct srt_app *pick = app_at(i);
                            g_sel = i;
                            if (pick) app_launch(pick->id);
                            break;
                        }
                    }
                }
            } else if (ev.type == INPUT_KEY && g_menu_open) {
                act = app_active();
                if (act && act->on_key) {
                    act->on_key(ev.code, ev.mods,
                                input_hid_translate(ev.code, ev.mods), ev.pressed);
                } else if (ev.pressed) {
                    int cnt = app_count();
                    if (ev.code == 0x28u && cnt > 0) { /* Enter */
                        const struct srt_app *pick = app_at(g_sel);
                        if (pick) app_launch(pick->id);
                    } else if (ev.code == 0x4Fu && cnt > 0) { /* Right */
                        g_sel = (g_sel + 1) % cnt;
                        app_request_redraw();
                    } else if (ev.code == 0x50u && cnt > 0) { /* Left */
                        g_sel = (g_sel + cnt - 1) % cnt;
                        app_request_redraw();
                    }
                }
            }
        }

        /* Active app periodic tick (animations, Retro 60fps, Desk Clock) */
        act = app_active();
        if (g_menu_open && act && act->on_tick) {
            act->on_tick(now);
        }

        if (g_menu_open && app_consume_redraw()) {
            draw_current_screen();
        }

        msleep(16); /* ~60 Hz responsive UI loop */
    }
}
