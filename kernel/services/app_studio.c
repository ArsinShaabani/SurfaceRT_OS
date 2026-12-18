/*
 * SurfaceRT_OS - Creative Studio (4-in-1 Multimedia & Productivity Suite)
 *
 *   Tab 0: Synth & Touch Piano (12-key C4..C5 piano, waveform oscilloscope, demo melody)
 *   Tab 1: Code & Config Editor (with Global On-Screen Touch Keyboard + VFS Save)
 *   Tab 2: BMP Image Gallery & Dark-Mode E-Book Reader
 *   Tab 3: Always-On Smart Desk Clock & 25-Min Pomodoro Focus Timer
 */
#include <srtos/app.h>
#include <srtos/osk.h>
#include <srtos/input.h>
#include <srtos/fb.h>
#include <srtos/audio.h>
#include <srtos/vfs.h>
#include <srtos/clock.h>
#include <srtos/mm.h>
#include <srtos/kernel.h>
#include <srtos/string.h>

int thermal_read_mc(int *board_c, int *cpu_c);
u32 tegra_rtc_read(void);

enum studio_tab {
    ST_PIANO  = 0,
    ST_EDITOR = 1,
    ST_READER = 2,
    ST_CLOCK  = 3,
};

static enum studio_tab g_tab = ST_PIANO;

/* Tab 0: Piano & Synth */
static u8 g_wave = AUDIO_WAVE_SQUARE;
static int g_last_note = -1;
static u32 g_last_freq = 440;
static s16 g_scope_pcm[128];
static const u32 g_white_hz[8] = { 262, 294, 330, 349, 392, 440, 494, 523 };
static const char *g_white_lbl[8] = { "C4", "D4", "E4", "F4", "G4", "A4", "B4", "C5" };
static const u32 g_black_hz[5] = { 277, 311, 370, 415, 466 };
static const int g_black_pos[5] = { 0, 1, 3, 4, 5 };

/* Tab 1: Code & Config Editor + On-Screen Keyboard */
static struct osk_state g_osk;
static char g_ed_buf[2048] = "# SurfaceRT_OS v4.0 Notes\nTap [KEYBOARD] to type without Type Cover!\n";
static u32 g_ed_len = 66;
static char g_ed_path[64] = "/NOTES.TXT";
static char g_ed_status[80] = "Editor Ready - tap [KEYBOARD] or use Type Cover";

/* Tab 2: Gallery / E-Book Reader */
static char g_rd_buf[4096];
static u32 g_rd_len = 0;
static int g_rd_page = 0;
static int g_rd_file_idx = 0;
static const char *g_rd_files[4] = {
    "/ROMS/README.TXT",
    "/SRTOS/BOOT.CFG",
    "/SRTOS/VERSION",
    "/NOTES.TXT",
};

/* Tab 3: Smart Desk Clock & Pomodoro */
static int g_pomo_running = 0;
static int g_pomo_secs = 25 * 60;
static u32 g_pomo_last_ms = 0;
static u32 g_clock_last_draw = 0;

static void ed_load_file(const char *path)
{
    u32 got = 0;
    strlcpy(g_ed_path, path, sizeof(g_ed_path));
    if (vfs_read_file(path, g_ed_buf, sizeof(g_ed_buf) - 1, &got) == 0) {
        g_ed_buf[got] = 0;
        g_ed_len = got;
        snprintf(g_ed_status, sizeof(g_ed_status), "Loaded %s (%u B)", path, got);
    } else {
        snprintf(g_ed_buf, sizeof(g_ed_buf), "# New file: %s\n", path);
        g_ed_len = (u32)strlen(g_ed_buf);
        snprintf(g_ed_status, sizeof(g_ed_status), "New buffer for %s", path);
    }
}

static void rd_load_selected(void)
{
    u32 got = 0;
    g_rd_page = 0;
    if (vfs_read_file(g_rd_files[g_rd_file_idx], g_rd_buf, sizeof(g_rd_buf) - 1, &got) == 0) {
        g_rd_buf[got] = 0;
        g_rd_len = got;
    } else {
        snprintf(g_rd_buf, sizeof(g_rd_buf),
                 "SurfaceRT_OS E-Book & Document Reader\n\n"
                 "File %s is not created yet.\n"
                 "Create /NOTES.TXT in the Code Editor tab or copy .TXT/.BMP files to USB!",
                 g_rd_files[g_rd_file_idx]);
        g_rd_len = (u32)strlen(g_rd_buf);
    }
}

