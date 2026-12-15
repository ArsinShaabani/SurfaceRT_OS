/*
 * SurfaceRT_OS - Example ABI v2 Loadable App Plugin (/SERVICES/SYSMON.SVC)
 *
 * Demonstrates how any third-party module can register its own live tile
 * directly inside the SurfaceRT_OS Touch Launcher with zero kernel changes!
 */
#include <srtos/svc.h>
#include <srtos/app.h>

static const struct srt_host_api *G;

static void sysmon_draw(void)
{
    struct srt_frame_info fi;
    if (!G || !G->fb_draw_text || !G->fb_fill) return;
    if (G->fb_info(&fi) != 0) return;

    G->fb_fill(0, 0, fi.width, fi.height, 0x000A101A);
    G->fb_draw_box(12, 12, 112, 40, 0x00FF60B0, 0x00241020);
    G->fb_draw_text(26, 24, "< HOME", 0x00FFFFFF, 0, 2);
    G->fb_draw_text(148, 18, "SYSMON.SVC (Dynamic ABI v2 Plugin)", 0x00FF80C0, 0, 3);
    G->fb_draw_text(40, 120,
                    "This app was loaded dynamically at runtime from /SERVICES/SYSMON.SVC!",
                    0x00FFFFFF, 0, 2);
    G->fb_draw_text(40, 160,
                    "Add more apps anytime by building a .SVC and dropping it into /SERVICES/.",
                    0x00A0C8E0, 0, 2);
}

static const struct srt_app g_sysmon_app = {
    .id = "sysmon",
    .title = "SysMon (.SVC)",
    .subtitle = "Dynamic ABI v2 Plugin Demo",
    .badge = "SVC",
    .accent = 0x00FF60B0,
    .on_draw = sysmon_draw,
};

int srt_module_init(const struct srt_host_api *api, u32 abi)
{
    if (!api || abi < 1) {
        return -1;
    }
    G = api;
    api->printk("sysmon.svc: loaded (host ABI v%u)\n", api->abi_version);
    if (api->abi_version >= 2 && api->app_register) {
        api->app_register(&g_sysmon_app);
        api->printk("sysmon.svc: registered 'SysMon (.SVC)' tile in Touch Launcher\n");
    }
    return 0;
}
