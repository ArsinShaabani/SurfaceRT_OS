/*
 * SurfaceRT_OS - WinSuite (Windows-style Explorer & System Admin Suite)
 *
 * Replaces the basic File Explorer with an all-in-one Windows-inspired
 * management workstation:
 *   1. Explorer       : Full VFS browser, Quick-Access bar, Copy/Paste,
 *                       New Folder, Safe Delete, Text/Hex+CRC32 Preview,
 *                       1-tap .NES/.ROM/.SMD/.CH8/.SVC launchers
 *   2. Disk Manager   : Windows diskmgmt.msc clone — live block devices,
 *                       visual color-coded GPT/MBR partition bar, partition
 *                       table details, Raw Sector Hex inspector (any LBA),
 *                       Quick Zero eMMC & Restore Windows Boot
 *   3. Task Manager   : Live Tegra 4 RAM (PMM), Kernel Heap, Graphics FPS/VSync,
 *                       Thread count, and App/Service launcher table
 *   4. Device Manager : Grouped hardware tree (CPU, Display, Storage, HID/Touch,
 *                       Audio/Gamepad, Network) with live driver telemetry
 *   5. Control Panel  : Display Brightness, Speaker Volume/Mute + Test Beep,
 *                       Quick launchers (TouchCal, Wi-Fi, OTA, RetroEmu, Power)
 *   6. System Config  : 1-tap viewer for /SRTOS/BOOT.CFG, PLATFORM, VERSION,
 *                       WIFI.CFG, and /ROMS/README.TXT
 */
#include <srtos/app.h>
#include <srtos/diskmgr.h>
#include <srtos/block.h>
#include <srtos/fb.h>
#include <srtos/vfs.h>
#include <srtos/mm.h>
#include <srtos/sched.h>
#include <srtos/net.h>
#include <srtos/input.h>
#include <srtos/audio.h>
#include <srtos/svc.h>
#include <srtos/ota.h>
#include <srtos/kernel.h>
#include <srtos/string.h>

#define WS_MAX_ENTRIES   48
#define WS_PREVIEW_MAX   2048
#define WS_CLIP_MAX      (64u * 1024u)

enum ws_tab {
    TAB_EXPLORER = 0,
    TAB_DISKMGR  = 1,
    TAB_TASKMGR  = 2,
    TAB_DEVMGR   = 3,
    TAB_CTRLPNL  = 4,
    TAB_SYSCONF  = 5,
    TAB_COUNT    = 6,
};

struct fe_entry {
    char name[VFS_NAME_MAX];
    u32 size;
    u32 type;
};

static enum ws_tab g_tab = TAB_EXPLORER;
static char g_status[112] = "WinSuite Ready - Explorer, Disk Manager, Task & Device Manager";

/* Explorer state */
static char g_cwd[128] = "/";
static struct fe_entry g_entries[WS_MAX_ENTRIES];
static int g_count = 0;
static int g_sel = 0;
static int g_viewing = 0;
static char g_view_path[160];
static u8 g_preview[WS_PREVIEW_MAX];
static u32 g_preview_len = 0;
static u32 g_preview_crc = 0;

/* Clipboard for Copy / Paste */
static char g_clip_name[VFS_NAME_MAX];
static u8 g_clip_buf[WS_CLIP_MAX];
static u32 g_clip_len = 0;
static int g_clip_valid = 0;
static int g_del_armed = 0;
static int g_new_folder_idx = 1;

/* Disk Manager state */
static int g_disk_sel = 0;
static struct disk_layout g_layout;
static int g_layout_loaded = 0;
static int g_hex_mode = 0;
static u64 g_hex_lba = 0;
static u8 g_hex_sec[512];
static int g_hex_ok = 0;
static int g_disk_wipe_armed = 0;

/* Task Manager state */
static u32 g_last_tm_refresh = 0;

/* System Config tab */
static int g_cfg_sel = 0;
static const char *g_cfg_paths[5] = {
    "/SRTOS/VERSION",
    "/SRTOS/BOOT.CFG",
    "/SRTOS/PLATFORM",
    "/SRTOS/WIFI.CFG",
    "/ROMS/README.TXT",
};
static const char *g_cfg_names[5] = {
    "OS Version (/SRTOS/VERSION)",
    "Boot Config (/SRTOS/BOOT.CFG)",
    "Platform ID (/SRTOS/PLATFORM)",
    "Wi-Fi Config (/SRTOS/WIFI.CFG)",
    "ROM Guide (/ROMS/README.TXT)",
};

/* ---------------- Helpers ---------------- */

static int has_ext_ci(const char *name, const char *ext)
{
    size_t nl = strlen(name), el = strlen(ext), i;
    if (nl < el) return 0;
    name += nl - el;
    for (i = 0; i < el; i++) {
        char a = name[i], b = ext[i];
        if (a >= 'A' && a <= 'Z') a = (char)(a + ('a' - 'A'));
        if (b >= 'A' && b <= 'Z') b = (char)(b + ('a' - 'A'));
        if (a != b) return 0;
    }
    return 1;
}

static void fe_build_path(char *out, size_t cap, const char *name)
{
    if (strcmp(g_cwd, "/") == 0) {
        snprintf(out, cap, "/%s", name);
    } else {
        snprintf(out, cap, "%s/%s", g_cwd, name);
    }
}

static void fe_refresh(void)
{
    struct vfs_node *dir = vfs_lookup(g_cwd);
    u32 idx = 0;
    g_count = 0;
    g_del_armed = 0;

    if (strcmp(g_cwd, "/") != 0) {
        strlcpy(g_entries[0].name, "..", sizeof(g_entries[0].name));
        g_entries[0].type = VFS_DIR;
        g_entries[0].size = 0;
        g_count = 1;
    }
    if (!dir || !dir->ops.readdir) {
        snprintf(g_status, sizeof(g_status), "Path: %s (empty or unreadable)", g_cwd);
        return;
    }
    while (g_count < WS_MAX_ENTRIES) {
        char nm[VFS_NAME_MAX];
        u32 sz = 0, tp = 0;
        if (dir->ops.readdir(dir, idx++, nm, sizeof(nm), &sz, &tp) != 0) break;
        if (strcmp(nm, ".") == 0 || strcmp(nm, "..") == 0) continue;
        strlcpy(g_entries[g_count].name, nm, sizeof(g_entries[g_count].name));
        g_entries[g_count].size = sz;
        g_entries[g_count].type = tp;
        g_count++;
    }
    if (g_sel >= g_count) g_sel = g_count > 0 ? g_count - 1 : 0;
    snprintf(g_status, sizeof(g_status), "Explorer: %s  (%d items)", g_cwd, g_count);
}