static void play_note(u32 hz, int idx)
{
    g_last_note = idx;
    g_last_freq = hz;
    audio_synth_tone(g_scope_pcm, 128, hz, 22050, g_wave, 85);
    audio_play_tone(hz, 160, g_wave);
}

static void draw_tabs(void)
{
    static const char *lbl[4] = { "1. SYNTH PIANO", "2. CODE EDITOR", "3. E-BOOK READER", "4. DESK CLOCK" };
    static const u32 col[4] = { 0x00EC4899, 0x0038BDF8, 0x00F59E0B, 0x0010B981 };
    for (int i = 0; i < 4; i++) {
        u32 tx = 32u + (u32)i * 236u;
        int act = ((int)g_tab == i);
        fb_draw_round_card(tx, 78, 224, 44, 10, act ? col[i] : 0x0026364E,
                           act ? 0x001F324E : 0x00121C2E, 0x000B111E);
        fb_draw_text(tx + 16, 92, lbl[i], act ? 0x00FFFFFF : 0x0094A3B8, 0, 2);
    }
}

static void draw_piano(u32 w, u32 h)
{
    /* Waveform selector + Oscilloscope */
    static const char *wn[3] = { "SQUARE", "TRIANGLE", "NOISE" };
    for (int i = 0; i < 3; i++) {
        u32 bx = 32u + (u32)i * 170u;
        fb_draw_round_card(bx, 138, 158, 44, 10,
                           (g_wave == (u8)i) ? 0x00EC4899 : 0x002A3B54,
                           0x00182438, 0x00101826);
        fb_draw_text(bx + 20, 152, wn[i], 0x00FFFFFF, 0, 2);
    }
    fb_draw_round_card(554, 138, 220, 44, 10, 0x0010B981, 0x00143026, 0x000D201A);
    fb_draw_text(576, 152, "PLAY MELODY", 0x00FFFFFF, 0, 2);

    /* Live PCM Waveform Oscilloscope */
    u32 sw = (w > 120) ? (w - 64) : 400;
    fb_draw_round_card(32, 198, sw, 170, 14, 0x0038BDF8, 0x000A101E, 0x00060A12);
    char info[80];
    snprintf(info, sizeof(info), "OSC: %u Hz | WAVE: %s | PCM SYNTH ACTIVE",
             g_last_freq, wn[g_wave % 3]);
    fb_draw_text(52, 212, info, 0x0038BDF8, 0, 2);

    int mid_y = 294;
    for (int i = 0; i < 127; i++) {
        int x0 = 56 + (i * (int)(sw - 48)) / 128;
        int x1 = 56 + ((i + 1) * (int)(sw - 48)) / 128;
        int y0 = mid_y - ((int)g_scope_pcm[i] * 54) / 18000;
        int y1 = mid_y - ((int)g_scope_pcm[i + 1] * 54) / 18000;
        fb_draw_line(x0, y0, x1, y1, 0x00EC4899);
    }

    /* 8 White Piano Keys + 5 Black Sharps */
    u32 py = 392;
    u32 ph = (h > 470) ? (h - py - 68) : 220;
    if (ph > 380) ph = 380;
    u32 kw = (sw - 28) / 8u;
    for (int i = 0; i < 8; i++) {
        u32 kx = 32u + (u32)i * (kw + 4u);
        int hi = (g_last_note == i);
        fb_draw_round_card(kx, py, kw, ph, 10,
                           hi ? 0x00EC4899 : 0x0094A3B8,
                           hi ? 0x00FDE68A : 0x00F8FAFC,
                           hi ? 0x00F59E0B : 0x00CBD5E1);
        fb_draw_text(kx + kw / 2u - 16u, py + ph - 44u, g_white_lbl[i], 0x000F172A, 0, 3);
    }
    for (int i = 0; i < 5; i++) {
        int k = g_black_pos[i];
        u32 bx = 32u + (u32)k * (kw + 4u) + (kw * 68u) / 100u;
        u32 bw = (kw * 64u) / 100u;
        u32 bh = (ph * 58u) / 100u;
        int hi = (g_last_note == 10 + i);
        fb_draw_round_card(bx, py, bw, bh, 8,
                           hi ? 0x0038BDF8 : 0x00334155,
                           hi ? 0x001E3A8A : 0x001E293B,
                           0x00090D16);
    }
}

