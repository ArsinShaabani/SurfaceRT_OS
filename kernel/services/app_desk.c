/*
 * SurfaceRT_OS - Touch Stream Deck + Smart Desk Hub (Modular App)
 *
 * Mode 0: 4x3 Touch Stream Deck (12 customizable macro pads -> UDP PC bridge)
 * Mode 1: Smart Desk Hub (Big RTC Clock + Surface 2 Thermal + Live PC CPU/RAM/GPU)
 */
#include <srtos/app.h>
#include <srtos/kernel.h>
#include <srtos/fb.h>
#include <srtos/input.h>
#include <srtos/clock.h>
#include <srtos/mm.h>
#include <srtos/net.h>
#include <srtos/srdp.h>
#include <srtos/string.h>

int disp_send_deck_action(u16 action_id, const char *label);
int disp_get_host_telemetry(struct srdp_host_telemetry *out, u32 *age_ms);
int thermal_read_mc(int *board_c, int *cpu_c);
u32 tegra_rtc_read(void);

struct deck_pad {
    u16 id;
    const char *label;
    const char *sub;
    u32 color;
};

static const struct deck_pad g_pads[12] = {
    { 1,  "PLAY/PAUSE", "Media",     0x002ECC71 },
    { 2,  "NEXT TRACK", "Media",     0x001ABC9C },
    { 3,  "VOL UP",     "Audio +",   0x003498DB },
    { 4,  "VOL DOWN",   "Audio -",   0x002980B9 },
    { 5,  "MUTE AUDIO", "Toggle",    0x00E74C3C },
    { 6,  "MIC MUTE",   "Call/Meet", 0x00C0392B },
    { 7,  "SCREENSHOT", "Win+Shift+S", 0x009B59B6 },
    { 8,  "TASK MGR",   "Ctrl+Sh+Esc", 0x008E44AD },
    { 9,  "TERMINAL",   "PowerShell",  0x0034495E },
    { 10, "BROWSER",    "Launch",    0x00E67E22 },
    { 11, "ALT + TAB",  "Switch",    0x00F39C12 },
    { 12, "LOCK PC",    "Win + L",   0x00D35400 },
};

static int g_tab; /* 0 = Stream Deck, 1 = Smart Desk Hub */
static int g_last_pad = -1;
static char g_feedback[64] = "Tap any pad to send command to PC";
static u32 g_last_refresh;

static void desk_enter(void)
{
    g_last_refresh = (u32)clock_uptime_ms();
}

static void desk_draw_tabs(void)
{
    fb_draw_box(32, 80, 220, 42,
                g_tab == 0 ? 0x0060E0FF : 0x002A3D54,
                g_tab == 0 ? 0x001A3B5C : 0x00101A26);
    fb_draw_text(52, 93, "STREAM DECK", 0x00FFFFFF, 0, 2);

    fb_draw_box(264, 80, 240, 42,
                g_tab == 1 ? 0x0060E0FF : 0x002A3D54,
                g_tab == 1 ? 0x001A3B5C : 0x00101A26);
    fb_draw_text(284, 93, "SMART DESK HUB", 0x00FFFFFF, 0, 2);
}