static void fe_go_up(void)
{
    size_t n = strlen(g_cwd);
    if (n <= 1) return;
    while (n > 1 && g_cwd[n - 1] != '/') n--;
    if (n > 1) g_cwd[n - 1] = 0;
    else strlcpy(g_cwd, "/", sizeof(g_cwd));
    g_sel = 0;
    fe_refresh();
}

static void fe_open_preview(const char *path)
{
    g_preview_len = 0;
    if (vfs_read_file(path, g_preview, sizeof(g_preview) - 1, &g_preview_len) == 0) {
        g_preview[g_preview_len] = 0;
        g_preview_crc = ota_crc32(g_preview, g_preview_len);
        strlcpy(g_view_path, path, sizeof(g_view_path));
        g_viewing = 1;
        snprintf(g_status, sizeof(g_status), "Viewing %s (%u B, CRC32 %08x)",
                 path, g_preview_len, g_preview_crc);
    } else {
        snprintf(g_status, sizeof(g_status), "Cannot read %s", path);
    }
}

static void fe_activate(int idx)
{
    char full[160];
    if (idx < 0 || idx >= g_count) return;
    if (strcmp(g_entries[idx].name, "..") == 0) {
        fe_go_up();
        app_request_redraw();
        return;
    }
    fe_build_path(full, sizeof(full), g_entries[idx].name);
    if (g_entries[idx].type == VFS_DIR) {
        strlcpy(g_cwd, full, sizeof(g_cwd));
        g_sel = 0;
        fe_refresh();
        app_request_redraw();
        return;
    }

    if (has_ext_ci(full, ".svc")) {
        if (svc_load_module(full) == 0) {
            snprintf(g_status, sizeof(g_status), "Loaded plugin module: %s [OK]", full);
            audio_play_sfx(SFX_POWERUP);
        } else {
            snprintf(g_status, sizeof(g_status), "Failed loading module: %s", full);
        }
        app_request_redraw();
        return;
    }
    if (has_ext_ci(full, ".nes") || has_ext_ci(full, ".gb") ||
        has_ext_ci(full, ".gbc") || has_ext_ci(full, ".rom") ||
        has_ext_ci(full, ".smd") || has_ext_ci(full, ".md") ||
        has_ext_ci(full, ".gen")) {
        if (app_emu_load_rom_file(full) == 0) return;
    }
    if (has_ext_ci(full, ".ch8")) {
        if (app_retro_load_rom_file(full) == 0) return;
    }

    fe_open_preview(full);
    app_request_redraw();
}

static void fe_copy_selected(void)
{
    char full[160];
    if (g_sel < 0 || g_sel >= g_count || g_entries[g_sel].type != VFS_FILE) {
        snprintf(g_status, sizeof(g_status), "Select a file first to Copy");
        return;
    }
    fe_build_path(full, sizeof(full), g_entries[g_sel].name);
    g_clip_len = 0;
    if (vfs_read_file(full, g_clip_buf, sizeof(g_clip_buf), &g_clip_len) == 0) {
        strlcpy(g_clip_name, g_entries[g_sel].name, sizeof(g_clip_name));
        g_clip_valid = 1;
        audio_play_sfx(SFX_SELECT);
        snprintf(g_status, sizeof(g_status), "Copied %s (%u B) to clipboard", g_clip_name, g_clip_len);
    } else {
        snprintf(g_status, sizeof(g_status), "Copy failed (file > 64 KiB or unreadable)");
    }
}

static void fe_paste_clipboard(void)
{
    char dst[160];
    if (!g_clip_valid) {
        snprintf(g_status, sizeof(g_status), "Clipboard is empty - tap COPY on a file first");
        return;
    }
    fe_build_path(dst, sizeof(dst), g_clip_name);
    if (vfs_write_file(dst, g_clip_buf, g_clip_len) == 0) {
        audio_play_sfx(SFX_POWERUP);
        fe_refresh();
        snprintf(g_status, sizeof(g_status), "Pasted %s (%u B) [OK]", dst, g_clip_len);
    } else {
        snprintf(g_status, sizeof(g_status), "Paste failed (read-only mount or full)");
    }
}

static void fe_new_folder(void)
{
    struct vfs_node *dir = vfs_lookup(g_cwd);
    char nm[32];
    if (!dir || !dir->ops.create) {
        snprintf(g_status, sizeof(g_status), "Filesystem does not support New Folder here");
        return;
    }
    snprintf(nm, sizeof(nm), "NEW_%02d", g_new_folder_idx++);
    if (dir->ops.create(dir, nm, VFS_DIR) == 0) {
        audio_play_sfx(SFX_SELECT);
        fe_refresh();
        snprintf(g_status, sizeof(g_status), "Created folder %s", nm);
    } else {
        snprintf(g_status, sizeof(g_status), "Could not create folder %s", nm);
    }
}

static void fe_delete_selected(void)
{
    struct vfs_node *dir = vfs_lookup(g_cwd);
    if (g_sel < 0 || g_sel >= g_count || strcmp(g_entries[g_sel].name, "..") == 0) return;
    /* Protect critical boot files */
    if (strcmp(g_entries[g_sel].name, "EFI") == 0 ||
        strcmp(g_entries[g_sel].name, "BOOTARM.EFI") == 0 ||
        strcmp(g_entries[g_sel].name, "KERNEL.ELF") == 0) {
        snprintf(g_status, sizeof(g_status), "Protected system file - deletion blocked!");
        g_del_armed = 0;
        return;
    }
    if (!g_del_armed) {
        g_del_armed = 1;
        snprintf(g_status, sizeof(g_status), "Tap DELETE again to confirm removing '%s'",
                 g_entries[g_sel].name);
        return;
    }
    g_del_armed = 0;
    if (dir && dir->ops.unlink && dir->ops.unlink(dir, g_entries[g_sel].name) == 0) {
        audio_play_sfx(SFX_BREAK);
        fe_refresh();
        snprintf(g_status, sizeof(g_status), "Deleted item successfully");
    } else {
        snprintf(g_status, sizeof(g_status), "Delete failed (read-only or non-empty dir)");
    }
}

/* ---------------- Disk Manager Helpers ---------------- */

