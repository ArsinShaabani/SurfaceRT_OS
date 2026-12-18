/*
 * SurfaceRT_OS - Global On-Screen Touch Keyboard (OSK)
 */
#include <srtos/osk.h>
#include <srtos/fb.h>
#include <srtos/audio.h>
#include <srtos/string.h>

static const char *g_rows_lower[3] = {
    "qwertyuiop",
    "asdfghjkl-",
    "zxcvbnm./_",
};

static const char *g_rows_upper[3] = {
    "QWERTYUIOP",
    "ASDFGHJKL=",
    "ZXCVBNM:/?",
};

static const char *g_rows_sym[3] = {
    "1234567890",
    "!@#$%^&*()",
    "-+=[]{};:'",
};

u32 osk_top_y(void)
{
    u32 h = fb_height();
    return (h > 360u) ? (h - 330u) : 140u;
}

void osk_init(struct osk_state *st)
{
    if (!st) return;
    memset(st, 0, sizeof(*st));
    st->last_key_row = -1;
    st->last_key_col = -1;
}

void osk_draw(const struct osk_state *st)
{
    if (!st || !st->visible) return;
    u32 w = fb_width();
    u32 top = osk_top_y();
    u32 panel_h = fb_height() - top;
    const char **rows = st->symbols ? g_rows_sym : (st->shift ? g_rows_upper : g_rows_lower);

    /* Sleek glass keyboard dock */
    fb_draw_round_card(16, top, w - 32, panel_h - 8, 16, 0x0038BDF8, 0x00121B2E, 0x000A101D);

    u32 kw = (w - 84u) / 10u;
    u32 kh = 62u;
    for (int r = 0; r < 3; r++) {
        u32 ry = top + 14u + (u32)r * (kh + 10u);
        for (int c = 0; c < 10; c++) {
            u32 kx = 32u + (u32)c * kw;
            char ch[2] = { rows[r][c], 0 };
            int hi = (st->last_key_row == r && st->last_key_col == c);
            fb_draw_round_card(kx, ry, kw - 8u, kh, 10,
                               hi ? 0x0038BDF8 : 0x002B3D58,
                               hi ? 0x0022466E : 0x001A263C,
                               hi ? 0x00152E4A : 0x00111A2B);
            fb_draw_text(kx + (kw - 8u) / 2u - 8u, ry + 20u, ch, 0x00FFFFFF, 0, 3);
        }
    }

    /* Bottom row: SHIFT | 123 | SPACE | BKSP | ENTER | HIDE */
    u32 by = top + 14u + 3u * (kh + 10u);
    u32 bw = w - 64u;
    struct { u32 x, w; const char *lbl; u32 bdr; } sp[6] = {
        { 32u,                 bw * 14u / 100u, st->shift ? "SHIFT*" : "SHIFT",  st->shift ? 0x0038BDF8 : 0x00334155 },
        { 32u + bw * 15u / 100u, bw * 12u / 100u, st->symbols ? "ABC" : "123",   st->symbols ? 0x00F59E0B : 0x00334155 },
        { 32u + bw * 28u / 100u, bw * 34u / 100u, "SPACE",                       0x00334155 },
        { 32u + bw * 63u / 100u, bw * 12u / 100u, "BKSP",                        0x00EF4444 },
        { 32u + bw * 76u / 100u, bw * 12u / 100u, "ENTER",                       0x0010B981 },
        { 32u + bw * 89u / 100u, bw * 11u / 100u, "HIDE",                        0x0064748B },
    };
    for (int i = 0; i < 6; i++) {
        fb_draw_round_card(sp[i].x, by, sp[i].w, kh, 10, sp[i].bdr, 0x001D2A42, 0x00121B2C);
        fb_draw_text(sp[i].x + 14u, by + 22u, sp[i].lbl, 0x00FFFFFF, 0, 2);
    }
}

int osk_handle_touch(struct osk_state *st, u16 x, u16 y, int pressed)
{
    if (!st || !st->visible) return OSK_KEY_NONE;
    if (!pressed) {
        st->last_key_row = -1;
        st->last_key_col = -1;
        return OSK_KEY_NONE;
    }

    u32 w = fb_width();
    u32 top = osk_top_y();
    if (y < top) return OSK_KEY_NONE;

    const char **rows = st->symbols ? g_rows_sym : (st->shift ? g_rows_upper : g_rows_lower);
    u32 kw = (w - 84u) / 10u;
    u32 kh = 62u;

    for (int r = 0; r < 3; r++) {
        u32 ry = top + 14u + (u32)r * (kh + 10u);
        if (y >= ry && y <= ry + kh && x >= 32u) {
            int c = (int)((x - 32u) / kw);
            if (c >= 0 && c < 10) {
                st->last_key_row = r;
                st->last_key_col = c;
                audio_play_sfx(SFX_SELECT);
                return (int)(u8)rows[r][c];
            }
        }
    }

    u32 by = top + 14u + 3u * (kh + 10u);
    if (y >= by && y <= by + kh && x >= 32u) {
        u32 bw = w - 64u;
        u32 rel = (u32)(x - 32u) * 100u / (bw ? bw : 1u);
        audio_play_sfx(SFX_SELECT);
        if (rel < 15u) { st->shift = !st->shift; return OSK_KEY_NONE; }
        if (rel < 28u) { st->symbols = !st->symbols; return OSK_KEY_NONE; }
        if (rel < 63u) return ' ';
        if (rel < 76u) return OSK_KEY_BKSP;
        if (rel < 89u) return OSK_KEY_ENTER;
        st->visible = 0;
        return OSK_KEY_HIDE;
    }
    return OSK_KEY_NONE;
}
