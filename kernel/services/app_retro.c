/*
 * SurfaceRT_OS - SHIELD Gaming Console Hub (60 FPS Zero-Flicker + Audio + Gamepad)
 *
 * Includes:
 *   - Game 0: Surface Breakout (60 fps dirty-rect + SFX)
 *   - Game 1: Star Defender / Space Invaders (60 fps fleet shooter + SFX)
 *   - Game 2: Turbo Snake 1080p (60 fps arcade snake + SFX)
 *   - Game 3: Real CHIP-8 Virtual Machine (fb_blit_scaled + CRT scanlines + /ROMS)
 *
 * Unified Input: USB Gamepad (Xbox 360 / HID) + Keyboard + Touch Pad + Buttons.
 */
#include <srtos/app.h>
#include <srtos/string.h>
#ifndef SRTOS_HOST
#include <srtos/kernel.h>
#include <srtos/fb.h>
#include <srtos/input.h>
#include <srtos/audio.h>
#include <srtos/vfs.h>
#include <srtos/clock.h>
#include <srtos/soc.h>
#endif

/* ------------------------------------------- Portable CHIP-8 Core (C99) --- */
#define CHIP8_W 64
#define CHIP8_H 32

struct chip8_vm {
    u8 mem[4096];
    u8 v[16];
    u16 I;
    u16 pc;
    u16 stack[16];
    u8 sp;
    u8 dt;
    u8 st;
    u8 keys[16];
    u8 fb[CHIP8_W * CHIP8_H];
    u32 rng;
    u32 cycles;
};

static const u8 chip8_font[80] = {
    0xF0,0x90,0x90,0x90,0xF0, 0x20,0x60,0x20,0x20,0x70,
    0xF0,0x10,0xF0,0x80,0xF0, 0xF0,0x10,0xF0,0x10,0xF0,
    0x90,0x90,0xF0,0x10,0x10, 0xF0,0x80,0xF0,0x10,0xF0,
    0xF0,0x80,0xF0,0x90,0xF0, 0xF0,0x10,0x20,0x40,0x40,
    0xF0,0x90,0xF0,0x90,0xF0, 0xF0,0x90,0xF0,0x10,0xF0,
    0xF0,0x90,0xF0,0x90,0x90, 0xE0,0x90,0xE0,0x90,0xE0,
    0xF0,0x80,0x80,0x80,0xF0, 0xE0,0x90,0x90,0x90,0xE0,
    0xF0,0x80,0xF0,0x80,0xF0, 0xF0,0x80,0xF0,0x80,0x80
};

void chip8_init(struct chip8_vm *vm)
{
    memset(vm, 0, sizeof(*vm));
    memcpy(vm->mem + 0x50, chip8_font, sizeof(chip8_font));
    vm->pc = 0x200;
    vm->rng = 0x1337BEEFu;
}

int chip8_load_rom(struct chip8_vm *vm, const u8 *rom, u32 len)
{
    if (!vm || !rom || len == 0 || len > (4096u - 0x200u)) {
        return -1;
    }
    chip8_init(vm);
    memcpy(vm->mem + 0x200, rom, len);
    return 0;
}