static void disk_load_selected(void)
{
    static u8 sec_buf[6 * 512]; /* LBA 0..5 = MBR + GPT Header + 16 GPT entries */
    int cnt = block_count();
    g_layout_loaded = 0;
    g_disk_wipe_armed = 0;
    if (cnt <= 0) {
        snprintf(g_status, sizeof(g_status), "Disk Manager: no block devices registered");
        return;
    }
    if (g_disk_sel >= cnt) g_disk_sel = 0;
    struct block_device *bd = block_get_index(g_disk_sel);
    if (!bd || !bd->read) return;

    memset(sec_buf, 0, sizeof(sec_buf));
    if (bd->read(bd, 0, 6, sec_buf) == 0) {
        diskmgr_parse_sectors(sec_buf, sec_buf + 512, sec_buf + 1024, 4 * 512,
                              bd->block_count, bd->block_size, &g_layout);
        g_layout_loaded = 1;
        snprintf(g_status, sizeof(g_status), "Disk %d (%s): %s | %u partition(s) | %u MiB",
                 g_disk_sel, bd->name,
                 g_layout.scheme == DISK_SCHEME_GPT ? "GPT" :
                 g_layout.scheme == DISK_SCHEME_MBR ? "MBR" : "RAW/UNALLOCATED",
                 g_layout.part_count,
                 (u32)((bd->block_count * (u64)bd->block_size) >> 20));
    } else {
        snprintf(g_status, sizeof(g_status), "Disk %d (%s): read error on LBA 0..5",
                 g_disk_sel, bd->name);
    }
}

static void disk_read_hex_lba(u64 lba)
{
    struct block_device *bd = block_get_index(g_disk_sel);
    g_hex_lba = lba;
    g_hex_ok = 0;
    if (!bd || !bd->read) return;
    if (bd->read(bd, lba, 1, g_hex_sec) == 0) {
        g_hex_ok = 1;
        snprintf(g_status, sizeof(g_status), "Raw Sector %s LBA %llu (512 B)", bd->name, lba);
    } else {
        snprintf(g_status, sizeof(g_status), "Failed reading %s LBA %llu", bd->name, lba);
    }
}

/* ---------------- Drawing: Left Windows Sidebar ---------------- */

static void draw_sidebar(void)
{
    u32 h = fb_height();
    static const char *labels[TAB_COUNT] = {
        "Explorer",
        "Disk Manager",
        "Task Manager",
        "Device Mgr",
        "Control Panel",
        "System Config",
    };
    static const u32 accents[TAB_COUNT] = {
        0x00F59E0B, /* Amber */
        0x003B82F6, /* Windows Blue */
        0x0010B981, /* Emerald */
        0x008B5CF6, /* Violet */
        0x0006B6D4, /* Cyan */
        0x00EC4899, /* Pink */
    };

    fb_draw_round_card(18, 82, 232, h - 134, 14, 0x002B3D58, 0x00111A2B, 0x000B111E);
    fb_draw_text(36, 98, "WINDOWS TOOLS", 0x007A96B8, 0, 1);

    for (int i = 0; i < TAB_COUNT; i++) {
        u32 ty = 124u + (u32)i * 68u;
        int act = ((int)g_tab == i);
        u32 bdr = act ? accents[i] : 0x0022324A;
        u32 top = act ? 0x001E3454 : 0x00141E30;
        u32 bot = act ? 0x0014243C : 0x000E1624;
        fb_draw_round_card(30, ty, 208, 56, 10, bdr, top, bot);
        if (act) {
            fb_fill_rect(34, ty + 10, 5, 36, accents[i]);
        }
        fb_draw_text(48, ty + 20, labels[i], act ? 0x00FFFFFF : 0x00A8C0DC, 0, 2);
    }
}

/* ---------------- Tab 1: Explorer ---------------- */

static void draw_tab_explorer(u32 cx, u32 cw)
{
    u32 h = fb_height();

    if (g_viewing) {
        char hdr[128];
        int is_text = 1;
        for (u32 j = 0; j < g_preview_len && j < 128u; j++) {
            u8 c = g_preview[j];
            if (c < 9 || (c > 13 && c < 32) || c > 126) { is_text = 0; break; }
        }
        fb_draw_round_card(cx, 84, 180, 44, 10, 0x00F59E0B, 0x002E2210, 0x001E160A);
        fb_draw_text(cx + 22, 98, "< BACK LIST", 0x00FFFFFF, 0, 2);

        snprintf(hdr, sizeof(hdr), "%s | %u B | CRC32 %08x | %s",
                 g_view_path, g_preview_len, g_preview_crc, is_text ? "TEXT" : "HEX");
        fb_draw_text(cx + 196, 98, hdr, 0x00FFE090, 0, 2);

        fb_draw_round_card(cx, 140, cw, h - 196, 12, 0x002A3B54, 0x000C121E, 0x00080D16);
        if (is_text) {
            u32 y = 156;
            const char *p = (const char *)g_preview;
            while (*p && y + 18 < h - 64) {
                char line[112];
                u32 k = 0;
                while (*p && *p != '\n' && k < sizeof(line) - 1) {
                    if (*p != '\r') line[k++] = *p;
                    p++;
                }
                if (*p == '\n') p++;
                line[k] = 0;
                fb_draw_text(cx + 18, y, line, 0x00D8E8F8, 0, 1);
                y += 16;
            }
        } else {
            u32 y = 156;
            for (u32 off = 0; off < g_preview_len && y + 18 < h - 64; off += 16) {
                char line[96];
                int pos = snprintf(line, sizeof(line), "%04x: ", off);
                for (u32 b = 0; b < 16 && off + b < g_preview_len; b++) {
                    pos += snprintf(line + pos, sizeof(line) - (size_t)pos,
                                    "%02x ", g_preview[off + b]);
                }
                fb_draw_text(cx + 18, y, line, 0x007DD3FC, 0, 1);
                y += 18;
            }
        }
        return;
    }

    /* Quick-Access Bar (like Windows Explorer Ribbon) */
    static const char *qa[5] = { "/", "/ROMS", "/SRTOS", "/SERVICES", "/FIRMWARE" };
    for (int i = 0; i < 5; i++) {
        u32 bx = cx + (u32)i * 150u;
        int cur = (strcmp(g_cwd, qa[i]) == 0);
        fb_draw_round_card(bx, 84, 140, 40, 8, cur ? 0x00F59E0B : 0x002C3E58,
                           cur ? 0x002E2412 : 0x00152034, 0x000E1624);
        fb_draw_text(bx + 14, 96, qa[i], cur ? 0x00FFFFFF : 0x00B8CCE0, 0, 2);
    }

    /* Action Toolbar: OPEN | COPY | PASTE | +DIR | DELETE */
    static const char *acts[5] = { "OPEN", "COPY", "PASTE", "+FOLDER", "DELETE" };
    static const u32 acols[5]  = { 0x0010B981, 0x003B82F6, 0x0006B6D4, 0x00F59E0B, 0x00EF4444 };
    for (int i = 0; i < 5; i++) {
        u32 bx = cx + (u32)i * 150u;
        u32 bdr = (i == 4 && g_del_armed) ? 0x00FFDD00 : acols[i];
        fb_draw_round_card(bx, 134, 140, 42, 8, bdr, 0x001A263C, 0x00101828);
        fb_draw_text(bx + 18, 148, (i == 4 && g_del_armed) ? "CONFIRM?" : acts[i],
                     0x00FFFFFF, 0, 2);
    }

    /* File List */
    int max_rows = (int)((h - 246) / 44);
    if (max_rows > 15) max_rows = 15;
    for (int i = 0; i < g_count && i < max_rows; i++) {
        u32 ry = 190u + (u32)i * 44u;
        int sel = (i == g_sel);
        const char *tag = (g_entries[i].type == VFS_DIR) ? "[DIR]"
                          : has_ext_ci(g_entries[i].name, ".svc") ? "[SVC]"
                          : (has_ext_ci(g_entries[i].name, ".nes") ||
                             has_ext_ci(g_entries[i].name, ".gb")  ||
                             has_ext_ci(g_entries[i].name, ".gbc") ||
                             has_ext_ci(g_entries[i].name, ".rom") ||
                             has_ext_ci(g_entries[i].name, ".smd") ||
                             has_ext_ci(g_entries[i].name, ".md")  ||
                             has_ext_ci(g_entries[i].name, ".ch8")) ? "[ROM]"
                          : has_ext_ci(g_entries[i].name, ".elf") ? "[ELF]"
                          : has_ext_ci(g_entries[i].name, ".cfg") ? "[CFG]"
                          : "[FILE]";
        u32 tcol = (g_entries[i].type == VFS_DIR) ? 0x00FBBF24
                   : (strcmp(tag, "[ROM]") == 0) ? 0x0034D399
                   : (strcmp(tag, "[SVC]") == 0) ? 0x00C084FC
                   : 0x0093C5FD;

        fb_draw_box(cx, ry, cw, 38, sel ? 0x00F59E0B : 0x0024344C,
                    sel ? 0x001F3550 : 0x00101826);
        fb_draw_text(cx + 14, ry + 11, tag, tcol, 0, 2);
        fb_draw_text(cx + 126, ry + 11, g_entries[i].name, 0x00F0F6FF, 0, 2);
        if (g_entries[i].type == VFS_FILE) {
            char szb[32];
            if (g_entries[i].size >= 1024u)
                snprintf(szb, sizeof(szb), "%u KiB", (g_entries[i].size + 1023u) / 1024u);
            else
                snprintf(szb, sizeof(szb), "%u B", g_entries[i].size);
            fb_draw_text(cx + cw - 150, ry + 11, szb, 0x0094A3B8, 0, 2);
        }
    }
}

