/*
 * SurfaceRT_OS - serial & framebuffer shell
 */
#include <srtos/kernel.h>
#include <srtos/console.h>
#include <srtos/sched.h>
#include <srtos/mm.h>
#include <srtos/clock.h>
#include <srtos/string.h>
#include <srtos/vfs.h>
#include <srtos/fs.h>
#include <srtos/block.h>
#include <srtos/net.h>
#include <srtos/wlan.h>
#include <srtos/fb.h>
#include <srtos/svc.h>
#include <srtos/gpio.h>
#include <srtos/i2c.h>
#include <srtos/pmic.h>
#include <srtos/arch.h>
#include <srtos/platform.h>
#include <srtos/driver.h>
#include <srtos/srdp.h>
#include <srtos/soc.h>

#define LINE_MAX 128
#define ARGS_MAX 8

typedef int (*cmd_fn)(int argc, char **argv);

struct command {
    const char *name;
    const char *help;
    cmd_fn fn;
};

int installer_run(const char *source, int partition);
void shell_feed_char(char c);
int shell_feed_read(char *c);
int thermal_read_mc(int *board_c, int *cpu_c);
u32 tegra_chip_id(void);
u32 tegra_rtc_read(void);
void disp_show_idle(void);
void ui_menu_open(void);
int selftest_run_all(int verbose);

extern const struct command __shell_commands_start[];

static int cmd_help(int argc, char **argv)
{
    const struct command *cmds = __shell_commands_start;
    (void)argc;
    (void)argv;
    printk("commands:\n");
    for (; cmds->name; cmds++) {
        printk("  %-11s %s\n", cmds->name, cmds->help);
    }
    return 0;
}

static int cmd_uname(int argc, char **argv)
{
    (void)argc;
    (void)argv;
    printk("%s %s (%s)\n", SRTOS_NAME, SRTOS_VERSION, SRTOS_CODENAME);
    printk("board: %s, %s, %d x %s (1 core online)\n", SRTOS_BOARD_NAME,
           SRTOS_SOC_NAME, PLATFORM_CPU_CORES, PLATFORM_CPU_NAME);
    printk("build: %s %s\n", __DATE__, __TIME__);
    return 0;
}

static int cmd_sysinfo(int argc, char **argv)
{
    int bc = 0, cc = 0;
    (void)argc;
    (void)argv;
    cmd_uname(0, 0);
    platform_dump();
    pmm_dump_stats();
    clock_dump();
    if (thermal_read_mc(&bc, &cc) == 0) {
        printk("thermal: board %d C, cpu die %d C\n", bc, cc);
    }
    printk("rtc: tegra=%u s | backlight=%d%%\n", tegra_rtc_read(),
           fb_get_backlight());
    pmic_dump();
    return 0;
}

static int cmd_mem(int argc, char **argv)
{
    size_t used, peak, total;
    (void)argc;
    (void)argv;
    pmm_dump_stats();
    heap_stats(&used, &peak, &total);
    printk("heap: %u used, %u peak, %u total bytes\n", (u32)used, (u32)peak,
           (u32)total);
    return 0;
}

static int cmd_ps(int argc, char **argv)
{
    (void)argc;
    (void)argv;
    sched_dump();
    return 0;
}

static int cmd_ls(int argc, char **argv)
{
    vfs_list(argc > 1 ? argv[1] : "/");
    return 0;
}

static int cmd_cat(int argc, char **argv)
{
    char buf[512];
    u32 len = 0;
    int r;
    if (argc < 2) {
        printk("usage: cat <file>\n");
        return -1;
    }
    r = vfs_read_file(argv[1], buf, sizeof(buf) - 1, &len);
    if (r != 0) {
        printk("cat: %s: error %d\n", argv[1], r);
        return -1;
    }
    buf[len] = 0;
    printk("%s\n", buf);
    return 0;
}

static int cmd_hexdump(int argc, char **argv)
{
    u8 buf[256];
    u32 len = 0, max = 128, i;
    int r;
    if (argc < 2) {
        printk("usage: hexdump <file> [bytes<=256]\n");
        return -1;
    }
    if (argc >= 3) {
        max = (u32)strtoul(argv[2], 0, 0);
        if (max > sizeof(buf)) {
            max = sizeof(buf);
        }
    }
    r = vfs_read_file(argv[1], buf, max, &len);
    if (r != 0) {
        printk("hexdump: %s: error %d\n", argv[1], r);
        return -1;
    }
    for (i = 0; i < len; i += 16) {
        u32 j;
        printk("%04x: ", i);
        for (j = 0; j < 16; j++) {
            if (i + j < len) {
                printk("%02x ", buf[i + j]);
            } else {
                printk("   ");
            }
        }
        printk(" ");
        for (j = 0; j < 16 && i + j < len; j++) {
            char c = (char)buf[i + j];
            printk("%c", (c >= 32 && c < 127) ? c : '.');
        }
        printk("\n");
    }
    return 0;
}

