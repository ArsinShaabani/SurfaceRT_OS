/*
 * SurfaceRT_OS - Touch File Explorer (Modular App)
 *
 * Full VFS / FAT32 browser with:
 *   - Directory navigation (tap folder to enter, ".. UP" to go up)
 *   - One-tap .SVC dynamic module loader
 *   - One-tap .CH8 ROM launch in Retro Console
 *   - Built-in Text Viewer & Hex/CRC32 Inspector
 */
#include <srtos/app.h>
#include <srtos/kernel.h>
#include <srtos/fb.h>
#include <srtos/input.h>
#include <srtos/vfs.h>
#include <srtos/svc.h>
#include <srtos/ota.h>
#include <srtos/string.h>

#define MAX_ENTRIES 32

struct fe_entry {
    char name[48];
    u32 size;
    u32 type;
};

static char g_cwd[128] = "/";
static struct fe_entry g_entries[MAX_ENTRIES];
static int g_count;
static int g_sel;
static int g_viewing; /* 0=list, 1=text/hex viewer */
static char g_view_path[160];
static char g_status[96] = "Tap a folder to open, .SVC to load, .CH8 to play, or file to view";
static u8 g_preview[1024];
static u32 g_preview_len;
static u32 g_preview_crc;

static int has_ext_ci(const char *name, const char *ext)
{
    size_t nl = strlen(name), el = strlen(ext), i;
    if (nl < el) return 0;
    for (i = 0; i < el; i++) {
        char a = name[nl - el + i], b = ext[i];
        if (a >= 'A' && a <= 'Z') a = (char)(a - 'A' + 'a');
        if (b >= 'A' && b <= 'Z') b = (char)(b - 'A' + 'a');
        if (a != b) return 0;
    }
    return 1;
}

static void fe_refresh(void)
{
    struct vfs_node *dir = vfs_lookup(g_cwd);
    u32 idx = 0;
    g_count = 0;
    g_sel = 0;

    if (strcmp(g_cwd, "/") != 0) {
        strlcpy(g_entries[g_count].name, "..", sizeof(g_entries[0].name));
        g_entries[g_count].size = 0;
        g_entries[g_count].type = VFS_DIR;
        g_count++;
    }
    if (!dir || !dir->ops.readdir) {
        snprintf(g_status, sizeof(g_status), "Cannot list %s (not mounted?)", g_cwd);
        return;
    }
    while (g_count < MAX_ENTRIES) {
        char name[48];
        u32 sz = 0, tp = 0;
        if (dir->ops.readdir(dir, idx++, name, sizeof(name), &sz, &tp) != 0) {
            break;
        }
        if (strcmp(name, ".") == 0 || strcmp(name, "..") == 0) {
            continue;
        }
        strlcpy(g_entries[g_count].name, name, sizeof(g_entries[0].name));
        g_entries[g_count].size = sz;
        g_entries[g_count].type = tp;
        g_count++;
    }
    snprintf(g_status, sizeof(g_status), "%s  (%d item(s))", g_cwd, g_count);
}

static void fe_build_path(char *out, size_t cap, const char *name)
{
    if (strcmp(g_cwd, "/") == 0) {
        snprintf(out, cap, "/%s", name);
    } else {
        snprintf(out, cap, "%s/%s", g_cwd, name);
    }
}

static void fe_go_up(void)
{
    char *slash = strrchr(g_cwd, '/');
    if (slash && slash != g_cwd) {
        *slash = 0;
    } else {
        strlcpy(g_cwd, "/", sizeof(g_cwd));
    }
    fe_refresh();
}

static void fe_activate(int idx)
{
    char full[160];
    if (idx < 0 || idx >= g_count) {
        return;
    }
    if (strcmp(g_entries[idx].name, "..") == 0) {
        fe_go_up();
        app_request_redraw();
        return;
    }
    fe_build_path(full, sizeof(full), g_entries[idx].name);
    if (g_entries[idx].type == VFS_DIR) {
        strlcpy(g_cwd, full, sizeof(g_cwd));
        fe_refresh();
        app_request_redraw();
        return;
    }

    /* Smart file action */
    if (has_ext_ci(full, ".svc")) {
        if (svc_load_module(full) == 0) {
            snprintf(g_status, sizeof(g_status), "Loaded module: %s [OK]", full);
        } else {
            snprintf(g_status, sizeof(g_status), "Failed loading module: %s", full);
        }
        app_request_redraw();
        return;
    }
    if (has_ext_ci(full, ".nes") || has_ext_ci(full, ".rom") ||
        has_ext_ci(full, ".smd") || has_ext_ci(full, ".md") ||
        has_ext_ci(full, ".gen")) {
        if (app_emu_load_rom_file(full) == 0) {
            return;
        }
    }
    if (has_ext_ci(full, ".ch8")) {
        if (app_retro_load_rom_file(full) == 0) {
            return;
        }
    }

    /* Open preview (Text or Hex + CRC32) */
    g_preview_len = 0;
    if (vfs_read_file(full, g_preview, sizeof(g_preview) - 1, &g_preview_len) == 0) {
        g_preview[g_preview_len] = 0;
        g_preview_crc = ota_crc32(g_preview, g_preview_len);
        strlcpy(g_view_path, full, sizeof(g_view_path));
        g_viewing = 1;
    } else {
        snprintf(g_status, sizeof(g_status), "Cannot read %s", full);
    }
    app_request_redraw();
}

static void fe_enter(void)
{
    g_viewing = 0;
    fe_refresh();
}