void chip8_step(struct chip8_vm *vm)
{
    u16 op, nnn;
    u8 x, y, n, kk;

    if (!vm || vm->pc > 4094u) return;
    op = ((u16)vm->mem[vm->pc] << 8) | vm->mem[vm->pc + 1u];
    vm->pc = (u16)(vm->pc + 2u);
    vm->cycles++;

    nnn = op & 0x0FFFu;
    x = (u8)((op >> 8) & 0x0Fu);
    y = (u8)((op >> 4) & 0x0Fu);
    n = (u8)(op & 0x0Fu);
    kk = (u8)(op & 0xFFu);

    switch (op & 0xF000u) {
    case 0x0000u:
        if (op == 0x00E0u) memset(vm->fb, 0, sizeof(vm->fb));
        else if (op == 0x00EEu && vm->sp > 0) vm->pc = vm->stack[--vm->sp];
        break;
    case 0x1000u: vm->pc = nnn; break;
    case 0x2000u:
        if (vm->sp < 16) { vm->stack[vm->sp++] = vm->pc; vm->pc = nnn; }
        break;
    case 0x3000u: if (vm->v[x] == kk) vm->pc += 2u; break;
    case 0x4000u: if (vm->v[x] != kk) vm->pc += 2u; break;
    case 0x5000u: if (vm->v[x] == vm->v[y]) vm->pc += 2u; break;
    case 0x6000u: vm->v[x] = kk; break;
    case 0x7000u: vm->v[x] = (u8)(vm->v[x] + kk); break;
    case 0x8000u:
        switch (n) {
        case 0x0u: vm->v[x] = vm->v[y]; break;
        case 0x1u: vm->v[x] |= vm->v[y]; break;
        case 0x2u: vm->v[x] &= vm->v[y]; break;
        case 0x3u: vm->v[x] ^= vm->v[y]; break;
        case 0x4u: {
            u16 s = (u16)vm->v[x] + (u16)vm->v[y];
            vm->v[0xF] = (s > 255u) ? 1u : 0u;
            vm->v[x] = (u8)s;
            break;
        }
        case 0x5u:
            vm->v[0xF] = (vm->v[x] >= vm->v[y]) ? 1u : 0u;
            vm->v[x] = (u8)(vm->v[x] - vm->v[y]);
            break;
        case 0x6u: vm->v[0xF] = vm->v[x] & 1u; vm->v[x] >>= 1; break;
        case 0x7u:
            vm->v[0xF] = (vm->v[y] >= vm->v[x]) ? 1u : 0u;
            vm->v[x] = (u8)(vm->v[y] - vm->v[x]);
            break;
        case 0xEu: vm->v[0xF] = (vm->v[x] >> 7) & 1u; vm->v[x] <<= 1; break;
        }
        break;
    case 0x9000u: if (vm->v[x] != vm->v[y]) vm->pc += 2u; break;
    case 0xA000u: vm->I = nnn; break;
    case 0xB000u: vm->pc = (u16)(nnn + vm->v[0]); break;
    case 0xC000u:
        vm->rng = vm->rng * 1103515245u + 12345u;
        vm->v[x] = (u8)((vm->rng >> 16) & kk);
        break;
    case 0xD000u: {
        u8 row, col;
        vm->v[0xF] = 0;
        for (row = 0; row < n; row++) {
            u8 sprite = vm->mem[(vm->I + row) & 0x0FFFu];
            u8 py = (u8)((vm->v[y] + row) % CHIP8_H);
            for (col = 0; col < 8; col++) {
                if (sprite & (0x80u >> col)) {
                    u8 px = (u8)((vm->v[x] + col) % CHIP8_W);
                    u32 idx = (u32)py * CHIP8_W + px;
                    if (vm->fb[idx]) vm->v[0xF] = 1;
                    vm->fb[idx] ^= 1u;
                }
            }
        }
        break;
    }
    case 0xE000u:
        if (kk == 0x9Eu && vm->keys[vm->v[x] & 0x0Fu]) vm->pc += 2u;
        if (kk == 0xA1u && !vm->keys[vm->v[x] & 0x0Fu]) vm->pc += 2u;
        break;
    case 0xF000u:
        switch (kk) {
        case 0x07u: vm->v[x] = vm->dt; break;
        case 0x0Au: {
            int k, found = 0;
            for (k = 0; k < 16; k++) {
                if (vm->keys[k]) { vm->v[x] = (u8)k; found = 1; break; }
            }
            if (!found) vm->pc -= 2u;
            break;
        }
        case 0x15u: vm->dt = vm->v[x]; break;
        case 0x18u: vm->st = vm->v[x]; break;
        case 0x1Eu: vm->I = (u16)((vm->I + vm->v[x]) & 0x0FFFu); break;
        case 0x29u: vm->I = (u16)(0x50u + (vm->v[x] & 0x0Fu) * 5u); break;
        case 0x33u:
            vm->mem[vm->I & 0x0FFFu] = (u8)(vm->v[x] / 100u);
            vm->mem[(vm->I + 1u) & 0x0FFFu] = (u8)((vm->v[x] / 10u) % 10u);
            vm->mem[(vm->I + 2u) & 0x0FFFu] = (u8)(vm->v[x] % 10u);
            break;
        case 0x55u: {
            u8 i;
            for (i = 0; i <= x; i++) vm->mem[(vm->I + i) & 0x0FFFu] = vm->v[i];
            break;
        }
        case 0x65u: {
            u8 i;
            for (i = 0; i <= x; i++) vm->v[i] = vm->mem[(vm->I + i) & 0x0FFFu];
            break;
        }
        }
        break;
    }
}

void chip8_tick_timers(struct chip8_vm *vm)
{
    if (!vm) return;
    if (vm->dt > 0) vm->dt--;
    if (vm->st > 0) vm->st--;
}

#ifndef SRTOS_HOST