/* ---------------- Tab 2: Disk Manager (Windows diskmgmt.msc) ---------------- */

static void draw_tab_diskmgr(u32 cx, u32 cw)
{
    int cnt = block_count();
    if (!g_layout_loaded && cnt > 0) disk_load_selected();

    /* Disk Selector Strip */
    for (int i = 0; i < cnt && i < 4; i++) {
        struct block_device *bd = block_get_index(i);
        u32 bx = cx + (u32)i * 220u;
        int sel = (i == g_disk_sel);
        char lbl[48];
        u32 mib = bd ? (u32)((bd->block_count * (u64)bd->block_size) >> 20) : 0;
        snprintf(lbl, sizeof(lbl), "Disk %d: %s (%uM)", i, bd ? bd->name : "?", mib);
        fb_draw_round_card(bx, 84, 210, 48, 10, sel ? 0x003B82F6 : 0x00283A54,
                           sel ? 0x001B3358 : 0x00131D2E, 0x000D1522);
        fb_draw_text(bx + 12, 101, lbl, sel ? 0x00FFFFFF : 0x00A8C0DC, 0, 1);
    }

    /* Action Buttons: RESCAN | HEX LBA | RESTORE WIN | QUICK ZERO */
    const char *dacts[4] = {
        "RESCAN DISKS",
        g_hex_mode ? "PARTITION VIEW" : "SECTOR HEX VIEW",
        "RESTORE WIN BOOT",
        g_disk_wipe_armed ? "CONFIRM ZERO?" : "QUICK ZERO eMMC",
    };
    u32 dcols[4] = { 0x0010B981, 0x0006B6D4, 0x003B82F6, g_disk_wipe_armed ? 0x00FFDD00 : 0x00EF4444 };
    for (int i = 0; i < 4; i++) {
        u32 bx = cx + (u32)i * 215u;
        fb_draw_round_card(bx, 144, 205, 44, 10, dcols[i], 0x00182438, 0x00101826);
        fb_draw_text(bx + 14, 159, dacts[i], 0x00FFFFFF, 0, 1);
    }

    if (g_hex_mode) {
        /* Raw 512-byte Sector Hex Inspector */
        char hdr[96];
        snprintf(hdr, sizeof(hdr), "RAW SECTOR INSPECTOR  |  LBA %llu  (512 Bytes)", g_hex_lba);
        fb_draw_text(cx, 204, hdr, 0x0038BDF8, 0, 2);

        const char *nav[4] = { "LBA 0 (MBR)", "LBA 1 (GPT)", "PREV LBA -", "NEXT LBA +" };
        for (int i = 0; i < 4; i++) {
            u32 bx = cx + (u32)i * 170u;
            fb_draw_round_card(bx, 236, 160, 38, 8, 0x0038BDF8, 0x00182A44, 0x00101C30);
            fb_draw_text(bx + 14, 248, nav[i], 0x00FFFFFF, 0, 1);
        }

        fb_draw_round_card(cx, 286, cw, 560, 12, 0x002A3C56, 0x000B111E, 0x00070B14);
        if (!g_hex_ok) {
            fb_draw_text(cx + 24, 320, "Unable to read sector.", 0x00F87171, 0, 2);
            return;
        }
        for (u32 row = 0; row < 32u && row < 28u; row++) {
            char line[96];
            u32 off = row * 16u;
            int pos = snprintf(line, sizeof(line), "%03x: ", off);
            for (u32 b = 0; b < 16u; b++) {
                pos += snprintf(line + pos, sizeof(line) - (size_t)pos,
                                "%02x ", g_hex_sec[off + b]);
            }
            pos += snprintf(line + pos, sizeof(line) - (size_t)pos, " |");
            for (u32 b = 0; b < 16u; b++) {
                u8 c = g_hex_sec[off + b];
                if (pos < (int)sizeof(line) - 2)
                    line[pos++] = (c >= 32 && c < 127) ? (char)c : '.';
            }
            line[pos] = 0;
            fb_draw_text(cx + 18, 300 + row * 18u, line, 0x0093C5FD, 0, 1);
        }
        return;
    }

    /* Visual Windows-style Partition Bar */
    fb_draw_round_card(cx, 204, cw, 118, 12, 0x003B82F6, 0x00121C2E, 0x000B121F);
    fb_draw_text(cx + 18, 218, "GRAPHICAL PARTITION MAP", 0x0093C5FD, 0, 2);

    u32 bar_x = cx + 18, bar_y = 250, bar_w = cw - 36, bar_h = 54;
    fb_draw_box(bar_x, bar_y, bar_w, bar_h, 0x00475569, 0x000F172A);
    if (g_layout_loaded && g_layout.part_count > 0) {
        u32 xcur = bar_x + 2;
        u32 avail = bar_w - 4;
        for (u32 i = 0; i < g_layout.part_count; i++) {
            const struct disk_part_info *p = &g_layout.parts[i];
            u32 pw = avail / g_layout.part_count;
            if (g_layout.total_sectors > 0 && p->sectors > 0) {
                u32 prop = (u32)((p->sectors * (u64)avail) / g_layout.total_sectors);
                if (prop >= 64u) pw = prop;
            }
            if (xcur + pw > bar_x + bar_w - 2) pw = (bar_x + bar_w - 2) - xcur;
            if (pw < 8u) break;
            fb_fill_rect(xcur, bar_y + 2, pw - 2, bar_h - 4, p->color);
            if (pw >= 90u) {
                char tag[24];
                snprintf(tag, sizeof(tag), "P%u %uM", p->index, p->size_mib);
                fb_draw_text(xcur + 8, bar_y + 20, tag, 0x00FFFFFF, 0, 1);
            }
            xcur += pw;
        }
    } else {
        fb_draw_text(bar_x + 20, bar_y + 18, "Unallocated / Raw Disk (No GPT or MBR partitions found)",
                     0x0094A3B8, 0, 2);
    }

    /* Partition Details Table */
    fb_draw_text(cx, 340, "PARTITIONS & VOLUMES", 0x0093C5FD, 0, 2);
    if (g_layout_loaded && g_layout.part_count > 0) {
        for (u32 i = 0; i < g_layout.part_count && i < 10u; i++) {
            const struct disk_part_info *p = &g_layout.parts[i];
            u32 ry = 374u + i * 44u;
            char row[128];
            fb_draw_box(cx, ry, cw, 38, p->color, 0x00101826);
            fb_fill_rect(cx + 4, ry + 4, 8, 30, p->color);
            snprintf(row, sizeof(row), "#%-2u  %-20s  %-22s  LBA %llu..%llu  (%u MiB)",
                     p->index, p->name, p->type_label, p->start_lba, p->end_lba, p->size_mib);
            fb_draw_text(cx + 20, ry + 12, row, 0x00E2E8F0, 0, 1);
        }
    }
}