static void desk_draw(void)
{
    u32 w = fb_width(), h = fb_height();
    ui_draw_app_chrome("Stream Deck & Smart Desk Hub", g_feedback, 0x00E67E22,
                       "PC companion: py host/srdisplay/sender.py --host <ip> --touch-control");
    desk_draw_tabs();

    if (g_tab == 0) {
        /* 4x3 Stream Deck Pad Grid */
        u32 cols = 4, rows = 3;
        u32 pad_w = (w > 120) ? (w - 104) / cols : 160;
        u32 pad_h = (h > 300) ? (h - 240) / rows : 100;
        int i;
        if (pad_h > 150) pad_h = 150;
        for (i = 0; i < 12; i++) {
            u32 r = (u32)(i / 4), c = (u32)(i % 4);
            u32 px = 32 + c * (pad_w + 12);
            u32 py = 140 + r * (pad_h + 14);
            u32 fill = (i == g_last_pad) ? g_pads[i].color : 0x00142030;
            fb_draw_box(px, py, pad_w, pad_h, g_pads[i].color, fill);
            fb_fill_rect(px + 2, py + 2, pad_w - 4, 8, g_pads[i].color);
            fb_draw_text(px + 16, py + 28, g_pads[i].label, 0x00FFFFFF, 0, 2);
            fb_draw_text(px + 16, py + 58, g_pads[i].sub, 0x00B8CCE0, 0, 1);
        }
    } else {
        /* Smart Desk Hub: Clock + Surface 2 + Live PC Telemetry */
        char line[128];
        u32 sec = tegra_rtc_read();
        u32 hh = (sec / 3600u) % 24u;
        u32 mm = (sec / 60u) % 60u;
        u32 ss = sec % 60u;
        int bc = 0, cc = 0, tok = (thermal_read_mc(&bc, &cc) == 0);
        struct srdp_host_telemetry t;
        u32 age = 0;

        /* Big Clock Card */
        fb_draw_box(32, 144, w > 96 ? w - 64 : 600, 130, 0x003498DB, 0x00101D2E);
        snprintf(line, sizeof(line), "%02u:%02u:%02u", hh, mm, ss);
        fb_draw_text(64, 168, line, 0x0060E0FF, 0, 5);
        snprintf(line, sizeof(line), "Surface 2 Uptime: %llu min | Backlight: %d%%",
                 clock_uptime_ms() / 60000ull, fb_get_backlight());
        fb_draw_text(64, 240, line, 0x00B0C8E0, 0, 2);

        /* Surface 2 Local Telemetry Card */
        fb_draw_box(32, 294, (w > 96 ? (w - 80) / 2 : 300), 210, 0x002ECC71, 0x00101E20);
        fb_draw_text(52, 312, "SURFACE 2 (TEGRA 4)", 0x0050F090, 0, 2);
        if (tok) {
            snprintf(line, sizeof(line), "CPU Die: %d C | Board: %d C", cc, bc);
        } else {
            snprintf(line, sizeof(line), "Thermal: NCT1008 standby");
        }
        fb_draw_text(52, 352, line, 0x00FFFFFF, 0, 2);
        snprintf(line, sizeof(line), "Free RAM: %u MiB",
                 pmm_free_page_count() * 4u / 1024u);
        fb_draw_text(52, 388, line, 0x00C8E0F0, 0, 2);
        fb_draw_text(52, 428, "Brightness (tap bar):", 0x0090B0C8, 0, 1);
        fb_draw_bar(52, 448, 280, 26, fb_get_backlight(), 0x003498DB, 0x001A2838);

        /* Connected PC Telemetry Card */
        {
            u32 rx = 48 + (w > 96 ? (w - 80) / 2 : 300);
            u32 rw = (w > 96 ? (w - 80) / 2 : 300);
            fb_draw_box(rx, 294, rw, 210, 0x00E67E22, 0x001E1610);
            fb_draw_text(rx + 20, 312, "CONNECTED PC TELEMETRY", 0x00FFB060, 0, 2);
            if (disp_get_host_telemetry(&t, &age) == 0 && age < 15000u) {
                snprintf(line, sizeof(line), "Host: %s", t.host_name[0] ? t.host_name : "PC");
                fb_draw_text(rx + 20, 348, line, 0x00FFFFFF, 0, 2);
                snprintf(line, sizeof(line), "CPU %u%% | RAM %u%% | GPU %u C",
                         t.cpu_pct, t.ram_pct, t.gpu_temp_c);
                fb_draw_text(rx + 20, 384, line, 0x00FFE0B0, 0, 2);
                fb_draw_bar(rx + 20, 420, 260, 18, t.cpu_pct, 0x00E67E22, 0x00281E14);
                fb_draw_bar(rx + 20, 448, 260, 18, t.ram_pct, 0x003498DB, 0x0014202C);
            } else {
                fb_draw_text(rx + 20, 360, "Waiting for PC telemetry...", 0x00C8B8A0, 0, 2);
                fb_draw_text(rx + 20, 396, "Run sender.py --host <ip>", 0x0090A0B0, 0, 1);
            }
        }
    }
}

static void desk_touch(u16 x, u16 y, int pressed, u8 gesture)
{
    u32 w = fb_width(), h = fb_height();
    if (gesture == TOUCH_GESTURE_EDGE_BACK ||
        (!pressed && ui_hit_rect(x, y, 12, 12, 112, 40))) {
        app_return_home();
        return;
    }
    if (!pressed && ui_hit_rect(x, y, 32, 80, 220, 42)) {
        g_tab = 0; app_request_redraw(); return;
    }
    if (!pressed && ui_hit_rect(x, y, 264, 80, 240, 42)) {
        g_tab = 1; app_request_redraw(); return;
    }

    if (g_tab == 0 && !pressed) {
        u32 cols = 4, rows = 3;
        u32 pad_w = (w > 120) ? (w - 104) / cols : 160;
        u32 pad_h = (h > 300) ? (h - 240) / rows : 100;
        int i;
        if (pad_h > 150) pad_h = 150;
        for (i = 0; i < 12; i++) {
            u32 r = (u32)(i / 4), c = (u32)(i % 4);
            u32 px = 32 + c * (pad_w + 12);
            u32 py = 140 + r * (pad_h + 14);
            if (ui_hit_rect(x, y, px, py, pad_w, pad_h)) {
                g_last_pad = i;
                (void)disp_send_deck_action(g_pads[i].id, g_pads[i].label);
                snprintf(g_feedback, sizeof(g_feedback), "Sent Deck Action #%u: %s",
                         g_pads[i].id, g_pads[i].label);
                app_request_redraw();
                return;
            }
        }
    } else if (g_tab == 1 && pressed && ui_hit_rect(x, y, 52, 440, 280, 40)) {
        int pct = (int)(((u32)(x - 52) * 100u) / 280u);
        if (pct < 10) pct = 10;
        if (pct > 100) pct = 100;
        fb_set_backlight(pct);
        app_request_redraw();
    }
}

static void desk_tick(u32 now_ms)
{
    if (g_tab == 1 && (u32)(now_ms - g_last_refresh) >= 1000u) {
        g_last_refresh = now_ms;
        app_request_redraw();
    }
}

static void desk_button(u8 hw_btn)
{
    if (hw_btn == HW_BTN_VOL_UP || hw_btn == HW_BTN_VOL_DOWN) {
        g_tab = !g_tab;
        app_request_redraw();
    } else if (hw_btn == HW_BTN_WINDOWS) {
        app_return_home();
    }
}

static const struct srt_app g_app_desk = {
    .id = "desk",
    .title = "Stream Deck & Desk Hub",
    .subtitle = "12 PC Macro Pads + Live Clock",
    .badge = "DECK",
    .accent = 0x00E67E22,
    .on_enter = desk_enter,
    .on_draw = desk_draw,
    .on_touch = desk_touch,
    .on_button = desk_button,
    .on_tick = desk_tick,
};

void app_desk_register(void)
{
    app_register(&g_app_desk);
}