#define RETRO_BG_COL 0x00050810u
#define GAME_BREAKOUT 0
#define GAME_INVADERS 1
#define GAME_SNAKE    2
#define GAME_CHIP8    3

static const char *g_game_titles[4] = {
    "Surface Breakout (60 FPS)",
    "Star Defender (Space Invaders)",
    "Turbo Snake 1080p",
    "CHIP-8 Emulator (/ROMS)"
};

static struct chip8_vm g_c8;
static u32 g_c8_rgba[CHIP8_W * CHIP8_H];
static int g_game = GAME_BREAKOUT;
static int g_crt_scanlines;
static int g_score, g_lives;
static u32 g_last_tick;
static u16 g_prev_gp_btns;

/* Breakout state */
static int g_bx, g_by, g_bvx, g_bvy, g_pbx, g_pby, g_px, g_ppx;
static u8 g_bricks[5][10];

/* Space Invaders state */
static int g_ship_x, g_pship_x;
static int g_laser_x, g_laser_y, g_laser_on;
static int g_plaser_x, g_plaser_y;
static int g_inv_ox, g_inv_oy, g_inv_dir, g_inv_tick;
static u8 g_inv[3][8];

/* Turbo Snake state (32x20 grid, each cell 20x20 inside 640x400) */
#define SNK_W 32
#define SNK_H 20
static u8 g_snk_x[256], g_snk_y[256];
static int g_snk_len, g_snk_dx, g_snk_dy, g_snk_fx, g_snk_fy, g_snk_tick;
static u32 g_snk_rng = 0x5A3C19F1u;

static const u8 g_builtin_c8_rom[] = {
    0x60, 0x10, 0x61, 0x08, 0x62, 0x01, 0x63, 0x01, 0xA2, 0x22, 0xD0, 0x14,
    0xD0, 0x14, 0x80, 0x24, 0x81, 0x34, 0x64, 0x3B, 0x84, 0x05, 0x3F, 0x01,
    0x62, 0xFF, 0x40, 0x00, 0x62, 0x01, 0xD0, 0x14, 0x12, 0x0C,
    0x3C, 0x7E, 0x7E, 0x3C
};

static void retro_draw_hud(void)
{
    char hud[120];
    struct gamepad_state gp;
    u32 w = fb_width();
    u32 vx = (w > 660) ? (w - 640) / 2 : 10;
    input_get_gamepad(&gp);
    fb_fill_rect(vx, 68, 640, 14, 0x000A111D);
    snprintf(hud, sizeof(hud), "SCORE:%-5d LIVES:%d | %s | SFX:%s | CRT:%s",
             g_score, g_lives,
             gp.connected ? "USB-PAD" : "TOUCH/KBD",
             audio_is_muted() ? "OFF" : "ON",
             g_crt_scanlines ? "ON" : "OFF");
    fb_draw_text(vx + 6, 70, hud, 0x0070F8C8, 0, 1);
}

static void reset_current_game(void)
{
    int r, c;
    g_score = 0;
    g_lives = 3;
    if (g_game == GAME_BREAKOUT) {
        g_bx = 320; g_by = 280; g_pbx = 320; g_pby = 280;
        g_bvx = 5; g_bvy = -5; g_px = 270; g_ppx = 270;
        for (r = 0; r < 5; r++)
            for (c = 0; c < 10; c++) g_bricks[r][c] = 1;
    } else if (g_game == GAME_INVADERS) {
        g_ship_x = 300; g_pship_x = 300;
        g_laser_on = 0; g_inv_ox = 60; g_inv_oy = 30; g_inv_dir = 8; g_inv_tick = 0;
        for (r = 0; r < 3; r++)
            for (c = 0; c < 8; c++) g_inv[r][c] = 1;
    } else if (g_game == GAME_SNAKE) {
        g_snk_len = 5; g_snk_dx = 1; g_snk_dy = 0; g_snk_tick = 0;
        for (r = 0; r < g_snk_len; r++) { g_snk_x[r] = (u8)(14 - r); g_snk_y[r] = 10; }
        g_snk_fx = 22; g_snk_fy = 10;
    } else {
        (void)chip8_load_rom(&g_c8, g_builtin_c8_rom, sizeof(g_builtin_c8_rom));
    }
}

int app_retro_load_rom_file(const char *vfs_path)
{
    u8 buf[3584];
    u32 len = 0;
    if (!vfs_path) return -1;
    if (vfs_read_file(vfs_path, buf, sizeof(buf), &len) != 0 || len == 0) return -1;
    if (chip8_load_rom(&g_c8, buf, len) != 0) return -1;
    g_game = GAME_CHIP8;
    app_launch("retro");
    return 0;
}

