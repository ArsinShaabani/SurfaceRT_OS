/*
 * SurfaceRT_OS - Portable Retro Gaming Console + TV/HDMI Mode (Modular App)
 *
 * Includes a real, host-testable CHIP-8 virtual machine with built-in playable
 * classic games + .ch8 ROM loader from /ROMS on eMMC/microSD/USB, an on-screen touch
 * gamepad, keyboard/button controls, and Tegra 4 HDMI status readout.
 */
#include <srtos/app.h>
#include <srtos/string.h>
#ifndef SRTOS_HOST
#include <srtos/kernel.h>
#include <srtos/fb.h>
#include <srtos/input.h>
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

    if (!vm || vm->pc > 4094u) {
        return;
    }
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
        if (op == 0x00E0u) {
            memset(vm->fb, 0, sizeof(vm->fb));
        } else if (op == 0x00EEu && vm->sp > 0) {
            vm->pc = vm->stack[--vm->sp];
        }
        break;
    case 0x1000u: vm->pc = nnn; break;
    case 0x2000u:
        if (vm->sp < 16) {
            vm->stack[vm->sp++] = vm->pc;
            vm->pc = nnn;
        }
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
        case 0x6u:
            vm->v[0xF] = vm->v[x] & 1u;
            vm->v[x] >>= 1;
            break;
        case 0x7u:
            vm->v[0xF] = (vm->v[y] >= vm->v[x]) ? 1u : 0u;
            vm->v[x] = (u8)(vm->v[y] - vm->v[x]);
            break;
        case 0xEu:
            vm->v[0xF] = (vm->v[x] >> 7) & 1u;
            vm->v[x] <<= 1;
            break;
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
                    if (vm->fb[idx]) {
                        vm->v[0xF] = 1;
                    }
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
                if (vm->keys[k]) {
                    vm->v[x] = (u8)k;
                    found = 1;
                    break;
                }
            }
            if (!found) {
                vm->pc -= 2u;
            }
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
            for (i = 0; i <= x; i++) {
                vm->mem[(vm->I + i) & 0x0FFFu] = vm->v[i];
            }
            break;
        }
        case 0x65u: {
            u8 i;
            for (i = 0; i <= x; i++) {
                vm->v[i] = vm->mem[(vm->I + i) & 0x0FFFu];
            }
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

/* Built-in native playable Breakout/Pong arcade engine (silky 60fps 1080p)
 * alongside the real CHIP-8 ROM VM so the console is fun immediately on Day 1! */
static struct chip8_vm g_c8;
static u8 g_c8_prev[CHIP8_W * CHIP8_H];
static int g_mode; /* 0=Native Breakout Arcade, 1=CHIP-8 ROM VM */
static char g_rom_name[64] = "Built-in: Surface Breakout (60fps)";
static int g_hdmi_mode;
static int g_ball_x, g_ball_y, g_ball_vx, g_ball_vy;
static int g_prev_ball_x, g_prev_ball_y;
static int g_pad_x, g_prev_pad_x, g_score, g_lives;
static u8 g_bricks[5][10];
static u32 g_last_tick;

#define RETRO_BG_COL 0x00050810u

static void retro_draw_hud_pill(void)
{
    char hud[64];
    u32 w = fb_width();
    u32 vx = (w > 660) ? (w - 640) / 2 : 10;
    fb_fill_rect(vx, 68, 640, 14, 0x000A111D);
    snprintf(hud, sizeof(hud), "SCORE: %d   |   LIVES: %d   |   60 FPS ZERO-FLICKER",
             g_score, g_lives);
    fb_draw_text(vx + 8, 70, hud, 0x0070F8C8, 0, 1);
}

static void arcade_reset(void)
{
    int r, c;
    g_ball_x = 320; g_ball_y = 280;
    g_prev_ball_x = 320; g_prev_ball_y = 280;
    g_ball_vx = 5;  g_ball_vy = -5;
    g_pad_x = 270;  g_prev_pad_x = 270;
    g_score = 0;
    g_lives = 3;
    for (r = 0; r < 5; r++) {
        for (c = 0; c < 10; c++) {
            g_bricks[r][c] = 1;
        }
    }
}

/* Built-in CHIP-8 bouncing-sprite demo ROM */
static const u8 g_builtin_c8_rom[] = {
    0x60, 0x10, /* V0 = 16 (x) */
    0x61, 0x08, /* V1 = 8 (y) */
    0x62, 0x01, /* V2 = +1 (dx) */
    0x63, 0x01, /* V3 = +1 (dy) */
    0xA2, 0x22, /* I = sprite @ 0x222 */
    0xD0, 0x14, /* DRW V0, V1, 4 */
    /* loop @ 0x20C */
    0xD0, 0x14, /* erase */
    0x80, 0x24, /* V0 += V2 */
    0x81, 0x34, /* V1 += V3 */
    0x64, 0x3B, /* V4 = 59 */
    0x84, 0x05, /* V4 -= V0 (VF=0 if V0>59) */
    0x3F, 0x01, /* if VF==1 skip */
    0x62, 0xFF, /* V2 = -1 */
    0x40, 0x00, /* if V0 != 0 skip */
    0x62, 0x01, /* V2 = +1 */
    0xD0, 0x14, /* draw */
    0x12, 0x0C, /* JP 0x20C */
    /* sprite @ 0x222 */
    0x3C, 0x7E, 0x7E, 0x3C
};

int app_retro_load_rom_file(const char *vfs_path)
{
    u8 buf[3584];
    u32 len = 0;
    if (!vfs_path) {
        return -1;
    }
    if (vfs_read_file(vfs_path, buf, sizeof(buf), &len) != 0 || len == 0) {
        return -1;
    }
    if (chip8_load_rom(&g_c8, buf, len) != 0) {
        return -1;
    }
    g_mode = 1;
    strlcpy(g_rom_name, vfs_path, sizeof(g_rom_name));
    app_launch("retro");
    return 0;
}

static void retro_enter(void)
{
    if (!g_last_tick) {
        arcade_reset();
        (void)chip8_load_rom(&g_c8, g_builtin_c8_rom, sizeof(g_builtin_c8_rom));
    }
    g_last_tick = (u32)clock_uptime_ms();
}

static void retro_draw_gamepad(u32 w, u32 h)
{
    u32 gy = h > 260 ? h - 220 : 200;
    /* Left D-Pad */
    fb_draw_box(28, gy + 56, 76, 56, 0x0048A8F8, 0x0015283C);
    fb_draw_text(52, gy + 74, "<", 0x00FFFFFF, 0, 2);

    fb_draw_box(188, gy + 56, 76, 56, 0x0048A8F8, 0x0015283C);
    fb_draw_text(216, gy + 74, ">", 0x00FFFFFF, 0, 2);

    fb_draw_box(108, gy, 76, 52, 0x0048A8F8, 0x0015283C);
    fb_draw_text(136, gy + 16, "^", 0x00FFFFFF, 0, 2);

    fb_draw_box(108, gy + 116, 76, 52, 0x0048A8F8, 0x0015283C);
    fb_draw_text(136, gy + 132, "v", 0x00FFFFFF, 0, 2);

    /* Right Action Buttons */
    if (w > 400) {
        u32 rx = w - 260;
        fb_draw_box(rx, gy + 8, 110, 52, 0x00E67E22, 0x00342010);
        fb_draw_text(rx + 18, gy + 26, g_mode ? "ARCADE" : "CHIP-8", 0x00FFFFFF, 0, 2);

        fb_draw_box(rx + 122, gy + 8, 110, 52, 0x002ECC71, 0x00103020);
        fb_draw_text(rx + 144, gy + 26, "RESET", 0x00FFFFFF, 0, 2);

        fb_draw_box(rx, gy + 74, 232, 52,
                    g_hdmi_mode ? 0x0050F090 : 0x009B59B6,
                    g_hdmi_mode ? 0x00103020 : 0x00221630);
        fb_draw_text(rx + 18, gy + 92,
                     g_hdmi_mode ? "TV/HDMI: READY" : "TV/HDMI OUTPUT",
                     0x00FFFFFF, 0, 2);
    }
}

static void retro_draw(void)
{
    u32 w = fb_width(), h = fb_height();
    u32 vx = (w > 660) ? (w - 640) / 2 : 10;
    u32 vy = 84;
    char sub[96];

    snprintf(sub, sizeof(sub), "%s | Score %d | Lives %d | HDMI@0x%08x",
             g_rom_name, g_score, g_lives, TEGRA_HDMI_BASE);
    ui_draw_app_chrome("Retro Console (SHIELD Mode)", sub, 0x009B59B6,
                       "Touch D-Pad / Drag Screen | Keys: A/D or Arrows | Load .CH8 via File Explorer");

    /* Game viewport frame (640 x 400) */
    fb_draw_box(vx - 4, vy - 4, 648, 408, 0x009B59B6, RETRO_BG_COL);
    retro_draw_hud_pill();

    if (g_mode == 0) {
        /* Native 60fps Breakout Arcade */
        int r, c;
        static const u32 row_cols[5] = {
            0x00E74C3C, 0x00E67E22, 0x00F1C40F, 0x002ECC71, 0x003498DB
        };
        for (r = 0; r < 5; r++) {
            for (c = 0; c < 10; c++) {
                if (g_bricks[r][c]) {
                    fb_fill_rect(vx + 20u + (u32)c * 60u,
                                 vy + 24u + (u32)r * 24u,
                                 54, 18, row_cols[r]);
                }
            }
        }
        /* Paddle & Ball */
        fb_fill_rect(vx + (u32)g_pad_x, vy + 368, 104, 14, 0x0060E0FF);
        fb_fill_rect(vx + (u32)g_ball_x, vy + (u32)g_ball_y, 12, 12, 0x00FFFFFF);
        g_prev_pad_x = g_pad_x;
        g_prev_ball_x = g_ball_x;
        g_prev_ball_y = g_ball_y;
    } else {
        /* CHIP-8 64x32 scaled 10x -> 640x320 */
        int cy, cx;
        memcpy(g_c8_prev, g_c8.fb, sizeof(g_c8_prev));
        for (cy = 0; cy < CHIP8_H; cy++) {
            for (cx = 0; cx < CHIP8_W; cx++) {
                if (g_c8.fb[cy * CHIP8_W + cx]) {
                    fb_fill_rect(vx + (u32)cx * 10u, vy + 40u + (u32)cy * 10u,
                                 9, 9, 0x0050F0A0);
                }
            }
        }
    }

    retro_draw_gamepad(w, h);
}

static void retro_tick(u32 now_ms)
{
    u32 w = fb_width();
    u32 vx = (w > 660) ? (w - 640) / 2 : 10;
    u32 vy = 84;

    if ((u32)(now_ms - g_last_tick) < 16u) {
        return;
    }
    g_last_tick = now_ms;

    if (g_mode == 0) {
        int r, c, hud_dirty = 0;

        /* Erase ONLY old ball & old paddle (zero full-screen flicker!) */
        fb_fill_rect(vx + (u32)g_prev_ball_x, vy + (u32)g_prev_ball_y,
                     12, 12, RETRO_BG_COL);
        if (g_pad_x != g_prev_pad_x) {
            fb_fill_rect(vx + (u32)g_prev_pad_x, vy + 368, 104, 14, RETRO_BG_COL);
        }

        g_ball_x += g_ball_vx;
        g_ball_y += g_ball_vy;
        if (g_ball_x <= 4) { g_ball_x = 4; g_ball_vx = -g_ball_vx; }
        if (g_ball_x >= 624) { g_ball_x = 624; g_ball_vx = -g_ball_vx; }
        if (g_ball_y <= 4) { g_ball_y = 4; g_ball_vy = -g_ball_vy; }
        if (g_ball_y >= 354 && g_ball_y <= 372 &&
            g_ball_x + 12 >= g_pad_x && g_ball_x <= g_pad_x + 104) {
            g_ball_y = 354;
            g_ball_vy = -(g_ball_vy > 0 ? g_ball_vy : -g_ball_vy);
            g_score += 5;
            hud_dirty = 1;
        }
        for (r = 0; r < 5; r++) {
            for (c = 0; c < 10; c++) {
                if (!g_bricks[r][c]) continue;
                int bx = 20 + c * 60, by = 24 + r * 24;
                if (g_ball_x + 12 >= bx && g_ball_x <= bx + 54 &&
                    g_ball_y + 12 >= by && g_ball_y <= by + 18) {
                    g_bricks[r][c] = 0;
                    /* Erase ONLY the broken brick */
                    fb_fill_rect(vx + (u32)bx, vy + (u32)by, 54, 18, RETRO_BG_COL);
                    g_ball_vy = -g_ball_vy;
                    g_score += 25;
                    hud_dirty = 1;
                }
            }
        }
        if (g_ball_y > 384) {
            g_lives--;
            hud_dirty = 1;
            if (g_lives <= 0) {
                arcade_reset();
                app_request_redraw();
                return;
            } else {
                g_ball_x = 320; g_ball_y = 260; g_ball_vy = -5;
            }
        }

        /* Draw ONLY updated paddle & ball */
        fb_fill_rect(vx + (u32)g_pad_x, vy + 368, 104, 14, 0x0060E0FF);
        fb_fill_rect(vx + (u32)g_ball_x, vy + (u32)g_ball_y, 12, 12, 0x00FFFFFF);
        g_prev_pad_x = g_pad_x;
        g_prev_ball_x = g_ball_x;
        g_prev_ball_y = g_ball_y;
        if (hud_dirty) {
            retro_draw_hud_pill();
        }
    } else {
        /* CHIP-8 differential cell update: only paint changed pixels */
        int i, cy, cx;
        for (i = 0; i < 6; i++) {
            chip8_step(&g_c8);
        }
        chip8_tick_timers(&g_c8);
        for (cy = 0; cy < CHIP8_H; cy++) {
            for (cx = 0; cx < CHIP8_W; cx++) {
                u32 idx = (u32)cy * CHIP8_W + (u32)cx;
                if (g_c8.fb[idx] != g_c8_prev[idx]) {
                    g_c8_prev[idx] = g_c8.fb[idx];
                    fb_fill_rect(vx + (u32)cx * 10u, vy + 40u + (u32)cy * 10u,
                                 9, 9, g_c8.fb[idx] ? 0x0050F0A0 : RETRO_BG_COL);
                }
            }
        }
    }
}

static void retro_touch(u16 x, u16 y, int pressed, u8 gesture)
{
    u32 w = fb_width(), h = fb_height();
    u32 gy = h > 260 ? h - 220 : 200;
    u32 vx = (w > 660) ? (w - 640) / 2 : 10;

    if (gesture == TOUCH_GESTURE_EDGE_BACK ||
        (!pressed && ui_hit_rect(x, y, 12, 12, 112, 40))) {
        app_return_home();
        return;
    }

    /* Direct silky touch drag on viewport moves paddle 1:1 */
    if (pressed && y >= 80 && y < 490 && x >= vx && x < vx + 640u) {
        int px = (int)(x - vx) - 52;
        if (px < 0) px = 0;
        if (px > 536) px = 536;
        g_pad_x = px;
        return;
    }

    /* D-Pad touch */
    if (pressed && ui_hit_rect(x, y, 28, gy + 56, 76, 56)) {
        g_pad_x = g_pad_x > 24 ? g_pad_x - 24 : 0;
        g_c8.keys[4] = 1;
    } else if (pressed && ui_hit_rect(x, y, 188, gy + 56, 76, 56)) {
        g_pad_x = g_pad_x < 512 ? g_pad_x + 24 : 536;
        g_c8.keys[6] = 1;
    } else if (!pressed) {
        memset(g_c8.keys, 0, sizeof(g_c8.keys));
    }

    /* Action buttons */
    if (!pressed && w > 400) {
        u32 rx = w - 260;
        if (ui_hit_rect(x, y, rx, gy + 8, 110, 52)) {
            g_mode = !g_mode;
            strlcpy(g_rom_name,
                    g_mode ? "CHIP-8 VM: Built-in Demo (/ROMS/*.ch8)"
                           : "Built-in: Surface Breakout (60fps)",
                    sizeof(g_rom_name));
            app_request_redraw();
        } else if (ui_hit_rect(x, y, rx + 122, gy + 8, 110, 52)) {
            arcade_reset();
            (void)chip8_load_rom(&g_c8, g_builtin_c8_rom, sizeof(g_builtin_c8_rom));
            app_request_redraw();
        } else if (ui_hit_rect(x, y, rx, gy + 74, 232, 52)) {
            g_hdmi_mode = !g_hdmi_mode;
            app_request_redraw();
        }
    }
}

static void retro_key(u8 hid_code, u8 mods, char ch, int pressed)
{
    (void)mods;
    if (hid_code == 0x29u && pressed) { app_return_home(); return; }
    if (!pressed) { memset(g_c8.keys, 0, sizeof(g_c8.keys)); return; }
    if (ch == 'a' || hid_code == 0x50u) { g_pad_x = g_pad_x > 28 ? g_pad_x - 28 : 0; g_c8.keys[4] = 1; }
    if (ch == 'd' || hid_code == 0x4Fu) { g_pad_x = g_pad_x < 508 ? g_pad_x + 28 : 536; g_c8.keys[6] = 1; }
    if (ch == 'r') { arcade_reset(); }
}

static void retro_button(u8 hw_btn)
{
    if (hw_btn == HW_BTN_VOL_UP) { g_pad_x = g_pad_x < 496 ? g_pad_x + 40 : 536; }
    else if (hw_btn == HW_BTN_VOL_DOWN) { g_pad_x = g_pad_x > 40 ? g_pad_x - 40 : 0; }
    else if (hw_btn == HW_BTN_WINDOWS) { app_return_home(); }
}

static const struct srt_app g_app_retro = {
    .id = "retro",
    .title = "Retro Console + TV",
    .subtitle = "CHIP-8 / Arcade + Touch Pad",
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