/* ---------------- Tab 3: Task Manager (Windows taskmgr) ---------------- */

static void draw_tab_taskmgr(u32 cx, u32 cw)
{
    u32 tot_pg = pmm_total_pages();
    u32 free_pg = pmm_free_page_count();
    u32 used_pg = (tot_pg >= free_pg) ? (tot_pg - free_pg) : 0;
    int ram_pct = tot_pg ? (int)((used_pg * 100u) / tot_pg) : 0;

    size_t h_used = 0, h_peak = 0, h_tot = 0;
    heap_stats(&h_used, &h_peak, &h_tot);
    int heap_pct = h_tot ? (int)((h_used * 100u) / h_tot) : 0;

    u32 pres_us = 0, pres_cnt = 0;
    int vsync = 0;
    fb_gfx_stats(&pres_us, &pres_cnt, &vsync);

    char line[128];

    /* Performance Cards */
    fb_draw_round_card(cx, 84, cw, 230, 14, 0x0010B981, 0x00112028, 0x000A141B);
    fb_draw_text(cx + 20, 100, "TEGRA 4 LIVE SYSTEM PERFORMANCE", 0x0034D399, 0, 2);

    snprintf(line, sizeof(line), "Physical RAM (PMM): %u / %u MiB (%d%%)",
             (used_pg * 4u) / 1024u, (tot_pg * 4u) / 1024u, ram_pct);
    fb_draw_text(cx + 20, 138, line, 0x00E2E8F0, 0, 2);
    fb_draw_bar(cx + 20, 166, cw - 40, 20, ram_pct, 0x0010B981, 0x000F172A);

    snprintf(line, sizeof(line), "Kernel Heap: %u / %u KiB (Peak %u KiB, %d%%)",
             (u32)(h_used / 1024u), (u32)(h_tot / 1024u), (u32)(h_peak / 1024u), heap_pct);
    fb_draw_text(cx + 20, 202, line, 0x00E2E8F0, 0, 2);
    fb_draw_bar(cx + 20, 230, cw - 40, 20, heap_pct, 0x0038BDF8, 0x000F172A);

    snprintf(line, sizeof(line), "Threads: %d  |  Display Present: %u us (%u frames, VSync %s)",
             sched_thread_count(), pres_us, pres_cnt, vsync ? "ON" : "POLL");
    fb_draw_text(cx + 20, 268, line, 0x0094A3B8, 0, 2);

    /* Running / Installed Apps & Services */
    fb_draw_text(cx, 334, "REGISTERED APPS & MODULAR SERVICES (Tap any row to Launch)", 0x0034D399, 0, 2);
    int acnt = app_count();
    for (int i = 0; i < acnt && i < 12; i++) {
        const struct srt_app *a = app_at(i);
        u32 ry = 368u + (u32)i * 42u;
        char row[112];
        fb_draw_box(cx, ry, cw, 36, a->accent, 0x00101826);
        snprintf(row, sizeof(row), "[%-4s]  %-18s  -  %s",
                 a->badge ? a->badge : "APP", a->title, a->subtitle ? a->subtitle : "");
        fb_draw_text(cx + 16, ry + 10, row, 0x00F0F6FF, 0, 2);
        fb_draw_text(cx + cw - 110, ry + 10, "LAUNCH >", a->accent, 0, 2);
    }
}

/* ---------------- Tab 4: Device Manager (Windows devmgmt.msc) ---------------- */

