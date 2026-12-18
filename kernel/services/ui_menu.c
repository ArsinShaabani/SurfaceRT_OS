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

    fb_draw_box(270, y, 220, 44, 0x0010B981, 0x000C281E);
    fb_draw_text(294, y + 14, "RELOAD FW", 0x00FFFFFF, 0, 2);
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
        } else {
            (void)wlan_reload();
        }
        app_request_redraw();
    } else if (!pressed && ui_hit_rect(x, y, 270, 190, 220, 48)) {
        (void)wlan_reload();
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
static int g_wipe_confirm; /* 0=none, 1=armed quick, 2=armed full */
static int g_sys_sel;      /* 0..6 physical-button highlighted action */
static char g_sys_status[96] = "Use Vol-Up/Down + Win Key (or Touch) to pick an action";

static void sys_show_busy(const char *txt)
{
    if (!fb_available()) return;
    fb_draw_round_card(36, 476, 680, 44, 10, 0x00FFDD00, 0x002A2208, 0x001A1404);
    fb_draw_text(54, 490, txt, 0x00FFEE60, 0, 2);
    fb_present();
}

int sys_restore_windows_boot(char *msg, size_t cap)
{
    u8 *buf;
    u32 len = 0;
    const u32 max_sz = 2u * 1024u * 1024u;
    int rc;

    sys_show_busy("Restoring Windows bootmgfw.efi... please wait");
    buf = (u8 *)pmm_alloc_pages(max_sz / PAGE_SIZE);
    if (!buf) {
        if (msg) strlcpy(msg, "Out of memory reading bootmgfw-windows.efi", cap);
        return -1;
    }
    rc = vfs_read_file("/efi/microsoft/boot/bootmgfw-windows.efi", buf, max_sz, &len);
    if (rc != 0 || len < 32768u || buf[0] != 'M' || buf[1] != 'Z') {
        pmm_free_pages(buf, max_sz / PAGE_SIZE);
        (void)vfs_write_file("/srtos/default", "windows", 7);
        if (msg) strlcpy(msg, "No bootmgfw-windows.efi backup found; set default=windows", cap);
        return -1;
    }
    rc = vfs_write_file("/efi/microsoft/boot/bootmgfw.efi", buf, len);
    pmm_free_pages(buf, max_sz / PAGE_SIZE);
    if (rc != 0) {
        if (msg) strlcpy(msg, "Failed writing /efi/microsoft/boot/bootmgfw.efi", cap);
        return -1;
    }
    (void)vfs_write_file("/srtos/default", "windows", 7);
    if (msg) {
        snprintf(msg, cap, "Windows Boot Manager RESTORED (%u B)! Tap REBOOT.", len);
    }
    pr_info("sys: restored original Windows bootmgfw.efi (%u bytes)\n", len);
    return 0;
}

int sys_wipe_emmc(int full_zero, char *msg, size_t cap)
{
    struct block_device *bd = block_get("mmcblk0");
    const u32 chunk_secs = 32u; /* 16 KiB chunks for smooth UI updates */
    u8 *zeros;
    u64 lba, total;

    if (!bd) {
        bd = block_get_index(0);
    }
    if (!bd || !bd->write || !bd->block_count) {
        if (msg) strlcpy(msg, "Internal eMMC (mmcblk0) not detected or read-only!", cap);
        return -1;
    }
    zeros = (u8 *)pmm_alloc_zeroed((chunk_secs * 512u) / PAGE_SIZE);
    if (!zeros) {
        if (msg) strlcpy(msg, "Out of memory for zero buffer", cap);
        return -1;
    }

    total = bd->block_count;
    if (!full_zero) {
        /* Quick Zero: wipe LBA 0..33 (MBR + Primary GPT + all 128 entries)
         * and last 33 sectors (Backup GPT) - completes in < 0.5 seconds! */
        u32 head_secs = total < 34ull ? (u32)total : 34u;
        sys_show_busy("Quick Zero: wiping Primary MBR/GPT (34 sectors)...");
        if (bd->write(bd, 0, head_secs > chunk_secs ? chunk_secs : head_secs, zeros) != 0) {
            pmm_free_pages(zeros, (chunk_secs * 512u) / PAGE_SIZE);
            if (msg) strlcpy(msg, "eMMC write error on Primary GPT (check Safe Mode)", cap);
            return -1;
        }
        if (head_secs > chunk_secs) {
            (void)bd->write(bd, chunk_secs, head_secs - chunk_secs, zeros);
        }
        if (total > 33ull) {
            sys_show_busy("Quick Zero: wiping Backup GPT (33 sectors)...");
            (void)bd->write(bd, total - 33ull, 32u, zeros);
            (void)bd->write(bd, total - 1ull, 1u, zeros);
        }
        if (bd->flush) (void)bd->flush(bd);
        pmm_free_pages(zeros, (chunk_secs * 512u) / PAGE_SIZE);
        if (msg) {
            snprintf(msg, cap, "QUICK ZERO DONE (%s %u MiB cleared)! Insert BMR USB & Reboot.",
                     bd->name, (u32)((total * 512ull) >> 20));
        }
        pr_info("sys: quick-zeroed %s (MBR + Primary/Backup GPT wiped)\n", bd->name);
        return 0;
    }

    /* Full Zero: wipe EVERY sector of internal eMMC with live progress bar */
    {
        int last_pct = -1;
        for (lba = 0; lba < total; lba += chunk_secs) {
            u32 n = (u32)((total - lba > chunk_secs) ? chunk_secs : (total - lba));
            int pct;
            if (bd->write(bd, lba, n, zeros) != 0) {
                pmm_free_pages(zeros, (chunk_secs * 512u) / PAGE_SIZE);
                if (msg) snprintf(msg, cap, "eMMC write error at LBA %llu", lba);
                return -1;
            }
            pct = (int)((lba * 100ull) / total);
            if (pct != last_pct) {
                char ptxt[80];
                last_pct = pct;
                if (fb_available()) {
                    fb_draw_bar(36, 504, 560, 28, pct, 0x00E74C3C, 0x001A1418);
                    fb_fill_rect(610, 504, 340, 28, 0x000A111D);
                    snprintf(ptxt, sizeof(ptxt), "Zeroing %s: %d%% (%u / %u MiB)",
                             bd->name, pct,
                             (u32)((lba * 512ull) >> 20),
                             (u32)((total * 512ull) >> 20));
                    fb_draw_text(612, 510, ptxt, 0x00FF8080, 0, 2);
                }
            }
        }
        if (bd->flush) (void)bd->flush(bd);
    }
    pmm_free_pages(zeros, (chunk_secs * 512u) / PAGE_SIZE);
    if (msg) {
        snprintf(msg, cap, "FULL ZERO 100%% DONE (%s wiped)! Insert BMR USB & Reboot.",
                 bd->name);
    }
    pr_info("sys: full-zeroed entire %s (%llu sectors)\n", bd->name, total);
    return 0;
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
    snprintf(g_sys_status, sizeof(g_sys_status), "Next boot target set to: %s", nxt);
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

    ui_draw_app_chrome("System, Recovery & eMMC Wipe",
                       g_sys_status,
                       0x00E74C3C,
                       "Tap any option | Vol-Up=Reboot, Vol-Down=PowerOff, Win=Home");

    snprintf(line, sizeof(line), "Backlight Brightness: %d%% (tap bar to adjust)",
             fb_get_backlight());
    fb_draw_text(36, 86, line, 0x00FFFFFF, 0, 2);
    fb_draw_bar(36, 114, 480, 30, fb_get_backlight(), 0x003498DB, 0x00162432);

    snprintf(line, sizeof(line), "DUAL-BOOT NEXT TARGET: %s (TAP TO TOGGLE)", boot_target);
    fb_draw_round_card(36, 162, 560, 50, 10,
                       g_sys_sel == 0 ? 0x00FFFFFF : 0x003498DB,
                       0x00162E48, 0x000F1E30);
    fb_draw_text(56, 179, line, 0x00FFFFFF, 0, 2);

    fb_draw_round_card(36, 224, 270, 50, 10,
                       g_sys_sel == 1 ? 0x00FFFFFF : 0x001ABC9C,
                       0x0012302C, 0x000B1E1C);
    fb_draw_text(56, 241, "OPEN SHELL CONSOLE", 0x00FFFFFF, 0, 2);

    fb_draw_round_card(326, 224, 270, 50, 10,
                       g_sys_sel == 2 ? 0x00FFFFFF : 0x002ECC71,
                       0x00143824, 0x000C2418);
    fb_draw_text(342, 241, "RESTORE WINDOWS BOOT", 0x00FFFFFF, 0, 2);

    /* eMMC Zero / Wipe Recovery Section */
    fb_draw_text(36, 294, "DANGER ZONE - INTERNAL eMMC (mmcblk0) RECOVERY & ZERO WIPE:",
                 0x00FF9070, 0, 2);

    fb_draw_round_card(36, 326, 440, 54, 10,
                       g_sys_sel == 3 ? 0x00FFFFFF : (g_wipe_confirm == 1 ? 0x00FFDD00 : 0x00E67E22),
                       g_wipe_confirm == 1 ? 0x00483408 : 0x00342010,
                       0x00201208);
    fb_draw_text(54, 344,
                 g_wipe_confirm == 1 ? "CONFIRM QUICK ZERO eMMC? PRESS AGAIN!"
                                     : "QUICK ZERO eMMC (CLEAR GPT/MBR - 1s)",
                 0x00FFFFFF, 0, 2);

    fb_draw_round_card(494, 326, 440, 54, 10,
                       g_sys_sel == 4 ? 0x00FFFFFF : (g_wipe_confirm == 2 ? 0x00FF3030 : 0x00C0392B),
                       g_wipe_confirm == 2 ? 0x00520E0E : 0x00361414,
                       0x00200A0A);
    fb_draw_text(512, 344,
                 g_wipe_confirm == 2 ? "CONFIRM FULL ZERO eMMC? PRESS AGAIN!"
                                     : "FULL ZERO eMMC (WIPE ENTIRE DISK)",
                 0x00FFFFFF, 0, 2);

    fb_draw_round_card(36, 404, 270, 54, 10,
                       g_sys_sel == 5 ? 0x00FFFFFF : 0x00E67E22,
                       0x00342010, 0x00201208);
    fb_draw_text(90, 422, "REBOOT TABLET", 0x00FFFFFF, 0, 2);

    fb_draw_round_card(326, 404, 270, 54, 10,
                       g_sys_sel == 6 ? 0x00FFFFFF : 0x00E74C3C,
                       0x00361414, 0x00200A0A);
    fb_draw_text(380, 422, "POWER OFF", 0x00FFFFFF, 0, 2);
}

static void sys_exec_sel(int idx)
{
    if (idx == 0) {
        g_wipe_confirm = 0;
        toggle_boot_target();
    } else if (idx == 1) {
        g_wipe_confirm = 0;
        app_return_home();
        g_menu_open = 0;
        fb_console_set_enabled(1);
        fb_console_clear();
        printk("SurfaceRT_OS shell console active. Type 'menu' to return.\n");
        return;
    } else if (idx == 2) {
        g_wipe_confirm = 0;
        (void)sys_restore_windows_boot(g_sys_status, sizeof(g_sys_status));
    } else if (idx == 3) {
        if (g_wipe_confirm == 1) {
            g_wipe_confirm = 0;
            (void)sys_wipe_emmc(0, g_sys_status, sizeof(g_sys_status));
        } else {
            g_wipe_confirm = 1;
            strlcpy(g_sys_status, "WARNING: Press QUICK ZERO again to wipe eMMC GPT/MBR!", sizeof(g_sys_status));
        }
    } else if (idx == 4) {
        if (g_wipe_confirm == 2) {
            g_wipe_confirm = 0;
            (void)sys_wipe_emmc(1, g_sys_status, sizeof(g_sys_status));
        } else {
            g_wipe_confirm = 2;
            strlcpy(g_sys_status, "WARNING: Press FULL ZERO again to zero ENTIRE eMMC!", sizeof(g_sys_status));
        }
    } else if (idx == 5) {
        reboot_now();
    } else if (idx == 6) {
        poweroff_now();
    }
    app_request_redraw();
}

static void sys_touch(u16 x, u16 y, int pressed, u8 gesture)
{
    if (gesture == TOUCH_GESTURE_EDGE_BACK ||
        (!pressed && ui_hit_rect(x, y, 12, 12, 112, 40))) {
        g_wipe_confirm = 0;
        app_return_home();
        return;
    }
    if (pressed && ui_hit_rect(x, y, 36, 108, 480, 44)) {
        int pct = (int)(((u32)(x - 36) * 100u) / 480u);
        if (pct < 10) pct = 10;
        if (pct > 100) pct = 100;
        fb_set_backlight(pct);
        app_request_redraw();
        return;
    }
    if (pressed) return;

    if (ui_hit_rect(x, y, 36, 162, 560, 50)) {
        g_wipe_confirm = 0;
        toggle_boot_target();
        app_request_redraw();
    } else if (ui_hit_rect(x, y, 36, 224, 270, 50)) {
        g_wipe_confirm = 0;
        app_return_home();
        g_menu_open = 0;
        fb_console_set_enabled(1);
        fb_console_clear();
        printk("SurfaceRT_OS shell console active. Type 'menu' to return.\n");
    } else if (ui_hit_rect(x, y, 326, 224, 270, 50)) {
        g_wipe_confirm = 0;
        (void)sys_restore_windows_boot(g_sys_status, sizeof(g_sys_status));
        app_request_redraw();
    } else if (ui_hit_rect(x, y, 36, 326, 440, 54)) {
        if (g_wipe_confirm == 1) {
            g_wipe_confirm = 0;
            (void)sys_wipe_emmc(0, g_sys_status, sizeof(g_sys_status));
        } else {
            g_wipe_confirm = 1;
            strlcpy(g_sys_status, "WARNING: Tap QUICK ZERO again to wipe eMMC GPT/MBR!", sizeof(g_sys_status));
        }
        app_request_redraw();
    } else if (ui_hit_rect(x, y, 494, 326, 440, 54)) {
        if (g_wipe_confirm == 2) {
            g_wipe_confirm = 0;
            (void)sys_wipe_emmc(1, g_sys_status, sizeof(g_sys_status));
        } else {
            g_wipe_confirm = 2;
            strlcpy(g_sys_status, "WARNING: Tap FULL ZERO again to zero ENTIRE eMMC!", sizeof(g_sys_status));
        }
        app_request_redraw();
    } else if (ui_hit_rect(x, y, 36, 404, 270, 54)) {
        reboot_now();
    } else if (ui_hit_rect(x, y, 326, 404, 270, 54)) {
        poweroff_now();
    }
}

static void sys_button(u8 hw_btn)
{
    if (hw_btn == HW_BTN_VOL_UP) {
        g_sys_sel = (g_sys_sel + 6) % 7;
        app_request_redraw();
    } else if (hw_btn == HW_BTN_VOL_DOWN) {
        g_sys_sel = (g_sys_sel + 1) % 7;
        app_request_redraw();
    } else if (hw_btn == HW_BTN_WINDOWS) {
        sys_exec_sel(g_sys_sel);
    }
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

/* ------------------------------------- Graphical Themes & Tile Home --- */
struct ui_theme {
    const char *name;
    u32 bg_top;
    u32 bg_bot;
    u32 bar_top;
    u32 bar_bot;
    u32 card_top;
    u32 card_bot;
    u32 accent;
};

static const struct ui_theme g_themes[4] = {
    { "Aurora",  0x000A1324, 0x00050912, 0x0013243C, 0x000C182A, 0x0016253A, 0x000E1826, 0x003498DB },
    { "Cyber",   0x00140A24, 0x00080510, 0x0024123E, 0x00160B28, 0x00231538, 0x00150D24, 0x00E040FB },
    { "Ocean",   0x00071B20, 0x00040D12, 0x000E2E36, 0x00091E24, 0x00112D34, 0x000A1D22, 0x0000E5FF },
    { "Carbon",  0x00171412, 0x00090808, 0x0026201B, 0x00181411, 0x00241F1B, 0x00171411, 0x00FF9100 },
};
static int g_theme_idx;

static void compute_tile_rect(int idx, u32 *x, u32 *y, u32 *tw, u32 *th)
{
    u32 w = fb_width(), h = fb_height();
    u32 cols = 4;
    u32 gap = 14;
    u32 margin = 26;
    int cnt = app_count();
    u32 rows = (cnt > 12) ? 4u : (cnt > 8) ? 3u : 2u;
    u32 tile_w = (w > margin * 2 + gap * (cols - 1))
                 ? (w - margin * 2 - gap * (cols - 1)) / cols : 160;
    u32 avail_h = (h > 200) ? (h - 172u) : 320u;
    u32 tile_h = (avail_h - gap * (rows - 1u)) / rows;
    if (tile_h > 175u) tile_h = 175u;
    if (tile_h < 92u) tile_h = 92u;
    *tw = tile_w;
    *th = tile_h;
    *x = margin + (u32)(idx % (int)cols) * (tile_w + gap);
    *y = 84u + (u32)(idx / (int)cols) * (tile_h + gap);
}

static void draw_home_launcher(void)
{
    u32 w = fb_width(), h = fb_height();
    const struct ui_theme *th = &g_themes[g_theme_idx & 3];
    int i, cnt = app_count();
    int bc = 0, cc = 0, tok = (thermal_read_mc(&bc, &cc) == 0);
    struct net_device *nd = net_default_dev();
    char ip[16] = "offline";
    char bar[128];

    if (nd && nd->ip) {
        ip_to_str(nd->ip, ip);
    }

    /* Smooth vertical wallpaper gradient */
    fb_fill_gradient_v(0, 0, w, h, th->bg_top, th->bg_bot);

    /* Decorative glowing corner orbs for a rich graphical look */
    fb_draw_circle((int)w - 80, 90, 140, th->bar_top);
    fb_draw_circle(70, (int)h - 90, 120, th->bar_top);

    /* Glass top bar */
    fb_fill_gradient_v(0, 0, w, 68, th->bar_top, th->bar_bot);
    fb_fill_rect(0, 68, w, 3, th->accent);

    fb_draw_text(28, 12, "SurfaceRT_OS v4.1 Ultimate", 0x00FFFFFF, 0, 3);
    snprintf(bar, sizeof(bar), "%s | %s (%d/4 Cores) | %d Apps | IP %s",
             SRTOS_BOARD_NAME, SRTOS_SOC_NAME, tegra_smp_online_count(), cnt, ip);
    fb_draw_text(28, 44, bar, 0x00A8C8E4, 0, 1);

    /* Right status pills + 1-tap Theme button */
    if (w > 640) {
        if (tok) {
            snprintf(bar, sizeof(bar), "CPU %dC | RAM %uM",
                     cc, pmm_free_page_count() * 4u / 1024u);
        } else {
            snprintf(bar, sizeof(bar), "RAM %uM | BL %d%%",
                     pmm_free_page_count() * 4u / 1024u, fb_get_backlight());
        }
        fb_draw_round_card(w - 376, 14, 210, 40, 10, th->accent,
                           th->card_top, th->card_bot);
        fb_draw_text(w - 360, 28, bar, 0x0070F8C8, 0, 1);

        fb_draw_round_card(w - 154, 14, 134, 40, 10, th->accent,
                           th->card_top, th->card_bot);
        snprintf(bar, sizeof(bar), "THEME: %s", th->name);
        fb_draw_text(w - 142, 28, bar, 0x00FFFFFF, 0, 1);
    }

    /* Graphical Rounded Gradient App Cards with Vector Icons (up to 16 = 4x4) */
    for (i = 0; i < cnt && i < 16; i++) {
        const struct srt_app *a = app_at(i);
        u32 tx, ty, tw, tile_h;
        u32 border;
        compute_tile_rect(i, &tx, &ty, &tw, &tile_h);
        border = (i == g_sel) ? 0x00FFFFFF : a->accent;

        fb_draw_round_card(tx, ty, tw, tile_h, 16, border,
                           (i == g_sel) ? 0x00223D5E : th->card_top,
                           (i == g_sel) ? 0x00142840 : th->card_bot);

        /* Crisp custom vector icon */
        fb_draw_icon(tx + 18, ty + 18, 52, a->badge, a->accent);

        /* Title & subtitle */
        fb_draw_text(tx + 82, ty + 24, a->title, 0x00FFFFFF, 0, 2);
        if (a->subtitle) {
            fb_draw_text(tx + 82, ty + 52, a->subtitle, 0x009BB8D4, 0, 1);
        }
        /* Accent bottom strip inside card */
        if (tile_h > 96) {
            fb_fill_round_rect(tx + 18, ty + tile_h - 14, tw - 36, 4, 2, a->accent);
        }
    }

    /* Bottom Graphical Quick Dock */
    if (h > 80) {
        u32 dy = h - 62;
        fb_fill_gradient_v(0, dy, w, 62, th->bar_top, th->bar_bot);
        fb_fill_rect(0, dy, w, 2, th->accent);

        fb_draw_text(24, dy + 10, "BRIGHTNESS", 0x0098B8D4, 0, 1);
        fb_draw_bar(24, dy + 26, 220, 22, fb_get_backlight(), th->accent, 0x000A121E);

        fb_draw_round_card(260, dy + 12, 124, 38, 10, 0x003B82F6, th->card_top, th->card_bot);
        fb_draw_text(282, dy + 24, "WINSUITE", 0x00FFFFFF, 0, 1);

        fb_draw_round_card(394, dy + 12, 124, 38, 10, 0x0010B981, th->card_top, th->card_bot);
        fb_draw_text(416, dy + 24, "RETROEMU", 0x00FFFFFF, 0, 1);

        fb_draw_round_card(528, dy + 12, 118, 38, 10, 0x00EC4899, th->card_top, th->card_bot);
        fb_draw_text(554, dy + 24, "STUDIO", 0x00FFFFFF, 0, 1);

        fb_draw_round_card(656, dy + 12, 132, 38, 10, 0x0000D2FF, th->card_top, th->card_bot);
        fb_draw_text(676, dy + 24, "CALIBRATE", 0x00FFFFFF, 0, 1);

        fb_draw_round_card(798, dy + 12, 124, 38, 10, 0x002ECC71, th->card_top, th->card_bot);
        fb_draw_text(820, dy + 24, "WI-FI OTA", 0x00FFFFFF, 0, 1);

        fb_draw_round_card(932, dy + 12, 120, 38, 10, 0x001ABC9C, th->card_top, th->card_bot);
        fb_draw_text(958, dy + 24, "CONSOLE", 0x00FFFFFF, 0, 1);

        if (w > 860) {
            fb_draw_round_card(w - 304, dy + 12, 136, 38, 10, 0x006366F1, 0x00181C38, 0x00101226);
            fb_draw_text(w - 270, dy + 24, "SLEEP", 0x00FFFFFF, 0, 1);

            fb_draw_round_card(w - 156, dy + 12, 136, 38, 10, 0x00E74C3C, 0x00341414, 0x00200C0C);
            fb_draw_text(w - 118, dy + 24, "POWER", 0x00FFFFFF, 0, 1);
        }
    }
}

static int g_power_menu;
static int g_sleeping;

static void draw_power_overlay(void)
{
    u32 w = fb_width(), h = fb_height();
    u32 mw = 520, mh = 360;
    u32 mx = (w > mw) ? (w - mw) / 2u : 20u;
    u32 my = (h > mh) ? (h - mh) / 2u : 40u;

    fb_draw_round_card(mx, my, mw, mh, 18, 0x0038BDF8, 0x000F1B2E, 0x0009111E);
    fb_draw_text(mx + 28, my + 24, "POWER & STANDBY MENU", 0x00FFFFFF, 0, 2);
    fb_draw_text(mx + 28, my + 52, "Power button short press = Sleep | Tap any option", 0x0094A3B8, 0, 1);

    fb_draw_round_card(mx + 28, my + 84, mw - 56, 56, 12, 0x006366F1, 0x001E2450, 0x00141838);
    fb_draw_text(mx + 50, my + 104, "SLEEP / SCREEN OFF  (Tap or Power to Wake)", 0x00E0E7FF, 0, 1);

    fb_draw_round_card(mx + 28, my + 152, mw - 56, 56, 12, 0x00F59E0B, 0x003B2808, 0x00261A04);
    fb_draw_text(mx + 50, my + 172, "REBOOT TABLET       (Hardware Restart)", 0x00FEF3C7, 0, 1);

    fb_draw_round_card(mx + 28, my + 220, mw - 56, 56, 12, 0x00EF4444, 0x003F1212, 0x00280A0A);
    fb_draw_text(mx + 50, my + 240, "POWER OFF           (Shut Down Completely)", 0x00FEE2E2, 0, 1);

    fb_draw_round_card(mx + 28, my + 288, mw - 56, 48, 12, 0x0064748B, 0x001E293B, 0x00131A26);
    fb_draw_text(mx + 190, my + 306, "CANCEL / RESUME", 0x00E2E8F0, 0, 1);
}

static void enter_sleep_mode(void)
{
    g_power_menu = 0;
    g_sleeping = 1;
    fb_cursor_update(0, 0, 0);
    fb_set_screen_power(0);
    pr_info("power: entered standby (screen off)\n");
}

static void wake_from_sleep(void)
{
    if (!g_sleeping) return;
    g_sleeping = 0;
    fb_set_screen_power(1);
    app_request_redraw();
    pr_info("power: woke from standby\n");
}

static void draw_current_screen(void)
{
    const struct srt_app *act = app_active();
    u16 mx = 0, my = 0;
    u8 mb = 0;
    int mact = 0;
    if (!g_menu_open || g_sleeping) {
        return;
    }
    fb_console_set_enabled(0);
    if (act && act->on_draw) {
        act->on_draw();
    } else {
        draw_home_launcher();
    }
    if (g_power_menu) {
        draw_power_overlay();
    }
    fb_present();
    input_get_mouse_state(&mx, &my, &mb, &mact);
    if (mact) {
        fb_cursor_update(mx, my, 1);
    }
}

void ui_menu_thread(void *arg)
{
    int prev_up = 0, prev_dn = 0, prev_win = 0, prev_pwr = 0;
    u32 pwr_down_ms = 0;
    int pwr_long_handled = 0;
    int prev_mouse_down = 0;
    struct input_event ev;
    (void)arg;

    /* Initialize modular app registry and register all built-in apps */
    app_mgr_init();
    app_display_register();
    app_emu_register();
    app_retro_register();
    app_desk_register();
    app_files_register();
    app_tools_register();
    app_ota_register();
    app_touchcal_register();
    app_paint_register();
    app_calc_register();
    app_studio_register();
    app_wifi_register();
    app_system_register();
    romdrop_init();

    /* Load persisted 4-point touch calibration if present on /srtos/touchcal.cfg */
    (void)touch_load_cal();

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
#ifdef PLATFORM_GPIO_BTN_POWER
    gpio_direction_input(PLATFORM_GPIO_BTN_POWER);
    prev_pwr = (gpio_get_value(PLATFORM_GPIO_BTN_POWER) == 0);
#endif

    app_request_redraw();

    for (;;) {
        int up = 0, dn = 0, win = 0, pwr = 0;
        u32 now = (u32)clock_uptime_ms();
        const struct srt_app *act = app_active();

#ifdef PLATFORM_GPIO_BTN_VOLUP
        up = (gpio_get_value(PLATFORM_GPIO_BTN_VOLUP) == 0);
        dn = (gpio_get_value(PLATFORM_GPIO_BTN_VOLDN) == 0);
        win = (gpio_get_value(PLATFORM_GPIO_BTN_WIN) == 1);
#endif
#ifdef PLATFORM_GPIO_BTN_POWER
        pwr = (gpio_get_value(PLATFORM_GPIO_BTN_POWER) == 0);
#endif

        /* Physical Power Button: short press toggles Sleep/Screen-Off, long press opens Power Menu */
        if (pwr && !prev_pwr) {
            pwr_down_ms = now;
            pwr_long_handled = 0;
        } else if (pwr && prev_pwr && !pwr_long_handled && (now - pwr_down_ms) >= 1200u) {
            pwr_long_handled = 1;
            if (g_sleeping) {
                wake_from_sleep();
            }
            g_menu_open = 1;
            g_power_menu = 1;
            app_request_redraw();
        } else if (!pwr && prev_pwr && !pwr_long_handled) {
            if (g_sleeping) {
                wake_from_sleep();
            } else if (g_power_menu) {
                g_power_menu = 0;
                app_request_redraw();
            } else {
                enter_sleep_mode();
            }
        }
        prev_pwr = pwr;

        /* Standby low-power wait loop (wakes instantly on touch, key, or button) */
        if (g_sleeping) {
            int wake = (up && !prev_up) || (dn && !prev_dn) || (win && !prev_win);
            while (input_poll(&ev)) {
                if ((ev.type == INPUT_TOUCH && ev.pressed) ||
                    (ev.type == INPUT_KEY && ev.pressed)) {
                    wake = 1;
                }
            }
            prev_up = up; prev_dn = dn; prev_win = win;
            if (wake) {
                wake_from_sleep();
            } else {
                msleep(60);
            }
            continue;
        }

        /* Hardware buttons */
        if ((up && !prev_up) || (dn && !prev_dn) || (win && !prev_win)) {
            u8 btn = (win && !prev_win) ? HW_BTN_WINDOWS
                     : (up && !prev_up) ? HW_BTN_VOL_UP : HW_BTN_VOL_DOWN;
            if (g_power_menu) {
                if (btn == HW_BTN_WINDOWS) {
                    g_power_menu = 0;
                    app_request_redraw();
                }
            } else if (!g_menu_open) {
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

        /* Smooth touch, USB mouse & keyboard input queue */
        while (input_poll(&ev)) {
            act = app_active();
            if (ev.type == INPUT_TOUCH || ev.type == INPUT_POINTER_MOVE) {
                int is_mouse = (ev.type == INPUT_POINTER_MOVE);
                int pressed = is_mouse ? (ev.pressed != 0) : (ev.pressed != 0);
                int is_click_release = is_mouse ? (!pressed && prev_mouse_down) : (!pressed);
                u8 gesture = is_mouse
                             ? (ev.mods ? TOUCH_GESTURE_LONG_PRESS
                                : (is_click_release ? TOUCH_GESTURE_TAP : TOUCH_GESTURE_NONE))
                             : ev.code;
                if (is_mouse) {
                    prev_mouse_down = pressed;
                    fb_cursor_update(ev.x, ev.y, 1);
                }
                if (g_power_menu) {
                    if (is_click_release) {
                        u32 w = fb_width(), h = fb_height();
                        u32 mw = 520, mh = 360;
                        u32 mx = (w > mw) ? (w - mw) / 2u : 20u;
                        u32 my = (h > mh) ? (h - mh) / 2u : 40u;
                        if (ui_hit_rect(ev.x, ev.y, mx + 28, my + 84, mw - 56, 56)) {
                            enter_sleep_mode();
                        } else if (ui_hit_rect(ev.x, ev.y, mx + 28, my + 152, mw - 56, 56)) {
                            reboot_now();
                        } else if (ui_hit_rect(ev.x, ev.y, mx + 28, my + 220, mw - 56, 56)) {
                            poweroff_now();
                        } else {
                            g_power_menu = 0;
                            app_request_redraw();
                        }
                    }
                    continue;
                }
                if (!g_menu_open) {
                    if (is_click_release) {
                        g_menu_open = 1;
                        app_return_home();
                    }
                } else if (act) {
                    if (act->on_touch && (!is_mouse || pressed || is_click_release || ev.mods)) {
                        act->on_touch(ev.x, ev.y, pressed, gesture);
                    }
                } else if (pressed) {
                    /* Live touch/mouse drag on bottom brightness bar */
                    u32 dy = fb_height() > 80 ? fb_height() - 62 : 0;
                    if (dy && ui_hit_rect(ev.x, ev.y, 24, dy + 18, 220, 36)) {
                        int pct = (int)(((u32)(ev.x - 24) * 100u) / 220u);
                        if (pct < 10) pct = 10;
                        if (pct > 100) pct = 100;
                        fb_set_backlight(pct);
                        app_request_redraw();
                    }
                } else if (is_click_release) {
                    u32 w = fb_width(), h = fb_height();
                    u32 dy = h > 80 ? h - 62 : 0;
                    /* Top-right Theme Switcher pill */
                    if (w > 640 && ui_hit_rect(ev.x, ev.y, w - 154, 14, 134, 40)) {
                        g_theme_idx = (g_theme_idx + 1) & 3;
                        app_request_redraw();
                    } else if (dy && ev.y >= dy) {
                        /* Bottom Windows-11 Style Live Taskbar */
                        if (ui_hit_rect(ev.x, ev.y, 260, dy + 12, 124, 38)) {
                            app_launch("files");
                        } else if (ui_hit_rect(ev.x, ev.y, 394, dy + 12, 124, 38)) {
                            app_launch("emu");
                        } else if (ui_hit_rect(ev.x, ev.y, 528, dy + 12, 118, 38)) {
                            app_launch("studio");
                        } else if (ui_hit_rect(ev.x, ev.y, 656, dy + 12, 132, 38)) {
                            app_launch("touchcal");
                        } else if (ui_hit_rect(ev.x, ev.y, 798, dy + 12, 124, 38)) {
                            app_launch("ota");
                        } else if (ui_hit_rect(ev.x, ev.y, 932, dy + 12, 120, 38)) {
                            g_menu_open = 0;
                            fb_console_set_enabled(1);
                            fb_console_clear();
                            printk("SurfaceRT_OS shell console active. Type 'menu' to return.\n");
                        } else if (w > 860 && ui_hit_rect(ev.x, ev.y, w - 304, dy + 12, 136, 38)) {
                            enter_sleep_mode();
                        } else if (w > 860 && ui_hit_rect(ev.x, ev.y, w - 156, dy + 12, 136, 38)) {
                            g_power_menu = 1;
                            app_request_redraw();
                        }
                    } else {
                        int i, cnt = app_count();
                        for (i = 0; i < cnt && i < 16; i++) {
                            u32 tx, ty, tw, tile_h;
                            compute_tile_rect(i, &tx, &ty, &tw, &tile_h);
                            if (ui_hit_rect(ev.x, ev.y, tx, ty, tw, tile_h)) {
                                const struct srt_app *pick = app_at(i);
                                g_sel = i;
                                if (pick) app_launch(pick->id);
                                break;
                            }
                        }
                    }
                }
            } else if (ev.type == INPUT_KEY && g_menu_open) {
                act = app_active();
                if (g_power_menu && ev.code == 0x29u && ev.pressed) {
                    g_power_menu = 0;
                    app_request_redraw();
                } else if (act && ev.code == 0x29u && ev.pressed) { /* ESC returns home */
                    app_return_home();
                } else if (act && act->on_key) {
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
                    } else if (ev.code == 0x51u && cnt > 0) { /* Down */
                        g_sel = (g_sel + 4) % cnt;
                        app_request_redraw();
                    } else if (ev.code == 0x52u && cnt > 0) { /* Up */
                        g_sel = (g_sel + cnt - (cnt >= 4 ? 4 : 1)) % cnt;
                        app_request_redraw();
                    } else if (ev.code == 0x2Bu) { /* Tab = switch theme */
                        g_theme_idx = (g_theme_idx + 1) & 3;
                        app_request_redraw();
                    }
                }
            }
        }

        /* Active app periodic tick (animations, Retro 60fps, Desk Clock) */
        act = app_active();
        if (g_menu_open && !g_power_menu && !g_sleeping && act && act->on_tick) {
            act->on_tick(now);
            fb_present();
        }

        if (g_menu_open && app_consume_redraw()) {
            draw_current_screen();
        }

        msleep(16); /* ~60 Hz responsive UI loop */
    }
}