static void retro_enter(void)
{
    if (!g_last_tick) {
        reset_current_game();
        (void)chip8_load_rom(&g_c8, g_builtin_c8_rom, sizeof(g_builtin_c8_rom));
    }
    g_last_tick = (u32)clock_uptime_ms();
}

static void retro_draw_gamepad(u32 w, u32 h)
{
    u32 gy = h > 260 ? h - 216 : 200;
    /* Left D-Pad */
    fb_draw_round_card(28, gy + 54, 74, 54, 10, 0x0048A8F8, 0x0018304A, 0x000F1E30);
    fb_draw_text(56, gy + 72, "<", 0x00FFFFFF, 0, 2);

    fb_draw_round_card(184, gy + 54, 74, 54, 10, 0x0048A8F8, 0x0018304A, 0x000F1E30);
    fb_draw_text(212, gy + 72, ">", 0x00FFFFFF, 0, 2);

    fb_draw_round_card(106, gy, 74, 50, 10, 0x0048A8F8, 0x0018304A, 0x000F1E30);
    fb_draw_text(134, gy + 16, "^", 0x00FFFFFF, 0, 2);

    fb_draw_round_card(106, gy + 112, 74, 50, 10, 0x0048A8F8, 0x0018304A, 0x000F1E30);
    fb_draw_text(134, gy + 128, "v", 0x00FFFFFF, 0, 2);

    /* Right Console Controls */
    if (w > 460) {
        u32 rx = w - 280;
        fb_draw_round_card(rx, gy, 124, 50, 10, 0x00FF4081, 0x00381428, 0x00220C18);
        fb_draw_text(rx + 26, gy + 16, "FIRE / A", 0x00FFFFFF, 0, 2);

        fb_draw_round_card(rx + 134, gy, 124, 50, 10, 0x00E67E22, 0x00382210, 0x0022140A);
        fb_draw_text(rx + 148, gy + 16, "NEXT GAME", 0x00FFFFFF, 0, 2);

        fb_draw_round_card(rx, gy + 60, 124, 48, 10, 0x002ECC71, 0x00123422, 0x000A2016);
        fb_draw_text(rx + 30, gy + 76, "RESET", 0x00FFFFFF, 0, 2);

        fb_draw_round_card(rx + 134, gy + 60, 124, 48, 10, 0x009B59B6, 0x00241638, 0x00160E24);
        fb_draw_text(rx + 150, gy + 76, g_crt_scanlines ? "CRT: ON" : "CRT: OFF", 0x00FFFFFF, 0, 2);

        fb_draw_round_card(rx, gy + 118, 258, 44, 10, 0x0000D2FF, 0x0010283C, 0x000A1A28);
        fb_draw_text(rx + 46, gy + 132, audio_is_muted() ? "SOUND: MUTED" : "SOUND: ACTIVE",
                     0x00FFFFFF, 0, 2);
    }
}