static void draw_tab_devmgr(u32 cx, u32 cw)
{
    char touch_dbg[96];
    touch_get_debug_info(touch_dbg, sizeof(touch_dbg));

    struct gamepad_state gp;
    input_get_gamepad(&gp);

    struct net_device *nd = net_default_dev();
    char ipbuf[24] = "0.0.0.0";
    if (nd && nd->ip) ip_to_str(nd->ip, ipbuf);

    struct {
        const char *cat;
        const char *dev;
        char detail[96];
        u32 col;
    } devs[6];

    devs[0].cat = "Processors";
    devs[0].dev = "NVIDIA Tegra 4 (T114) Quad-Core ARM Cortex-A15";
    snprintf(devs[0].detail, sizeof(devs[0].detail), "Active | Cache L1/L2 Write-Back | NEON/VFPv4");
    devs[0].col = 0x0038BDF8;

    devs[1].cat = "Display Adapters";
    devs[1].dev = "Tegra 4 DC0 Accelerated Framebuffer (1920x1080)";
    snprintf(devs[1].detail, sizeof(devs[1].detail), "%s", dc_gfx_status_str());
    devs[1].col = 0x0010B981;

    devs[2].cat = "Storage Controllers";
    devs[2].dev = "Tegra SDMMC (eMMC + microSD) & USB Mass Storage";
    snprintf(devs[2].detail, sizeof(devs[2].detail), "%d active block device(s) detected", block_count());
    devs[2].col = 0x00F59E0B;

    devs[3].cat = "Human Interface Devices";
    devs[3].dev = "Atmel mXT1664S I2C-HID Touch + USB KBD/Mouse";
    snprintf(devs[3].detail, sizeof(devs[3].detail), "%s", touch_dbg);
    devs[3].col = 0x00A855F7;

    devs[4].cat = "Sound & Game Controllers";
    devs[4].dev = "Tegra AHUB/I2S1 + Wolfson WM8962BE + USB Gamepad";
    snprintf(devs[4].detail, sizeof(devs[4].detail), "%s | USB Pad: %s",
             audio_status_str(), gp.connected ? "CONNECTED" : "Ready (plug USB)");
    devs[4].col = 0x00EC4899;

    devs[5].cat = "Network Adapters";
    devs[5].dev = "Marvell Avastar 88W8897 Wi-Fi / USB RNDIS";
    snprintf(devs[5].detail, sizeof(devs[5].detail), "Interfaces: %d | Default: %s | IP: %s",
             net_if_count(), nd ? nd->name : "none", ipbuf);
    devs[5].col = 0x0006B6D4;

    fb_draw_text(cx, 88, "SURFACE 2 HARDWARE TREE (Live Kernel Driver Status)", 0x00C084FC, 0, 2);
    for (int i = 0; i < 6; i++) {
        u32 ry = 128u + (u32)i * 110u;
        fb_draw_round_card(cx, ry, cw, 96, 12, devs[i].col, 0x00131D30, 0x000C1320);
        fb_fill_rect(cx + 12, ry + 14, 6, 68, devs[i].col);
        fb_draw_text(cx + 30, ry + 14, devs[i].cat, devs[i].col, 0, 1);
        fb_draw_text(cx + 30, ry + 34, devs[i].dev, 0x00FFFFFF, 0, 2);
        fb_draw_text(cx + 30, ry + 64, devs[i].detail, 0x0094A3B8, 0, 1);
    }
}

/* ---------------- Tab 5: Control Panel ---------------- */

static void draw_tab_ctrlpnl(u32 cx, u32 cw)
{
    char buf[64];
    int bl = fb_get_backlight();
    int vol = audio_get_volume();
    int muted = audio_is_muted();

    /* Display Brightness Card */
    fb_draw_round_card(cx, 88, cw, 130, 14, 0x0006B6D4, 0x00122030, 0x000B1420);
    snprintf(buf, sizeof(buf), "DISPLAY BRIGHTNESS: %d%%", bl);
    fb_draw_text(cx + 22, 106, buf, 0x00FFFFFF, 0, 2);
    fb_draw_bar(cx + 22, 142, cw - 360, 28, bl, 0x0006B6D4, 0x000F172A);
    fb_draw_round_card(cx + cw - 310, 134, 135, 44, 10, 0x0038BDF8, 0x00182B44, 0x00101D30);
    fb_draw_text(cx + cw - 282, 148, "-10%", 0x00FFFFFF, 0, 2);
    fb_draw_round_card(cx + cw - 160, 134, 135, 44, 10, 0x0038BDF8, 0x00182B44, 0x00101D30);
    fb_draw_text(cx + cw - 132, 148, "+10%", 0x00FFFFFF, 0, 2);

    /* Audio Volume Card */
    fb_draw_round_card(cx, 238, cw, 130, 14, 0x0010B981, 0x0010221C, 0x000A1612);
    snprintf(buf, sizeof(buf), "SPEAKER VOLUME: %d%% (%s)", vol, muted ? "MUTED" : "ACTIVE");
    fb_draw_text(cx + 22, 256, buf, 0x00FFFFFF, 0, 2);
    fb_draw_bar(cx + 22, 292, cw - 490, 28, muted ? 0 : vol, 0x0010B981, 0x000F172A);
    fb_draw_round_card(cx + cw - 445, 284, 100, 44, 10, 0x0010B981, 0x00152D24, 0x000E1F19);
    fb_draw_text(cx + cw - 422, 298, "-10", 0x00FFFFFF, 0, 2);
    fb_draw_round_card(cx + cw - 335, 284, 100, 44, 10, 0x0010B981, 0x00152D24, 0x000E1F19);
    fb_draw_text(cx + cw - 312, 298, "+10", 0x00FFFFFF, 0, 2);
    fb_draw_round_card(cx + cw - 225, 284, 100, 44, 10, 0x00F59E0B, 0x002C2210, 0x001E170A);
    fb_draw_text(cx + cw - 208, 298, muted ? "UNMT" : "MUTE", 0x00FFFFFF, 0, 2);
    fb_draw_round_card(cx + cw - 115, 284, 95, 44, 10, 0x0038BDF8, 0x00162840, 0x000E1B2C);
    fb_draw_text(cx + cw - 98, 298, "BEEP", 0x00FFFFFF, 0, 2);

    /* Quick Admin Applets */
    fb_draw_text(cx, 396, "QUICK SYSTEM TOOLS & POWER", 0x0038BDF8, 0, 2);
    static const char *qname[6] = {
        "Touch Calibrator", "Wi-Fi Settings", "Wi-Fi OTA Update",
        "RetroEmu Console", "Reboot Tablet",  "Power Off"
    };
    static const u32 qcol[6] = {
        0x0006B6D4, 0x003B82F6, 0x0010B981,
        0x008B5CF6, 0x00F59E0B, 0x00EF4444
    };
    for (int i = 0; i < 6; i++) {
        u32 col = (u32)(i % 3);
        u32 row = (u32)(i / 3);
        u32 bw = (cw - 32) / 3;
        u32 bx = cx + col * (bw + 16);
        u32 by = 434u + row * 94u;
        fb_draw_round_card(bx, by, bw, 76, 12, qcol[i], 0x00182438, 0x00101826);
        fb_draw_text(bx + 22, by + 28, qname[i], 0x00FFFFFF, 0, 2);
    }
}