static void draw_editor(u32 w, u32 h)
{
    /* Toolbar: NOTES.TXT | BOOT.CFG | WIFI.CFG | SAVE | KEYBOARD */
    const char *btns[5] = { "NOTES.TXT", "BOOT.CFG", "WIFI.CFG", "SAVE FILE",
                            g_osk.visible ? "HIDE KBD" : "KEYBOARD" };
    u32 cols[5] = { 0x0038BDF8, 0x008B5CF6, 0x00F59E0B, 0x0010B981, 0x00EC4899 };
    for (int i = 0; i < 5; i++) {
        u32 bx = 32u + (u32)i * 184u;
        fb_draw_round_card(bx, 136, 174, 42, 8, cols[i], 0x00182438, 0x00101826);
        fb_draw_text(bx + 16, 149, btns[i], 0x00FFFFFF, 0, 2);
    }

    u32 bot = g_osk.visible ? (osk_top_y() - 14u) : (h - 60u);
    u32 eh = (bot > 210u) ? (bot - 194u) : 140u;
    fb_draw_round_card(32, 192, w - 64, eh, 12, 0x0038BDF8, 0x000B111E, 0x00070B14);
    fb_draw_text(48, 204, g_ed_status, 0x007DD3FC, 0, 1);

    u32 y = 228;
    const char *p = g_ed_buf;
    int lno = 1;
    while (*p && y + 22 < 192u + eh) {
        char line[108];
        int pos = snprintf(line, sizeof(line), "%2d | ", lno++);
        while (*p && *p != '\n' && pos < (int)sizeof(line) - 1) {
            if (*p != '\r') line[pos++] = *p;
            p++;
        }
        if (*p == '\n') p++;
        line[pos] = 0;
        fb_draw_text(48, y, line, 0x00E2E8F0, 0, 2);
        y += 24;
    }

    osk_draw(&g_osk);
}

static void draw_reader(u32 w, u32 h)
{
    for (int i = 0; i < 4; i++) {
        u32 bx = 32u + (u32)i * 226u;
        int sel = (i == g_rd_file_idx);
        fb_draw_round_card(bx, 136, 214, 42, 8, sel ? 0x00F59E0B : 0x002B3D58,
                           sel ? 0x002E2210 : 0x00141E30, 0x000E1524);
        fb_draw_text(bx + 14, 149, g_rd_files[i], 0x00FFFFFF, 0, 1);
    }

    /* Dark-Mode Book Paper */
    fb_draw_round_card(64, 196, w - 128, h - 266, 16, 0x00F59E0B, 0x00111622, 0x000B0F18);
    u32 y = 224;
    const char *p = g_rd_buf;
    int skip_lines = g_rd_page * 20;
    while (*p && skip_lines > 0) {
        if (*p == '\n') skip_lines--;
        p++;
    }
    while (*p && y + 26 < h - 86) {
        char line[96];
        u32 k = 0;
        while (*p && *p != '\n' && k < sizeof(line) - 1) {
            if (*p != '\r') line[k++] = *p;
            p++;
        }
        if (*p == '\n') p++;
        line[k] = 0;
        fb_draw_text(96, y, line, 0x00F1F5F9, 0, 2);
        y += 28;
    }
}

static void draw_clock(u32 w)
{
    u32 secs = tegra_rtc_read();
    u32 hh = (secs / 3600u) % 24u;
    u32 mm = (secs / 60u) % 60u;
    u32 ss = secs % 60u;
    int bc = 0, cc = 0, tok = (thermal_read_mc(&bc, &cc) == 0);
    char big[32], pomo[32], stat[96];

    fb_draw_round_card(64, 148, w - 128, 250, 20, 0x0010B981, 0x000F1F26, 0x00081218);
    fb_draw_text(100, 174, "ALWAYS-ON SMART DESK CLOCK (SURFACE 2 RTC)", 0x0034D399, 0, 2);
    snprintf(big, sizeof(big), "%02u:%02u:%02u", hh, mm, ss);
    fb_draw_text(w / 2u - 240u, 224, big, 0x00FFFFFF, 0, 8);

    snprintf(stat, sizeof(stat), "CPU Die: %d C  |  Board: %d C  |  RAM Free: %u MiB  |  Uptime: %u s",
             tok ? cc : 0, tok ? bc : 0, pmm_free_page_count() * 4u / 1024u,
             (u32)(clock_uptime_ms() / 1000ull));
    fb_draw_text(100, 354, stat, 0x0094A3B8, 0, 2);

    /* Pomodoro Focus Timer Card */
    fb_draw_round_card(64, 424, w - 128, 240, 20, 0x00EC4899, 0x001E1328, 0x00120B18);
    fb_draw_text(100, 450, "POMODORO FOCUS TIMER (25:00)", 0x00F472B6, 0, 2);
    snprintf(pomo, sizeof(pomo), "%02d:%02d", g_pomo_secs / 60, g_pomo_secs % 60);
    fb_draw_text(100, 504, pomo, g_pomo_running ? 0x004ADE80 : 0x00FFFFFF, 0, 7);

    fb_draw_round_card(w - 560, 520, 210, 68, 12, 0x0010B981, 0x00153428, 0x000D221A);
    fb_draw_text(w - 516, 544, g_pomo_running ? "PAUSE" : "START", 0x00FFFFFF, 0, 3);

    fb_draw_round_card(w - 320, 520, 210, 68, 12, 0x00F59E0B, 0x00302410, 0x0020180A);
    fb_draw_text(w - 270, 544, "RESET", 0x00FFFFFF, 0, 3);
}

