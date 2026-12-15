/*
 * SurfaceRT_OS - Modular App Registry & Chrome Helpers
 */
#include <srtos/app.h>
#include <srtos/string.h>
#ifndef SRTOS_HOST
#include <srtos/kernel.h>
#include <srtos/fb.h>
#include <srtos/clock.h>
#include <srtos/net.h>
#include <srtos/wlan.h>
#include <srtos/soc.h>
#endif

static const struct srt_app *g_apps[SRT_APP_MAX];
static int g_app_count;
static const struct srt_app *g_active;
static volatile int g_dirty = 1;

void app_mgr_init(void)
{
    g_app_count = 0;
    g_active = 0;
    g_dirty = 1;
    memset(g_apps, 0, sizeof(g_apps));
}

int app_register(const struct srt_app *app)
{
    int i;
    if (!app || !app->id || !app->title) {
        return -1;
    }
    for (i = 0; i < g_app_count; i++) {
        if (strcmp(g_apps[i]->id, app->id) == 0) {
            g_apps[i] = app;
            g_dirty = 1;
            return 0;
        }
    }
    if (g_app_count >= SRT_APP_MAX) {
        return -1;
    }
    g_apps[g_app_count++] = app;
    g_dirty = 1;
    return 0;
}

int app_unregister(const char *id)
{
    int i;
    if (!id) {
        return -1;
    }
    for (i = 0; i < g_app_count; i++) {
        if (strcmp(g_apps[i]->id, id) == 0) {
            if (g_active == g_apps[i]) {
                app_return_home();
            }
            for (; i + 1 < g_app_count; i++) {
                g_apps[i] = g_apps[i + 1];
            }
            g_apps[--g_app_count] = 0;
            g_dirty = 1;
            return 0;
        }
    }
    return -1;
}

int app_count(void)
{
    return g_app_count;
}

const struct srt_app *app_at(int idx)
{
    if (idx < 0 || idx >= g_app_count) {
        return 0;
    }
    return g_apps[idx];
}

const struct srt_app *app_find(const char *id)
{
    int i;
    if (!id) {
        return 0;
    }
    for (i = 0; i < g_app_count; i++) {
        if (strcmp(g_apps[i]->id, id) == 0) {
            return g_apps[i];
        }
    }
    return 0;
}

int app_launch(const char *id)
{
    const struct srt_app *next = app_find(id);
    if (!next) {
        return -1;
    }
    if (g_active && g_active != next && g_active->on_exit) {
        g_active->on_exit();
    }
    g_active = next;
    if (g_active->on_enter) {
        g_active->on_enter();
    }
    g_dirty = 1;
    return 0;
}

void app_return_home(void)
{
    if (g_active && g_active->on_exit) {
        g_active->on_exit();
    }
    g_active = 0;
    g_dirty = 1;
}

const struct srt_app *app_active(void)
{
    return g_active;
}

void app_request_redraw(void)
{
    g_dirty = 1;
}

int app_consume_redraw(void)
{
    int d = g_dirty;
    g_dirty = 0;
    return d;
}

int ui_hit_rect(u16 px, u16 py, u32 x, u32 y, u32 w, u32 h)
{
    return ((u32)px >= x && (u32)px < x + w &&
            (u32)py >= y && (u32)py < y + h);
}

#ifndef SRTOS_HOST
void ui_draw_app_chrome(const char *title, const char *subtitle, u32 accent,
                        const char *footer_hint)
{
    u32 w = fb_width();
    u32 h = fb_height();
    u32 ac = accent ? accent : 0x003498DB;
    char right[64];
    struct net_device *nd = net_default_dev();
    char ip[16] = "offline";

    if (nd && nd->ip) {
        ip_to_str(nd->ip, ip);
    }

    fb_fill_gradient_v(0, 0, w, h, 0x000A111D, 0x00060910);
    fb_fill_gradient_v(0, 0, w, 64, 0x00142238, 0x000D1726);
    fb_fill_rect(0, 64, w, 3, ac);

    /* Top-left Rounded Back / Home pill (x: 12..124, y: 12..52) */
    fb_draw_round_card(12, 12, 112, 40, 10, ac, 0x001B3352, 0x00112238);
    fb_draw_text(26, 24, "< HOME", 0x00FFFFFF, 0, 2);

    fb_draw_text(144, 12, title ? title : "App", 0x00FFFFFF, 0, 3);
    if (subtitle) {
        fb_draw_text(144, 42, subtitle, 0x00A8C4DC, 0, 1);
    }

    snprintf(right, sizeof(right), "%s | %s | %llu s",
             wlan_is_connected() ? "Wi-Fi" : (nd ? nd->name : "no-net"),
             ip, clock_uptime_ms() / 1000ull);
    if (w > 440) {
        fb_draw_round_card(w - 392, 14, 376, 36, 10, 0x00263D58,
                           0x00122034, 0x000C1624);
        fb_draw_text(w - 376, 26, right, 0x0080E8FF, 0, 1);
    }

    if (footer_hint && h > 40) {
        fb_fill_gradient_v(0, h - 34, w, 34, 0x00101B2C, 0x000B121E);
        fb_draw_text(18, h - 22, footer_hint, 0x0090B4CC, 0, 1);
    }
}
#endif