static int cmd_net(int argc, char **argv)
{
    if (argc >= 2 && !strcmp(argv[1], "ip")) {
        struct net_device *nd = net_default_dev();
        if (!nd || argc < 3) {
            printk("usage: net ip <a.b.c.d> [mask] [gw]\n");
            return -1;
        }
        net_set_ip(nd, ip_from_str(argv[2]),
                   argc > 3 ? ip_from_str(argv[3])
                            : NET_IPV4_ADDR(255, 255, 255, 0),
                   argc > 4 ? ip_from_str(argv[4]) : 0);
        return 0;
    }
    if (argc >= 2 && !strcmp(argv[1], "dhcp")) {
        dhcp_start(net_default_dev());
        return 0;
    }
    net_dump();
    return 0;
}

static int cmd_wifi(int argc, char **argv)
{
    if (argc >= 2 && !strcmp(argv[1], "scan")) {
        struct wlan_bss bss[WLAN_MAX_BSS];
        int n = wlan_scan(bss, WLAN_MAX_BSS), i;
        if (n < 0) {
            printk("wifi: radio/firmware not ready (run 'wifi reload' or check /firmware)\n");
            return -1;
        }
        printk("wifi: %d network(s) found:\n", n);
        for (i = 0; i < n; i++) {
            printk("  %-24s ch=%-2u rssi=%4d dBm  %s\n",
                   bss[i].ssid[0] ? bss[i].ssid : "<hidden>", bss[i].channel,
                   bss[i].rssi,
                   bss[i].security == WLAN_SEC_WPA2_PSK ? "WPA2-PSK"
                   : (bss[i].security == WLAN_SEC_WEP ? "WEP" : "OPEN"));
        }
        return 0;
    }
    if (argc >= 3 && !strcmp(argv[1], "connect")) {
        return wlan_connect(argv[2], argc > 3 ? argv[3] : "");
    }
    if (argc >= 2 && !strcmp(argv[1], "disconnect")) {
        return wlan_disconnect();
    }
    if (argc >= 2 && !strcmp(argv[1], "reload")) {
        return wlan_reload();
    }
    wlan_dump();
    printk("usage: wifi [status|scan|connect <ssid> [pass]|disconnect|reload]\n");
    return 0;
}

static int cmd_ping(int argc, char **argv)
{
    u32 ip;
    int count = 3, i;
    char ip_s[16];
    if (argc < 2) {
        printk("usage: ping <a.b.c.d> [count]\n");
        return -1;
    }
    ip = ip_from_str(argv[1]);
    if (argc >= 3) {
        count = atoi(argv[2]);
        if (count < 1) count = 1;
        if (count > 10) count = 10;
    }
    printk("PING %s:\n", ip_to_str(ip, ip_s));
    for (i = 0; i < count; i++) {
        int rtt = icmp_ping(ip, 1000);
        if (rtt >= 0) {
            printk("  reply from %s: seq=%d time=%d ms\n", ip_s, i + 1, rtt);
        } else {
            printk("  request timed out (seq=%d)\n", i + 1);
        }
    }
    return 0;
}

static int cmd_disp(int argc, char **argv)
{
    char buf[256];
    if (argc >= 2 && !strcmp(argv[1], "start")) {
        return disp_service_start(argc > 2 ? (u16)strtoul(argv[2], 0, 10)
                                           : SRDP_CTRL_PORT);
    }
    if (argc >= 2 && !strcmp(argv[1], "stop")) {
        return disp_service_stop();
    }
    if (argc >= 2 && !strcmp(argv[1], "idle")) {
        disp_show_idle();
        return 0;
    }
    if (argc >= 2 && !strcmp(argv[1], "test")) {
        fb_clear(0x00203040);
        fb_draw_text(40, 40, "SRTOS display test", 0x00FFFFFF, 0, 3);
        for (int i = 0; i < 16; i++) {
            fb_fill_rect(40 + i * 40, 100, 36, 60,
                         FB_RGB(i * 16, 255 - i * 16, 128));
        }
        return 0;
    }
    disp_service_status(buf, sizeof(buf));
    printk("disp: %s\n", buf);
    printk("usage: disp [start|stop|idle|status|test] [port]\n");
    return 0;
}