static void studio_enter(void)
{
    osk_init(&g_osk);
    audio_synth_tone(g_scope_pcm, 128, 440, 22050, g_wave, 85);
    rd_load_selected();
    g_pomo_last_ms = (u32)clock_uptime_ms();
}

static void studio_draw(void)
{
    u32 w = fb_width(), h = fb_height();
    ui_draw_app_chrome("Creative Studio v4.0",
                       "Touch Piano Synth | Code Editor + Virtual Keyboard | Reader | Desk Clock",
                       0x00EC4899,
                       "Tap tabs to switch studio mode | < HOME to return");
    draw_tabs();
    if (g_tab == ST_PIANO) draw_piano(w, h);
    else if (g_tab == ST_EDITOR) draw_editor(w, h);
    else if (g_tab == ST_READER) draw_reader(w, h);
    else draw_clock(w);
}

static void ed_insert_char(int k)
{
    if (k == OSK_KEY_BKSP) {
        if (g_ed_len > 0) g_ed_buf[--g_ed_len] = 0;
    } else if (k == OSK_KEY_ENTER) {
        if (g_ed_len + 1 < sizeof(g_ed_buf)) { g_ed_buf[g_ed_len++] = '\n'; g_ed_buf[g_ed_len] = 0; }
    } else if (k >= 32 && k < 127) {
        if (g_ed_len + 1 < sizeof(g_ed_buf)) { g_ed_buf[g_ed_len++] = (char)k; g_ed_buf[g_ed_len] = 0; }
    }
}

static void studio_tick(u32 now_ms)
{
    if (g_pomo_running && (u32)(now_ms - g_pomo_last_ms) >= 1000u) {
        g_pomo_last_ms = now_ms;
        if (g_pomo_secs > 0) g_pomo_secs--;
        else { g_pomo_running = 0; audio_play_sfx(SFX_POWERUP); }
        if (g_tab == ST_CLOCK) app_request_redraw();
    }
    if (g_tab == ST_CLOCK && (u32)(now_ms - g_clock_last_draw) >= 1000u) {
        g_clock_last_draw = now_ms;
        app_request_redraw();
    }
}