/* ---------------- Tab 6: System Config Viewer ---------------- */

static void draw_tab_sysconf(u32 cx, u32 cw)
{
    u32 h = fb_height();
    fb_draw_text(cx, 88, "SYSTEM CONFIGURATION & BOOT FILES", 0x00F472B6, 0, 2);

    for (int i = 0; i < 5; i++) {
        u32 ry = 124u + (u32)i * 46u;
        int sel = (i == g_cfg_sel);
        fb_draw_box(cx, ry, cw, 38, sel ? 0x00EC4899 : 0x0026364E,
                    sel ? 0x002A1830 : 0x00111928);
        fb_draw_text(cx + 16, ry + 11, g_cfg_names[i], 0x00FFFFFF, 0, 2);
    }

    fb_draw_round_card(cx, 370, cw, h - 424, 12, 0x00EC4899, 0x000D1220, 0x00080C16);
    u8 buf[1024];
    u32 got = 0;
    if (vfs_read_file(g_cfg_paths[g_cfg_sel], buf, sizeof(buf) - 1, &got) == 0) {
        buf[got] = 0;
        u32 y = 388;
        const char *p = (const char *)buf;
        while (*p && y + 18 < h - 64) {
            char line[112];
            u32 k = 0;
            while (*p && *p != '\n' && k < sizeof(line) - 1) {
                if (*p != '\r') line[k++] = *p;
                p++;
            }
            if (*p == '\n') p++;
            line[k] = 0;
            fb_draw_text(cx + 18, y, line, 0x00E2E8F0, 0, 2);
            y += 24;
        }
    } else {
        fb_draw_text(cx + 22, 400, "(File not present on current ESP mount)", 0x0094A3B8, 0, 2);
    }
}

/* ---------------- App Callbacks ---------------- */

static void ws_enter(void)
{
    g_viewing = 0;
    g_hex_mode = 0;
    g_del_armed = 0;
    g_disk_wipe_armed = 0;
    fe_refresh();
    disk_load_selected();
}

static void ws_draw(void)
{
    u32 w = fb_width();
    u32 cx = 272;
    u32 cw = (w > 300) ? (w - cx - 22) : 320;

    ui_draw_app_chrome("WinSuite - Explorer & System Manager", g_status, 0x003B82F6,
                       "Explorer | Disk Manager | Task Manager | Device Manager | Control Panel | Config");
    draw_sidebar();

    switch (g_tab) {
    case TAB_EXPLORER: draw_tab_explorer(cx, cw); break;
    case TAB_DISKMGR:  draw_tab_diskmgr(cx, cw);  break;
    case TAB_TASKMGR:  draw_tab_taskmgr(cx, cw);  break;
    case TAB_DEVMGR:   draw_tab_devmgr(cx, cw);   break;
    case TAB_CTRLPNL:  draw_tab_ctrlpnl(cx, cw);  break;
    case TAB_SYSCONF:  draw_tab_sysconf(cx, cw);  break;
    default: break;
    }
}

static void ws_tick(u32 now_ms)
{
    if (g_tab == TAB_TASKMGR && (u32)(now_ms - g_last_tm_refresh) >= 1000u) {
        g_last_tm_refresh = now_ms;
        app_request_redraw();
    }
}