static int cmd_svc(int argc, char **argv)
{
    if (argc >= 2 && !strcmp(argv[1], "load-all")) {
        int n = svc_load_all();
        printk("svc: %d module(s) loaded\n", n);
        return 0;
    }
    if (argc >= 3 && !strcmp(argv[1], "load")) {
        return svc_load_module(argv[2]);
    }
    if (argc >= 3 && !strcmp(argv[1], "unload")) {
        return svc_unload_module(argv[2]);
    }
    if (argc >= 3 && !strcmp(argv[1], "start")) {
        return svc_start(argv[2]);
    }
    svc_list();
    return 0;
}

static int cmd_blk(int argc, char **argv)
{
    (void)argc;
    (void)argv;
    block_dump();
    part_dump();
    return 0;
}

static int cmd_gpio(int argc, char **argv)
{
    if (argc >= 3 && !strcmp(argv[1], "get")) {
        printk("gpio %d = %d\n", atoi(argv[2]), gpio_get_value(atoi(argv[2])));
        return 0;
    }
    if (argc >= 4 && !strcmp(argv[1], "set")) {
        gpio_direction_output(atoi(argv[2]), atoi(argv[3]));
        return 0;
    }
    gpio_dump();
    return 0;
}

static int cmd_buttons(int argc, char **argv)
{
    (void)argc;
    (void)argv;
    buttons_poll_dump();
    return 0;
}

static int cmd_i2c(int argc, char **argv)
{
    if (argc >= 3 && !strcmp(argv[1], "scan")) {
        return i2c_scan(atoi(argv[2])) >= 0 ? 0 : -1;
    }
    if (argc >= 5 && !strcmp(argv[1], "read")) {
        u8 v = 0;
        int r = i2c_read_reg(atoi(argv[2]), (u8)strtoul(argv[3], 0, 0),
                             (u8)strtoul(argv[4], 0, 0), &v);
        printk("i2c: %s value 0x%02x\n", r == 0 ? "ok" : "error", v);
        return 0;
    }
    i2c_dump();
    return 0;
}

static int cmd_temp(int argc, char **argv)
{
    int bc = 0, cc = 0;
    (void)argc;
    (void)argv;
    if (thermal_read_mc(&bc, &cc) == 0) {
        printk("thermal: board=%d C, cpu_die=%d C\n", bc, cc);
    } else {
        printk("thermal: NCT1008 unavailable on %s\n", SRTOS_BOARD_NAME);
    }
    printk("rtc: %u s\n", tegra_rtc_read());
    return 0;
}

static int cmd_backlight(int argc, char **argv)
{
    if (argc >= 2) {
        int pct = atoi(argv[1]);
        if (fb_set_backlight(pct) == 0) {
            printk("backlight: %d%%\n", fb_get_backlight());
            return 0;
        }
        printk("backlight: PWM0 unavailable\n");
        return -1;
    }
    printk("backlight: %d%% (usage: backlight <5..100>)\n", fb_get_backlight());
    return 0;
}

static int cmd_peek(int argc, char **argv)
{
    uptr addr;
    u32 words = 4, i;
    if (argc < 2) {
        printk("usage: peek <hex_addr> [words<=16]\n");
        return -1;
    }
    addr = (uptr)strtoul(argv[1], 0, 16) & ~3u;
    if (argc >= 3) {
        words = (u32)strtoul(argv[2], 0, 0);
        if (words > 16) words = 16;
    }
    for (i = 0; i < words; i++) {
        if ((i & 3u) == 0) {
            printk("%08x:", (u32)(addr + i * 4u));
        }
        printk(" %08x", readl(addr + i * 4u));
        if ((i & 3u) == 3u || i + 1 == words) {
            printk("\n");
        }
    }
    return 0;
}

static int cmd_poke(int argc, char **argv)
{
    uptr addr;
    u32 val;
    if (argc < 3) {
        printk("usage: poke <hex_addr> <hex_val>\n");
        return -1;
    }
    addr = (uptr)strtoul(argv[1], 0, 16) & ~3u;
    val = (u32)strtoul(argv[2], 0, 16);
    writel(val, addr);
    printk("0x%08x <- 0x%08x\n", (u32)addr, val);
    return 0;
}

static int cmd_fb(int argc, char **argv)
{
    (void)argc;
    (void)argv;
    printk("fb: %ux%u %s, %u bpp, stride %u\n", fb_width(), fb_height(),
           fb_get()->format == SRT_FB_BGRX ? "BGRX" : "RGBX", fb_get()->bpp,
           fb_stride());
    return 0;
}