static void retro_draw(void)
{
    u32 w = fb_width(), h = fb_height();
    u32 vx = (w > 660) ? (w - 640) / 2 : 10;
    u32 vy = 84;
    int r, c;

    ui_draw_app_chrome("SHIELD Console Hub", g_game_titles[g_game], 0x009B59B6,
                       "USB Gamepad (Xbox/HID) + Keyboard (WASD/Arrows/Space) + Touch Pad");

    fb_draw_box(vx - 4, vy - 4, 648, 408, 0x009B59B6, RETRO_BG_COL);
    retro_draw_hud();

    if (g_game == GAME_BREAKOUT) {
        static const u32 row_cols[5] = {
            0x00E74C3C, 0x00E67E22, 0x00F1C40F, 0x002ECC71, 0x003498DB
        };
        for (r = 0; r < 5; r++)
            for (c = 0; c < 10; c++)
                if (g_bricks[r][c])
                    fb_fill_rect(vx + 20u + (u32)c * 60u, vy + 24u + (u32)r * 24u, 54, 18, row_cols[r]);
        fb_fill_rect(vx + (u32)g_px, vy + 368, 104, 14, 0x0060E0FF);
        fb_fill_rect(vx + (u32)g_bx, vy + (u32)g_by, 12, 12, 0x00FFFFFF);
        g_ppx = g_px; g_pbx = g_bx; g_pby = g_by;
    } else if (g_game == GAME_INVADERS) {
        for (r = 0; r < 3; r++)
            for (c = 0; c < 8; c++)
                if (g_inv[r][c])
                    fb_fill_rect(vx + (u32)(g_inv_ox + c * 56), vy + (u32)(g_inv_oy + r * 36),
                                 36, 22, r == 0 ? 0x00FF4081 : (r == 1 ? 0x0000E5FF : 0x002ECC71));
        fb_fill_rect(vx + (u32)g_ship_x, vy + 362, 48, 16, 0x0060E0FF);
        fb_fill_rect(vx + (u32)g_ship_x + 20u, vy + 352, 8, 10, 0x00FFFFFF);
        g_pship_x = g_ship_x;
    } else if (g_game == GAME_SNAKE) {
        fb_fill_rect(vx + (u32)g_snk_fx * 20u + 2u, vy + (u32)g_snk_fy * 20u + 2u, 16, 16, 0x00FF4081);
        for (r = 0; r < g_snk_len; r++)
            fb_fill_rect(vx + (u32)g_snk_x[r] * 20u + 2u, vy + (u32)g_snk_y[r] * 20u + 2u,
                         16, 16, r == 0 ? 0x0060FFE0 : 0x002ECC71);
    } else {
        for (r = 0; r < CHIP8_W * CHIP8_H; r++)
            g_c8_rgba[r] = g_c8.fb[r] ? 0x0050F0A0 : RETRO_BG_COL;
        fb_blit_scaled(vx, vy + 40u, CHIP8_W, CHIP8_H, 10u, g_c8_rgba, g_crt_scanlines);
    }

    retro_draw_gamepad(w, h);
}

static void fire_action(void)
{
    if (g_game == GAME_INVADERS && !g_laser_on) {
        g_laser_on = 1;
        g_laser_x = g_ship_x + 22;
        g_laser_y = 346;
        g_plaser_x = g_laser_x;
        g_plaser_y = g_laser_y;
        audio_play_sfx(SFX_SHOOT);
    }
}

