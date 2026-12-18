/*
 * SurfaceRT_OS - Modular App & Touch Launcher Framework
 *
 * Built-in apps and dynamically loaded .SVC modules in /SERVICES register
 * themselves via app_register() to appear as live tiles in the Touch Launcher.
 */
#ifndef SRTOS_APP_H
#define SRTOS_APP_H

#include <srtos/types.h>

#define SRT_APP_MAX 20

struct srt_app {
    const char *id;
    const char *title;
    const char *subtitle;
    const char *badge;
    u32 accent;
    void (*on_enter)(void);
    void (*on_draw)(void);
    void (*on_touch)(u16 x, u16 y, int pressed, u8 gesture);
    void (*on_key)(u8 hid_code, u8 mods, char ch, int pressed);
    void (*on_button)(u8 hw_btn);
    void (*on_tick)(u32 now_ms);
    void (*on_exit)(void);
};

/* Registry API (host-testable) */
void app_mgr_init(void);
int app_register(const struct srt_app *app);
int app_unregister(const char *id);
int app_count(void);
const struct srt_app *app_at(int idx);
const struct srt_app *app_find(const char *id);
int app_launch(const char *id);
void app_return_home(void);
const struct srt_app *app_active(void);
void app_request_redraw(void);
int app_consume_redraw(void);

/* Shared UI primitives for consistent modern Surface 2 look */
int ui_hit_rect(u16 px, u16 py, u32 x, u32 y, u32 w, u32 h);
void ui_draw_app_chrome(const char *title, const char *subtitle, u32 accent,
                        const char *footer_hint);

/* Built-in modular app registrations */
void app_display_register(void);
void app_retro_register(void);
void app_emu_register(void);
void app_desk_register(void);
void app_tools_register(void);
void app_files_register(void);
void app_ota_register(void);
void app_touchcal_register(void);
void app_paint_register(void);
void app_calc_register(void);
void app_studio_register(void);
void app_wifi_register(void);
void app_system_register(void);

/* Wireless ROM Drop service (UDP port 47780) & Tegra 4 SMP status */
void romdrop_init(void);
void romdrop_status_str(char *buf, size_t cap);
void tegra_smp_status_str(char *buf, size_t cap);
int tegra_smp_online_count(void);

/* Cross-app helpers: launch ROMs directly from File Explorer & Disk Manager actions */
int app_retro_load_rom_file(const char *vfs_path);
int app_emu_load_rom_file(const char *vfs_path);
int sys_restore_windows_boot(char *msg, size_t cap);
int sys_wipe_emmc(int full_zero, char *msg, size_t cap);

#endif /* SRTOS_APP_H */