static int cmd_log(int argc, char **argv)
{
    if (argc >= 2) {
        log_set_level(atoi(argv[1]));
    }
    printk("loglevel: %d (0=emerg .. 8=trace)\n", log_get_level());
    return 0;
}

static int cmd_dmesg(int argc, char **argv)
{
    (void)argc;
    (void)argv;
    dmesg_dump();
    return 0;
}

static int cmd_selftest(int argc, char **argv)
{
    (void)argc;
    (void)argv;
    return selftest_run_all(1) == 0 ? 0 : -1;
}

static int cmd_menu(int argc, char **argv)
{
    (void)argc;
    (void)argv;
    ui_menu_open();
    return 0;
}

static int cmd_clear(int argc, char **argv)
{
    (void)argc;
    (void)argv;
    fb_console_clear();
    return 0;
}

static int cmd_drivers(int argc, char **argv)
{
    (void)argc;
    (void)argv;
    driver_dump();
    mmu_dump();
    return 0;
}

static int cmd_boot(int argc, char **argv)
{
    char buf[16];
    u32 len = 0;

    if (argc < 2) {
        char current[16] = "srtos";
        if (vfs_read_file("/srtos/default", current, sizeof(current) - 1,
                          &len) == 0) {
            current[len] = 0;
        }
        printk("next boot: %s   (usage: boot srtos|windows)\n", current);
        return 0;
    }
    memset(buf, 0, sizeof(buf));
    if (!strcasecmp(argv[1], "windows")) {
        strlcpy(buf, "windows", sizeof(buf));
    } else if (!strcasecmp(argv[1], "srtos")) {
        strlcpy(buf, "srtos", sizeof(buf));
    } else {
        printk("boot: unknown target %s (srtos|windows)\n", argv[1]);
        return -1;
    }
    if (vfs_write_file("/srtos/default", buf, sizeof(buf)) != 0) {
        printk("boot: cannot write /srtos/default - is the ESP mounted?\n");
        return -1;
    }
    printk("boot: next boot -> %s (reboot to apply)\n", buf);
    return 0;
}

static int cmd_install(int argc, char **argv)
{
    int part = 0;
    const char *src = "/install/srtos-disk.img";
    if (argc >= 2) {
        src = argv[1];
    }
    if (argc >= 3) {
        part = atoi(argv[2]);
    }
    printk("install: writing SRTOS image to internal eMMC...\n");
    return installer_run(src, part);
}

static int cmd_reboot(int argc, char **argv)
{
    (void)argc;
    (void)argv;
    reboot_now();
}

static int cmd_poweroff(int argc, char **argv)
{
    (void)argc;
    (void)argv;
    poweroff_now();
}

static int cmd_clock(int argc, char **argv)
{
    (void)argc;
    (void)argv;
    clock_dump();
    return 0;
}

static int cmd_platform(int argc, char **argv)
{
    (void)argc;
    (void)argv;
    platform_dump();
    return 0;
}

static int cmd_restorewin(int argc, char **argv)
{
    extern int sys_restore_windows_boot(char *msg, size_t cap);
    char msg[112];
    int rc;
    (void)argc; (void)argv;
    rc = sys_restore_windows_boot(msg, sizeof(msg));
    printk("%s\n", msg);
    return rc;
}

static int cmd_wipeemmc(int argc, char **argv)
{
    extern int sys_wipe_emmc(int full_zero, char *msg, size_t cap);
    char msg[112];
    int full = 0, rc;
    if (argc < 2 || (strcmp(argv[1], "quick") != 0 && strcmp(argv[1], "full") != 0)) {
        printk("usage: wipeemmc quick   (clear MBR + primary/backup GPT in 1s)\n");
        printk("       wipeemmc full    (zero EVERY sector of internal eMMC)\n");
        return -1;
    }
    full = (strcmp(argv[1], "full") == 0);
    rc = sys_wipe_emmc(full, msg, sizeof(msg));
    printk("%s\n", msg);
    return rc;
}

#define CMD(name, help) { #name, help, cmd_##name }