static void retro_tick(u32 now_ms)
{
    u32 w = fb_width();
    u32 vx = (w > 660) ? (w - 640) / 2 : 10;
    u32 vy = 84;
    struct gamepad_state gp;

    if ((u32)(now_ms - g_last_tick) < 16u) return;
    g_last_tick = now_ms;

    /* Poll USB Gamepad every 60fps frame */
    input_get_gamepad(&gp);
    if (gp.connected) {
        u16 rise = (u16)(gp.buttons & ~g_prev_gp_btns);
        if (gp.buttons & GP_LEFT) {
            if (g_game == GAME_BREAKOUT) g_px = g_px > 10 ? g_px - 10 : 0;
            else if (g_game == GAME_INVADERS) g_ship_x = g_ship_x > 10 ? g_ship_x - 10 : 0;
            else if (g_game == GAME_SNAKE && g_snk_dx != 1) { g_snk_dx = -1; g_snk_dy = 0; }
        }
        if (gp.buttons & GP_RIGHT) {
            if (g_game == GAME_BREAKOUT) g_px = g_px < 526 ? g_px + 10 : 536;
            else if (g_game == GAME_INVADERS) g_ship_x = g_ship_x < 582 ? g_ship_x + 10 : 592;
            else if (g_game == GAME_SNAKE && g_snk_dx != -1) { g_snk_dx = 1; g_snk_dy = 0; }
        }
        if (gp.buttons & GP_UP && g_game == GAME_SNAKE && g_snk_dy != 1) { g_snk_dx = 0; g_snk_dy = -1; }
        if (gp.buttons & GP_DOWN && g_game == GAME_SNAKE && g_snk_dy != -1) { g_snk_dx = 0; g_snk_dy = 1; }
        if (rise & GP_A) fire_action();
        if (rise & GP_B) { g_game = (g_game + 1) & 3; reset_current_game(); app_request_redraw(); }
        if (rise & GP_START) { reset_current_game(); app_request_redraw(); }
        if (rise & GP_SELECT) { g_crt_scanlines = !g_crt_scanlines; app_request_redraw(); }
        g_prev_gp_btns = gp.buttons;
    }

    if (g_game == GAME_BREAKOUT) {
        int r, c, hud = 0;
        fb_fill_rect(vx + (u32)g_pbx, vy + (u32)g_pby, 12, 12, RETRO_BG_COL);
        if (g_px != g_ppx) fb_fill_rect(vx + (u32)g_ppx, vy + 368, 104, 14, RETRO_BG_COL);

        g_bx += g_bvx; g_by += g_bvy;
        if (g_bx <= 4) { g_bx = 4; g_bvx = -g_bvx; audio_play_sfx(SFX_BOUNCE); }
        if (g_bx >= 624) { g_bx = 624; g_bvx = -g_bvx; audio_play_sfx(SFX_BOUNCE); }
        if (g_by <= 4) { g_by = 4; g_bvy = -g_bvy; audio_play_sfx(SFX_BOUNCE); }
        if (g_by >= 354 && g_by <= 372 && g_bx + 12 >= g_px && g_bx <= g_px + 104) {
            g_by = 354; g_bvy = -(g_bvy > 0 ? g_bvy : -g_bvy);
            g_score += 5; hud = 1; audio_play_sfx(SFX_BOUNCE);
        }
        for (r = 0; r < 5; r++) {
            for (c = 0; c < 10; c++) {
                int bx, by;
                if (!g_bricks[r][c]) continue;
                bx = 20 + c * 60; by = 24 + r * 24;
                if (g_bx + 12 >= bx && g_bx <= bx + 54 && g_by + 12 >= by && g_by <= by + 18) {
                    g_bricks[r][c] = 0;
                    fb_fill_rect(vx + (u32)bx, vy + (u32)by, 54, 18, RETRO_BG_COL);
                    g_bvy = -g_bvy; g_score += 25; hud = 1; audio_play_sfx(SFX_BREAK);
                }
            }
        }
        if (g_by > 384) {
            g_lives--; hud = 1; audio_play_sfx(SFX_GAMEOVER);
            if (g_lives <= 0) { reset_current_game(); app_request_redraw(); return; }
            g_bx = 320; g_by = 260; g_bvy = -5;
        }
        fb_fill_rect(vx + (u32)g_px, vy + 368, 104, 14, 0x0060E0FF);
        fb_fill_rect(vx + (u32)g_bx, vy + (u32)g_by, 12, 12, 0x00FFFFFF);
        g_ppx = g_px; g_pbx = g_bx; g_pby = g_by;
        if (hud) retro_draw_hud();
    } else if (g_game == GAME_INVADERS) {
        int r, c, alive = 0;
        if (g_ship_x != g_pship_x) {
            fb_fill_rect(vx + (u32)g_pship_x, vy + 350, 48, 30, RETRO_BG_COL);
            fb_fill_rect(vx + (u32)g_ship_x, vy + 362, 48, 16, 0x0060E0FF);
            fb_fill_rect(vx + (u32)g_ship_x + 20u, vy + 352, 8, 10, 0x00FFFFFF);
            g_pship_x = g_ship_x;
        }
        if (g_laser_on) {
            fb_fill_rect(vx + (u32)g_plaser_x, vy + (u32)g_plaser_y, 4, 14, RETRO_BG_COL);
            g_laser_y -= 12;
            if (g_laser_y < 8) {
                g_laser_on = 0;
            } else {
                for (r = 0; r < 3 && g_laser_on; r++) {
                    for (c = 0; c < 8 && g_laser_on; c++) {
                        int ix = g_inv_ox + c * 56, iy = g_inv_oy + r * 36;
                        if (g_inv[r][c] && g_laser_x + 4 >= ix && g_laser_x <= ix + 36 &&
                            g_laser_y <= iy + 22 && g_laser_y + 14 >= iy) {
                            g_inv[r][c] = 0; g_laser_on = 0; g_score += 50;
                            fb_fill_rect(vx + (u32)ix, vy + (u32)iy, 36, 22, RETRO_BG_COL);
                            audio_play_sfx(SFX_EXPLODE);
                            retro_draw_hud();
                        }
                    }
                }
                if (g_laser_on) {
                    fb_fill_rect(vx + (u32)g_laser_x, vy + (u32)g_laser_y, 4, 14, 0x00FFEE40);
                    g_plaser_x = g_laser_x; g_plaser_y = g_laser_y;
                }
            }
        }
        if (++g_inv_tick >= 18) {
            g_inv_tick = 0;
            /* Erase old fleet band, advance, redraw fleet */
            fb_fill_rect(vx, vy + (u32)g_inv_oy, 640, 118, RETRO_BG_COL);
            g_inv_ox += g_inv_dir;
            if (g_inv_ox < 16 || g_inv_ox > 180) { g_inv_dir = -g_inv_dir; g_inv_oy += 14; }
            for (r = 0; r < 3; r++) {
                for (c = 0; c < 8; c++) {
                    if (g_inv[r][c]) {
                        alive++;
                        fb_fill_rect(vx + (u32)(g_inv_ox + c * 56), vy + (u32)(g_inv_oy + r * 36),
                                     36, 22, r == 0 ? 0x00FF4081 : (r == 1 ? 0x0000E5FF : 0x002ECC71));
                    }
                }
            }
            if (!alive || g_inv_oy > 230) { reset_current_game(); app_request_redraw(); }
        }
    } else if (g_game == GAME_SNAKE) {
        if (++g_snk_tick >= 5) {
            int nx, ny, i;
            u8 tail_x = g_snk_x[g_snk_len - 1], tail_y = g_snk_y[g_snk_len - 1];
            g_snk_tick = 0;
            nx = (int)g_snk_x[0] + g_snk_dx;
            ny = (int)g_snk_y[0] + g_snk_dy;
            if (nx < 0) nx = SNK_W - 1; else if (nx >= SNK_W) nx = 0;
            if (ny < 0) ny = SNK_H - 1; else if (ny >= SNK_H) ny = 0;
            for (i = g_snk_len - 1; i > 0; i--) {
                g_snk_x[i] = g_snk_x[i - 1]; g_snk_y[i] = g_snk_y[i - 1];
            }
            g_snk_x[0] = (u8)nx; g_snk_y[0] = (u8)ny;
            if (nx == g_snk_fx && ny == g_snk_fy) {
                if (g_snk_len < 200) {
                    g_snk_x[g_snk_len] = tail_x; g_snk_y[g_snk_len] = tail_y;
                    g_snk_len++;
                }
                g_score += 20;
                g_snk_rng = g_snk_rng * 1103515245u + 12345u;
                g_snk_fx = (int)((g_snk_rng >> 16) % SNK_W);
                g_snk_fy = (int)((g_snk_rng >> 8) % SNK_H);
                fb_fill_rect(vx + (u32)g_snk_fx * 20u + 2u, vy + (u32)g_snk_fy * 20u + 2u, 16, 16, 0x00FF4081);
                audio_play_sfx(SFX_POWERUP);
                retro_draw_hud();
            } else {
                fb_fill_rect(vx + (u32)tail_x * 20u, vy + (u32)tail_y * 20u, 20, 20, RETRO_BG_COL);
            }
            fb_fill_rect(vx + (u32)g_snk_x[1] * 20u + 2u, vy + (u32)g_snk_y[1] * 20u + 2u, 16, 16, 0x002ECC71);
            fb_fill_rect(vx + (u32)nx * 20u + 2u, vy + (u32)ny * 20u + 2u, 16, 16, 0x0060FFE0);
        }
    } else {
        int i;
        for (i = 0; i < 6; i++) chip8_step(&g_c8);
        chip8_tick_timers(&g_c8);
        if (g_c8.st > 0) audio_play_sfx(SFX_BOUNCE);
        for (i = 0; i < CHIP8_W * CHIP8_H; i++)
            g_c8_rgba[i] = g_c8.fb[i] ? 0x0050F0A0 : RETRO_BG_COL;
        fb_blit_scaled(vx, vy + 40u, CHIP8_W, CHIP8_H, 10u, g_c8_rgba, g_crt_scanlines);
    }
}

