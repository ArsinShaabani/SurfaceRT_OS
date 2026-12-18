/*
 * SurfaceRT_OS - Tegra 4 Display Controller (DC0), Hardware VSync,
 *                Host1x/GR2D Status & PWM0 Backlight Driver
 *
 * Verified against NVIDIA Tegra 4 TRM v01p:
 *   - DC_CMD_INT_STATUS_0  (0x37, byte 0xDC): BIT(2) = V_BLANK_INT (p.1950)
 *   - DC_CMD_STATE_CONTROL (0x41, byte 0x104): WIN_A_UPDATE/ACT_REQ (p.1959)
 *   - CLK_OUT_ENB_L_0: HOST1X=28, DISP1=27, 3D=24, 2D=21 (p.281-282)
 */
#include <srtos/kernel.h>
#include <srtos/fb.h>
#include <srtos/arch.h>
#include <srtos/clock.h>
#include <srtos/gpio.h>
#include <srtos/string.h>
#include <srtos/soc.h>

#define DC0 TEGRA_DC_BASE(0)

static int g_dc_ready;
static int g_vsync_working;
static int g_gr2d_clk;
static int g_host1x_clk;
static int g_backlight_pct = 80;
static int g_screen_on = 1;
static char g_gfx_status[96] = "simplefb";

static inline u32 dc_rd(u32 reg_idx)
{
    return readl(DC0 + ((uptr)reg_idx << 2));
}

static inline void dc_wr(u32 reg_idx, u32 val)
{
    writel(val, DC0 + ((uptr)reg_idx << 2));
}

int dc_wait_vsync(u32 timeout_ms)
{
    u32 start;
    if (!g_dc_ready || !g_vsync_working) {
        return -1;
    }
    /* Clear any latched V_BLANK_INT (W1C) then wait for next hardware VBlank */
    dc_wr(DC_CMD_INT_STATUS, BIT(2));
    start = (u32)clock_uptime_ms();
    while (!(dc_rd(DC_CMD_INT_STATUS) & BIT(2))) {
        if ((u32)clock_uptime_ms() - start >= timeout_ms) {
            return -1;
        }
    }
    dc_wr(DC_CMD_INT_STATUS, BIT(2));
    return 0;
}

const char *dc_gfx_status_str(void)
{
    return g_gfx_status;
}

int dc_init(void)
{
    struct fb_surface *fb = fb_get();

    if (!fb || !fb->phys) {
        return -1;
    }
    g_host1x_clk = tegra_dev_accessible(TEGRA_CLK_HOST1X) ? 1 : 0;
    g_gr2d_clk   = tegra_dev_accessible(TEGRA_CLK_2D) ? 1 : 0;

    if (!tegra_dev_accessible(TEGRA_CLK_DISP1)) {
        pr_warn("dc: DC0 clock/reset inactive, keeping GOP framebuffer\n");
        strlcpy(g_gfx_status, "L2-Backbuf + 32B Burst (GOP)", sizeof(g_gfx_status));
        return -1;
    }
    g_dc_ready = 1;

    /* Probe hardware V_BLANK_INT (max 22 ms = > 1 frame @ 60 Hz) */
    g_vsync_working = 1;
    if (dc_wait_vsync(22u) != 0) {
        g_vsync_working = 0;
    }

    snprintf(g_gfx_status, sizeof(g_gfx_status),
             "Tegra4 DC0 %s | L2-Backbuf 32B-Burst | H1X=%d 2D=%d",
             g_vsync_working ? "VSync60" : "FreeRun",
             g_host1x_clk, g_gr2d_clk);
    pr_info("dc: %s (%ux%u @ 0x%08x, cmd=0x%08x)\n",
            g_gfx_status, fb->width, fb->height, fb->phys,
            dc_rd(DC_CMD_DISPLAY_COMMAND));
    return 0;
}

int dc_set_framebuffer(u32 phys)
{
    (void)phys;
    return -1; /* keep UEFI GOP scanout address stable */
}

int fb_set_backlight(int percent)
{
    u32 duty;
    if (percent < 5) percent = 5;
    if (percent > 100) percent = 100;
    g_backlight_pct = percent;

    if (!tegra_dev_accessible(TEGRA_CLK_PWM)) {
        return -1;
    }
#ifdef PLATFORM_GPIO_BL_EN
    gpio_direction_output(PLATFORM_GPIO_BL_EN, 1);
#endif
    {
        u32 cur = readl(TEGRA_PWM_BASE + PWM_CSR(0));
        u32 div = cur & 0x1FFFu;
        if (!div) div = 0x10u;
        duty = ((u32)percent * 255u) / 100u;
        writel(PWM_CSR_ENABLE | (duty << 16) | div,
               TEGRA_PWM_BASE + PWM_CSR(0));
    }
    return 0;
}

int fb_get_backlight(void)
{
    return g_backlight_pct;
}

int fb_is_screen_on(void)
{
    return g_screen_on;
}

int fb_set_screen_power(int on)
{
    g_screen_on = on ? 1 : 0;
    if (!on) {
        /* Blank framebuffer first, then cut PWM0 + Backlight Enable GPIO */
        fb_clear(0x00000000u);
        fb_present();
        if (tegra_dev_accessible(TEGRA_CLK_PWM)) {
            writel(0u, TEGRA_PWM_BASE + PWM_CSR(0));
        }
#ifdef PLATFORM_GPIO_BL_EN
        gpio_direction_output(PLATFORM_GPIO_BL_EN, 0);
#endif
    } else {
#ifdef PLATFORM_GPIO_BL_EN
        gpio_direction_output(PLATFORM_GPIO_BL_EN, 1);
#endif
        (void)fb_set_backlight(g_backlight_pct);
    }
    return 0;
}

void dc_dump(void)
{
    u32 us = 0, cnt = 0;
    int vs = 0;
    fb_gfx_stats(&us, &cnt, &vs);
    printk("dc: %s | backlight=%d%% | last_present=%u us (%u frames)\n",
           g_gfx_status, g_backlight_pct, us, cnt);
}