static void fe_draw(void)
{
    u32 w = fb_width();
    int i;

    ui_draw_app_chrome("File Explorer", g_status, 0x00F39C12,
                       "Tap folder/file | .SVC plugin | .NES/.ROM/.SMD -> RetroEmu | .CH8 -> Console");

    if (g_viewing) {
        char hdr[128];
        int is_text = 1;
        u32 j;
        for (j = 0; j < g_preview_len && j < 128u; j++) {
            u8 c = g_preview[j];
            if (c < 9 || (c > 13 && c < 32) || c > 126) {
                is_text = 0;
                break;
            }
        }
        fb_draw_box(32, 80, 180, 38, 0x00F39C12, 0x002A2010);
        fb_draw_text(48, 91, "< BACK LIST", 0x00FFFFFF, 0, 2);

        snprintf(hdr, sizeof(hdr), "%s | %u B preview | CRC32 %08x | %s",
                 g_view_path, g_preview_len, g_preview_crc, is_text ? "TEXT" : "HEX");
        fb_draw_text(228, 91, hdr, 0x00FFE090, 0, 2);

        if (is_text) {
            u32 y = 136;
            const char *p = (const char *)g_preview;
            while (*p && y + 20 < fb_height() - 40) {
                char line[104];
                u32 k = 0;
                while (*p && *p != '\n' && k < sizeof(line) - 1) {
                    if (*p != '\r') line[k++] = *p;
                    p++;
                }
                if (*p == '\n') p++;
                line[k] = 0;
                fb_draw_text(36, y, line, 0x00D8E8F8, 0, 1);
                y += 16;
            }
        } else {
            u32 off, y = 136;
            for (off = 0; off < g_preview_len && y + 20 < fb_height() - 40; off += 16) {
                char line[96];
                int pos = snprintf(line, sizeof(line), "%04x: ", off);
                u32 b;
                for (b = 0; b < 16 && off + b < g_preview_len; b++) {
                    pos += snprintf(line + pos, sizeof(line) - (size_t)pos,
                                    "%02x ", g_preview[off + b]);
                }
                fb_draw_text(36, y, line, 0x0080E0FF, 0, 1);
                y += 18;
            }
        }
        return;
    }

    for (i = 0; i < g_count && i < 12; i++) {
        u32 y = 84u + (u32)i * 44u;
        u32 fill = (i == g_sel) ? 0x001F354C : 0x00101824;
        u32 border = (i == g_sel) ? 0x00F39C12 : 0x00243448;
        char row[112];
        const char *tag = (g_entries[i].type == VFS_DIR) ? "[DIR]"
                          : has_ext_ci(g_entries[i].name, ".svc") ? "[SVC]"
                          : (has_ext_ci(g_entries[i].name, ".nes") ||
                             has_ext_ci(g_entries[i].name, ".rom") ||
                             has_ext_ci(g_entries[i].name, ".smd") ||
                             has_ext_ci(g_entries[i].name, ".md")  ||
                             has_ext_ci(g_entries[i].name, ".ch8")) ? "[ROM]"
                          : "[FILE]";
        if (g_entries[i].type == VFS_DIR) {
            snprintf(row, sizeof(row), "%-6s  %s", tag, g_entries[i].name);
        } else {
            snprintf(row, sizeof(row), "%-6s  %-34s  %u bytes",
                     tag, g_entries[i].name, g_entries[i].size);
        }
        fb_draw_box(32, y, w > 64 ? w - 64 : 600, 38, border, fill);
        fb_draw_text(48, y + 11, row,
                     g_entries[i].type == VFS_DIR ? 0x00FFD070 : 0x00E0F0FF,
                     0, 2);
    }
}

static void fe_touch(u16 x, u16 y, int pressed, u8 gesture)
{
    int i;
    if (gesture == TOUCH_GESTURE_EDGE_BACK ||
        (!pressed && ui_hit_rect(x, y, 12, 12, 112, 40))) {
        if (g_viewing) {
            g_viewing = 0;
            app_request_redraw();
        } else {
            app_return_home();
        }
        return;
    }
    if (pressed) return;

    if (g_viewing) {
        if (ui_hit_rect(x, y, 32, 80, 180, 38)) {
            g_viewing = 0;
            app_request_redraw();
        }
        return;
    }

    for (i = 0; i < g_count && i < 12; i++) {
        u32 ry = 84u + (u32)i * 44u;
        if (ui_hit_rect(x, y, 32, ry, fb_width() > 64 ? fb_width() - 64 : 600, 38)) {
            g_sel = i;
            fe_activate(i);
            return;
        }
    }
}

static void fe_button(u8 hw_btn)
{
    if (g_viewing) {
        g_viewing = 0;
        app_request_redraw();
        return;
    }
    if (hw_btn == HW_BTN_VOL_UP && g_count > 0) {
        g_sel = (g_sel + g_count - 1) % g_count;
        app_request_redraw();
    } else if (hw_btn == HW_BTN_VOL_DOWN && g_count > 0) {
        g_sel = (g_sel + 1) % g_count;
        app_request_redraw();
    } else if (hw_btn == HW_BTN_WINDOWS) {
        fe_activate(g_sel);
    }
}

static const struct srt_app g_app_files = {
    .id = "files",
    .title = "File Explorer",
    .subtitle = "Browse FAT32, Load .SVC & ROMs",
    .badge = "FILE",
    .accent = 0x00F39C12,
    .on_enter = fe_enter,
    .on_draw = fe_draw,
    .on_touch = fe_touch,
    .on_button = fe_button,
};

void app_files_register(void)
{
    app_register(&g_app_files);
}