static void retro_touch(u16 x, u16 y, int pressed, u8 gesture)
{
    u32 w = fb_width(), h = fb_height();
    u32 gy = h > 260 ? h - 216 : 200;
    u32 vx = (w > 660) ? (w - 640) / 2 : 10;

    if (gesture == TOUCH_GESTURE_EDGE_BACK ||
        (!pressed && ui_hit_rect(x, y, 12, 12, 112, 40))) {
        app_return_home();
        return;
    }

    if (pressed && y >= 80 && y < 490 && x >= vx && x < vx + 640u) {
        int px = (int)(x - vx) - 52;
        if (px < 0) px = 0;
        if (px > 536) px = 536;
        g_px = px;
        g_ship_x = px > 592 ? 592 : px;
        return;
    }

    if (pressed) {
        if (ui_hit_rect(x, y, 28, gy + 54, 74, 54)) {
            g_px = g_px > 24 ? g_px - 24 : 0; g_ship_x = g_ship_x > 20 ? g_ship_x - 20 : 0;
            if (g_snk_dx != 1) { g_snk_dx = -1; g_snk_dy = 0; }
            g_c8.keys[4] = 1;
        } else if (ui_hit_rect(x, y, 184, gy + 54, 74, 54)) {
            g_px = g_px < 512 ? g_px + 24 : 536; g_ship_x = g_ship_x < 572 ? g_ship_x + 20 : 592;
            if (g_snk_dx != -1) { g_snk_dx = 1; g_snk_dy = 0; }
            g_c8.keys[6] = 1;
        } else if (ui_hit_rect(x, y, 106, gy, 74, 50)) {
            if (g_snk_dy != 1) { g_snk_dx = 0; g_snk_dy = -1; }
            g_c8.keys[2] = 1;
        } else if (ui_hit_rect(x, y, 106, gy + 112, 74, 50)) {
            if (g_snk_dy != -1) { g_snk_dx = 0; g_snk_dy = 1; }
            g_c8.keys[8] = 1;
        }
        return;
    }

    memset(g_c8.keys, 0, sizeof(g_c8.keys));
    if (w > 460) {
        u32 rx = w - 280;
        if (ui_hit_rect(x, y, rx, gy, 124, 50)) {
            fire_action();
        } else if (ui_hit_rect(x, y, rx + 134, gy, 124, 50)) {
            g_game = (g_game + 1) & 3;
            audio_play_sfx(SFX_SELECT);
            reset_current_game();
            app_request_redraw();
        } else if (ui_hit_rect(x, y, rx, gy + 60, 124, 48)) {
            audio_play_sfx(SFX_SELECT);
            reset_current_game();
            app_request_redraw();
        } else if (ui_hit_rect(x, y, rx + 134, gy + 60, 124, 48)) {
            g_crt_scanlines = !g_crt_scanlines;
            app_request_redraw();
        } else if (ui_hit_rect(x, y, rx, gy + 118, 258, 44)) {
            audio_set_muted(!audio_is_muted());
            app_request_redraw();
        }
    }
}