static void studio_touch(u16 x, u16 y, int pressed, u8 gesture)
{
    u32 w = fb_width(), h = fb_height();
    if (gesture == TOUCH_GESTURE_EDGE_BACK ||
        (!pressed && ui_hit_rect(x, y, 12, 12, 112, 40))) {
        app_return_home();
        return;
    }

    if (g_tab == ST_EDITOR && g_osk.visible && y >= osk_top_y()) {
        int k = osk_handle_touch(&g_osk, x, y, pressed);
        if (k != OSK_KEY_NONE && k != OSK_KEY_HIDE) ed_insert_char(k);
        app_request_redraw();
        return;
    }
    if (!pressed) return;

    /* Top Tabs */
    if (y >= 78 && y <= 122) {
        for (int i = 0; i < 4; i++) {
            if (ui_hit_rect(x, y, 32u + (u32)i * 236u, 78, 224, 44)) {
                g_tab = (enum studio_tab)i;
                audio_play_sfx(SFX_SELECT);
                app_request_redraw();
                return;
            }
        }
    }

    if (g_tab == ST_PIANO) {
        if (y >= 138 && y <= 182) {
            for (int i = 0; i < 3; i++) {
                if (ui_hit_rect(x, y, 32u + (u32)i * 170u, 138, 158, 44)) {
                    g_wave = (u8)i;
                    play_note(g_last_freq, g_last_note);
                    app_request_redraw();
                    return;
                }
            }
            if (ui_hit_rect(x, y, 554, 138, 220, 44)) {
                static const u32 mel[6] = { 262, 330, 392, 523, 392, 523 };
                for (int m = 0; m < 6; m++) play_note(mel[m], m % 8);
                app_request_redraw();
                return;
            }
        }
        u32 sw = (w > 120) ? (w - 64) : 400;
        u32 py = 392;
        u32 ph = (h > 470) ? (h - py - 68) : 220;
        if (ph > 380) ph = 380;
        u32 kw = (sw - 28) / 8u;
        if (y >= py && y <= py + ph && x >= 32) {
            /* Check black keys first */
            for (int i = 0; i < 5; i++) {
                int k = g_black_pos[i];
                u32 bx = 32u + (u32)k * (kw + 4u) + (kw * 68u) / 100u;
                u32 bw = (kw * 64u) / 100u;
                u32 bh = (ph * 58u) / 100u;
                if (ui_hit_rect(x, y, bx, py, bw, bh)) {
                    play_note(g_black_hz[i], 10 + i);
                    app_request_redraw();
                    return;
                }
            }
            int wi = (int)((x - 32u) / (kw + 4u));
            if (wi >= 0 && wi < 8) {
                play_note(g_white_hz[wi], wi);
                app_request_redraw();
            }
        }
    } else if (g_tab == ST_EDITOR) {
        if (y >= 136 && y <= 178) {
            int bi = (int)((x - 32u) / 184u);
            if (bi == 0) ed_load_file("/NOTES.TXT");
            else if (bi == 1) ed_load_file("/SRTOS/BOOT.CFG");
            else if (bi == 2) ed_load_file("/SRTOS/WIFI.CFG");
            else if (bi == 3) {
                if (vfs_write_file(g_ed_path, g_ed_buf, g_ed_len) == 0) {
                    snprintf(g_ed_status, sizeof(g_ed_status), "Saved %s (%u B) [OK]", g_ed_path, g_ed_len);
                    audio_play_sfx(SFX_POWERUP);
                } else {
                    snprintf(g_ed_status, sizeof(g_ed_status), "Save failed on %s", g_ed_path);
                }
            } else if (bi == 4) {
                g_osk.visible = !g_osk.visible;
            }
            app_request_redraw();
        }
    } else if (g_tab == ST_READER) {
        if (y >= 136 && y <= 178) {
            int fi = (int)((x - 32u) / 226u);
            if (fi >= 0 && fi < 4) {
                g_rd_file_idx = fi;
                rd_load_selected();
                app_request_redraw();
            }
        }
    } else if (g_tab == ST_CLOCK) {
        if (ui_hit_rect(x, y, w - 560, 520, 210, 68)) {
            g_pomo_running = !g_pomo_running;
            g_pomo_last_ms = (u32)clock_uptime_ms();
            audio_play_sfx(SFX_SELECT);
            app_request_redraw();
        } else if (ui_hit_rect(x, y, w - 320, 520, 210, 68)) {
            g_pomo_running = 0;
            g_pomo_secs = 25 * 60;
            audio_play_sfx(SFX_SELECT);
            app_request_redraw();
        }
    }
}

static void studio_key(u8 hid_code, u8 mods, char ch, int pressed)
{
    (void)mods;
    if (!pressed) return;
    if (g_tab == ST_EDITOR) {
        if (hid_code == 0x2A) ed_insert_char(OSK_KEY_BKSP);
        else if (hid_code == 0x28) ed_insert_char(OSK_KEY_ENTER);
        else if (ch >= 32 && ch < 127) ed_insert_char((int)(u8)ch);
        app_request_redraw();
    }
}

static const struct srt_app g_app_studio = {
    .id        = "studio",
    .title     = "Creative Studio",
    .subtitle  = "Piano, Code+OSK, Reader, Clock",
    .badge     = "STUD",
    .accent    = 0x00EC4899,
    .on_enter  = studio_enter,
    .on_draw   = studio_draw,
    .on_touch  = studio_touch,
    .on_key    = studio_key,
    .on_tick   = studio_tick,
};

void app_studio_register(void)
{
    app_register(&g_app_studio);
}