static void ws_touch(u16 x, u16 y, int pressed, u8 gesture)
{
    u32 w = fb_width();
    u32 cx = 272;
    u32 cw = (w > 300) ? (w - cx - 22) : 320;

    if (!pressed) return;
    if (gesture == TOUCH_GESTURE_EDGE_BACK) {
        if (g_viewing) { g_viewing = 0; app_request_redraw(); return; }
        app_return_home();
        return;
    }

    /* Sidebar Tab Switching */
    if (x >= 24 && x <= 246 && y >= 124) {
        int ti = (int)((y - 124) / 68);
        if (ti >= 0 && ti < TAB_COUNT) {
            g_tab = (enum ws_tab)ti;
            g_viewing = 0;
            g_del_armed = 0;
            g_disk_wipe_armed = 0;
            audio_play_sfx(SFX_SELECT);
            if (g_tab == TAB_DISKMGR) disk_load_selected();
            if (g_tab == TAB_EXPLORER) fe_refresh();
            app_request_redraw();
            return;
        }
    }

    if (x < cx) return;

    if (g_tab == TAB_EXPLORER) {
        if (g_viewing) {
            if (ui_hit_rect(x, y, cx, 84, 180, 44)) {
                g_viewing = 0;
                app_request_redraw();
            }
            return;
        }
        /* Quick-Access Bar */
        if (y >= 84 && y <= 126) {
            static const char *qa[5] = { "/", "/ROMS", "/SRTOS", "/SERVICES", "/FIRMWARE" };
            int qi = (int)((x - cx) / 150u);
            if (qi >= 0 && qi < 5) {
                strlcpy(g_cwd, qa[qi], sizeof(g_cwd));
                g_sel = 0;
                fe_refresh();
                audio_play_sfx(SFX_SELECT);
                app_request_redraw();
                return;
            }
        }
        /* Action Toolbar */
        if (y >= 134 && y <= 178) {
            int ai = (int)((x - cx) / 150u);
            if (ai == 0) fe_activate(g_sel);
            else if (ai == 1) fe_copy_selected();
            else if (ai == 2) fe_paste_clipboard();
            else if (ai == 3) fe_new_folder();
            else if (ai == 4) fe_delete_selected();
            app_request_redraw();
            return;
        }
        /* File List rows */
        if (y >= 190) {
            int idx = (int)((y - 190) / 44);
            if (idx >= 0 && idx < g_count) {
                if (idx == g_sel) {
                    fe_activate(idx);
                } else {
                    g_sel = idx;
                    g_del_armed = 0;
                    app_request_redraw();
                }
            }
        }
        return;
    }

    if (g_tab == TAB_DISKMGR) {
        /* Disk selector buttons */
        if (y >= 84 && y <= 134) {
            int di = (int)((x - cx) / 220u);
            if (di >= 0 && di < block_count() && di < 4) {
                g_disk_sel = di;
                disk_load_selected();
                if (g_hex_mode) disk_read_hex_lba(0);
                audio_play_sfx(SFX_SELECT);
                app_request_redraw();
                return;
            }
        }
        /* Disk Action buttons */
        if (y >= 144 && y <= 190) {
            int ai = (int)((x - cx) / 215u);
            if (ai == 0) {
                disk_load_selected();
                audio_play_sfx(SFX_SELECT);
            } else if (ai == 1) {
                g_hex_mode = !g_hex_mode;
                if (g_hex_mode) disk_read_hex_lba(0);
                audio_play_sfx(SFX_SELECT);
            } else if (ai == 2) {
                sys_restore_windows_boot(g_status, sizeof(g_status));
            } else if (ai == 3) {
                if (!g_disk_wipe_armed) {
                    g_disk_wipe_armed = 1;
                    snprintf(g_status, sizeof(g_status),
                             "WARNING: Tap CONFIRM ZERO again to wipe eMMC MBR/GPT!");
                } else {
                    g_disk_wipe_armed = 0;
                    sys_wipe_emmc(0, g_status, sizeof(g_status));
                    disk_load_selected();
                }
            }
            app_request_redraw();
            return;
        }
        if (g_hex_mode && y >= 236 && y <= 278) {
            int ni = (int)((x - cx) / 170u);
            if (ni == 0) disk_read_hex_lba(0);
            else if (ni == 1) disk_read_hex_lba(1);
            else if (ni == 2 && g_hex_lba > 0) disk_read_hex_lba(g_hex_lba - 1);
            else if (ni == 3) disk_read_hex_lba(g_hex_lba + 1);
            app_request_redraw();
        }
        return;
    }

    if (g_tab == TAB_TASKMGR) {
        if (y >= 368) {
            int idx = (int)((y - 368) / 42);
            if (idx >= 0 && idx < app_count()) {
                const struct srt_app *a = app_at(idx);
                if (a && strcmp(a->id, "files") != 0) {
                    app_launch(a->id);
                }
            }
        }
        return;
    }

    if (g_tab == TAB_CTRLPNL) {
        /* Brightness -10 / +10 */
        if (ui_hit_rect(x, y, cx + cw - 310, 134, 135, 44)) {
            fb_set_backlight(fb_get_backlight() - 10);
            audio_play_sfx(SFX_SELECT);
            app_request_redraw();
            return;
        }
        if (ui_hit_rect(x, y, cx + cw - 160, 134, 135, 44)) {
            fb_set_backlight(fb_get_backlight() + 10);
            audio_play_sfx(SFX_SELECT);
            app_request_redraw();
            return;
        }
        /* Volume -10 / +10 / Mute / Beep */
        if (ui_hit_rect(x, y, cx + cw - 445, 284, 100, 44)) {
            audio_set_volume(audio_get_volume() - 10);
            app_request_redraw();
            return;
        }
        if (ui_hit_rect(x, y, cx + cw - 335, 284, 100, 44)) {
            audio_set_volume(audio_get_volume() + 10);
            app_request_redraw();
            return;
        }
        if (ui_hit_rect(x, y, cx + cw - 225, 284, 100, 44)) {
            audio_set_muted(!audio_is_muted());
            app_request_redraw();
            return;
        }
        if (ui_hit_rect(x, y, cx + cw - 115, 284, 95, 44)) {
            audio_play_sfx(SFX_POWERUP);
            return;
        }
        /* Quick System Tools 3x2 grid */
        if (y >= 434 && y <= 610) {
            u32 bw = (cw - 32) / 3;
            int col = (int)((x - cx) / (bw + 16));
            int row = (int)((y - 434) / 94);
            int qi = row * 3 + col;
            if (col >= 0 && col < 3 && row >= 0 && row < 2) {
                if (qi == 0) app_launch("touchcal");
                else if (qi == 1) app_launch("wifi");
                else if (qi == 2) app_launch("ota");
                else if (qi == 3) app_launch("emu");
                else if (qi == 4) reboot_now();
                else if (qi == 5) poweroff_now();
            }
        }
        return;
    }

    if (g_tab == TAB_SYSCONF) {
        if (y >= 124 && y < 124 + 5 * 46) {
            g_cfg_sel = (int)((y - 124) / 46);
            audio_play_sfx(SFX_SELECT);
            app_request_redraw();
        }
    }
}

static void ws_key(u8 hid_code, u8 mods, char ch, int pressed)
{
    (void)mods;
    if (!pressed) return;
    if (ch >= '1' && ch <= '6') {
        g_tab = (enum ws_tab)(ch - '1');
        g_viewing = 0;
        if (g_tab == TAB_DISKMGR) disk_load_selected();
        app_request_redraw();
        return;
    }
    if (g_tab == TAB_EXPLORER && !g_viewing) {
        if (hid_code == 0x52 && g_count > 0) { /* Up */
            g_sel = (g_sel + g_count - 1) % g_count;
            app_request_redraw();
        } else if (hid_code == 0x51 && g_count > 0) { /* Down */
            g_sel = (g_sel + 1) % g_count;
            app_request_redraw();
        } else if (hid_code == 0x28) { /* Enter */
            fe_activate(g_sel);
        } else if (hid_code == 0x2A) { /* Backspace */
            fe_go_up();
            app_request_redraw();
        }
    } else if (g_viewing && hid_code == 0x2A) {
        g_viewing = 0;
        app_request_redraw();
    }
}

static void ws_button(u8 hw_btn)
{
    if (hw_btn == HW_BTN_VOL_UP) {
        if (g_tab == TAB_EXPLORER && !g_viewing && g_count > 0) {
            g_sel = (g_sel + g_count - 1) % g_count;
        } else {
            g_tab = (enum ws_tab)(((int)g_tab + TAB_COUNT - 1) % TAB_COUNT);
            if (g_tab == TAB_DISKMGR) disk_load_selected();
        }
        app_request_redraw();
    } else if (hw_btn == HW_BTN_VOL_DOWN) {
        if (g_tab == TAB_EXPLORER && !g_viewing && g_count > 0) {
            g_sel = (g_sel + 1) % g_count;
        } else {
            g_tab = (enum ws_tab)(((int)g_tab + 1) % TAB_COUNT);
            if (g_tab == TAB_DISKMGR) disk_load_selected();
        }
        app_request_redraw();
    } else if (hw_btn == HW_BTN_WINDOWS) {
        if (g_tab == TAB_EXPLORER && !g_viewing) fe_activate(g_sel);
        else { g_viewing = 0; app_request_redraw(); }
    }
}

static const struct srt_app g_app_files = {
    .id        = "files",
    .title     = "WinSuite",
    .subtitle  = "Explorer, Disk & Task Mgr",
    .badge     = "WIN",
    .accent    = 0x003B82F6,
    .on_enter  = ws_enter,
    .on_draw   = ws_draw,
    .on_touch  = ws_touch,
    .on_key    = ws_key,
    .on_button = ws_button,
    .on_tick   = ws_tick,
};

void app_files_register(void)
{
    app_register(&g_app_files);
}