static void retro_key(u8 hid_code, u8 mods, char ch, int pressed)
{
    (void)mods;
    if (hid_code == 0x29u && pressed) { app_return_home(); return; }
    if (!pressed) { memset(g_c8.keys, 0, sizeof(g_c8.keys)); return; }
    if (ch == 'a' || hid_code == 0x50u) {
        g_px = g_px > 28 ? g_px - 28 : 0; g_ship_x = g_ship_x > 24 ? g_ship_x - 24 : 0;
        if (g_snk_dx != 1) { g_snk_dx = -1; g_snk_dy = 0; }
        g_c8.keys[4] = 1;
    } else if (ch == 'd' || hid_code == 0x4Fu) {
        g_px = g_px < 508 ? g_px + 28 : 536; g_ship_x = g_ship_x < 568 ? g_ship_x + 24 : 592;
        if (g_snk_dx != -1) { g_snk_dx = 1; g_snk_dy = 0; }
        g_c8.keys[6] = 1;
    } else if (ch == 'w' || hid_code == 0x52u) {
        if (g_snk_dy != 1) { g_snk_dx = 0; g_snk_dy = -1; }
    } else if (ch == 's' || hid_code == 0x51u) {
        if (g_snk_dy != -1) { g_snk_dx = 0; g_snk_dy = 1; }
    } else if (ch == ' ' || hid_code == 0x28u) {
        fire_action();
    } else if (ch == 'n') {
        g_game = (g_game + 1) & 3; reset_current_game(); app_request_redraw();
    } else if (ch == 'r') {
        reset_current_game(); app_request_redraw();
    }
}

static void retro_button(u8 hw_btn)
{
    if (hw_btn == HW_BTN_VOL_UP) { g_px = g_px < 496 ? g_px + 40 : 536; g_ship_x = g_ship_x < 552 ? g_ship_x + 40 : 592; }
    else if (hw_btn == HW_BTN_VOL_DOWN) { g_px = g_px > 40 ? g_px - 40 : 0; g_ship_x = g_ship_x > 40 ? g_ship_x - 40 : 0; }
    else if (hw_btn == HW_BTN_WINDOWS) { app_return_home(); }
}

static const struct srt_app g_app_retro = {
    .id = "retro",
    .title = "SHIELD Console Hub",
    .subtitle = "3 Arcade Games + CHIP-8 + Pad",
    .badge = "PLAY",
    .accent = 0x009B59B6,
    .on_enter = retro_enter,
    .on_draw = retro_draw,
    .on_touch = retro_touch,
    .on_key = retro_key,
    .on_button = retro_button,
    .on_tick = retro_tick,
};

void app_retro_register(void)
{
    app_register(&g_app_retro);
}

#endif /* !SRTOS_HOST */