const struct command __shell_commands_start[] __section(".shell_cmds") = {
    CMD(help,      "list commands"),
    CMD(uname,     "kernel version and build"),
    CMD(sysinfo,   "complete Surface 2 / Tegra hardware summary"),
    CMD(mem,       "physical and heap memory"),
    CMD(ps,        "list kernel threads"),
    CMD(ls,        "list a directory"),
    CMD(cat,       "print a file"),
    CMD(hexdump,   "hex dump a file"),
    CMD(net,       "network status / net ip / net dhcp"),
    CMD(wifi,      "Wi-Fi (status|scan|connect <ssid> [pass]|disconnect|reload)"),
    CMD(ping,      "send ICMP echo request"),
    CMD(disp,      "wireless display sink (start|stop|idle|status|test)"),
    CMD(svc,       "services and loadable modules"),
    CMD(blk,       "block devices and partitions"),
    CMD(gpio,      "gpio status / get / set"),
    CMD(buttons,   "read Surface 2 physical buttons & Hall sensor"),
    CMD(i2c,       "i2c status / i2c scan <bus> / i2c read"),
    CMD(temp,      "NCT1008 board/CPU temperature and Tegra RTC"),
    CMD(backlight, "get/set PWM0 backlight brightness (5..100)"),
    CMD(peek,      "read 32-bit physical address (hex)"),
    CMD(poke,      "write 32-bit physical address (hex)"),
    CMD(fb,        "framebuffer info"),
    CMD(clear,     "clear framebuffer console"),
    CMD(menu,      "open on-screen button-driven Control Center"),
    CMD(dmesg,     "dump kernel boot log ring buffer"),
    CMD(selftest,  "run on-device heap/timer/loopback/SRDP checks"),
    CMD(log,       "get/set the log level"),
    CMD(drivers,   "driver and mmu summary"),
    CMD(install,   "install SRTOS to the internal eMMC"),
    CMD(restorewin,"restore original Windows RT bootmgfw.efi on eMMC"),
    CMD(wipeemmc,  "zero internal eMMC (wipeemmc quick | wipeemmc full)"),
    CMD(boot,      "choose the next boot target (srtos|windows)"),
    CMD(clock,     "timers and uptime"),
    CMD(platform,  "platform summary"),
    CMD(reboot,    "reboot the tablet"),
    CMD(poweroff,  "power off the tablet"),
    { 0, 0, 0 }
};

static void prompt(void)
{
    printk("srtos> ");
}

static int run_line(char *line)
{
    char *argv[ARGS_MAX];
    int argc = 0;
    char *p = line;
    const struct command *c;

    while (*p && argc < ARGS_MAX) {
        while (*p == ' ' || *p == '\t') {
            p++;
        }
        if (!*p) {
            break;
        }
        argv[argc++] = p;
        while (*p && *p != ' ' && *p != '\t') {
            p++;
        }
        if (*p) {
            *p++ = 0;
        }
    }
    if (!argc) {
        return 0;
    }
    for (c = __shell_commands_start; c->name; c++) {
        if (!strcmp(c->name, argv[0])) {
            int r;
            printk("\n");
            r = c->fn(argc, argv);
            if (r != 0) {
                printk("[%s returned %d]\n", c->name, r);
            }
            return 0;
        }
    }
    printk("srtos: %s: command not found (try 'help')\n", argv[0]);
    return -1;
}

void shell_thread_main(void *arg)
{
    char line[LINE_MAX];
    u32 len = 0;

    (void)arg;
    printk("\nSurfaceRT_OS shell ready - type 'help' or press Vol-Up/Down for menu.\n");
    prompt();

    for (;;) {
        char ch;
        if (!shell_feed_read(&ch) && console_read(&ch, 1) != 1) {
            msleep(20);
            continue;
        }
        if (ch == '\r' || ch == '\n') {
            line[len] = 0;
            printk("\n");
            if (len) {
                run_line(line);
            }
            len = 0;
            prompt();
        } else if (ch == 8 || ch == 127) {
            if (len) {
                len--;
                printk("\b \b");
            }
        } else if (ch >= 32 && ch < 127 && len + 1 < sizeof(line)) {
            line[len++] = ch;
            printk("%c", ch);
        }
    }
}

/* ------------------------------------------------- keyboard injection ------ */
#define FEED_SIZE 64

static volatile u32 feed_head, feed_tail;
static char feed_buf[FEED_SIZE];

void shell_feed_char(char c)
{
    u32 next = (feed_head + 1u) % FEED_SIZE;
    if (next == feed_tail) {
        return;
    }
    feed_buf[feed_head] = c;
    feed_head = next;
}

int shell_feed_read(char *c)
{
    if (feed_tail == feed_head) {
        return 0;
    }
    *c = feed_buf[feed_tail];
    feed_tail = (feed_tail + 1u) % FEED_SIZE;
    return 1;
}
