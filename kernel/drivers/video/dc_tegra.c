/*
 * SurfaceRT_OS - Tegra display controller & PWM backlight helper
 *
 * Keeps the firmware's live GOP scanout pipeline intact (simplefb mode), so
 * the 1920x1080 Surface 2 DSI panel and 1366x768 Surface RT panel never black
 * out during hand-off.  Provides safe CAR-guarded DC inspection and PWM0
 * panel brightness control.
 */
#include <srtos/kernel.h>
#include <srtos/fb.h>
#include <srtos/arch.h>
#include <srtos/gpio.h>
#include <srtos/soc.h>

#define DC0 TEGRA_DC_BASE(0)

static int g_dc_ready;
static int g_backlight_pct = 80;

static inline u32 dc_rd(u32 reg_idx)
{
    return readl(DC0 + ((uptr)reg_idx << 2));
}

int dc_init(void)
{
    struct fb_surface *fb = fb_get();

    if (!fb || !fb->phys) {
        return -1;
    }
    if (!tegra_dev_accessible(TEGRA_CLK_DISP1)) {
        pr_warn("dc: DC0 clock/reset inactive, keeping GOP framebuffer\n");
        return -1;
    }
    /* Keep the live UEFI GOP scanout timing & DSI configuration untouched! */
    g_dc_ready = 1;
    pr_info("dc: simplefb %ux%u @ 0x%08x (dc_cmd=0x%08x, win=0x%08x)\n",
            fb->width, fb->height, fb->phys,
            dc_rd(DC_CMD_DISPLAY_COMMAND), dc_rd(DC_WIN_WIN_OPTIONS));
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
    if (percent < 5) {
        percent = 5;
    }
    if (percent > 100) {
        percent = 100;
    }
    g_backlight_pct = percent;

    if (!tegra_dev_accessible(TEGRA_CLK_PWM)) {
        return -1;
    }
#ifdef PLATFORM_GPIO_BL_EN
    gpio_direction_output(PLATFORM_GPIO_BL_EN, 1);
#endif
    /* PWM0 CSR: bit 31 = enable, bits 24:16 = pulse width (0..256),
     * bits 12:0 = frequency divider (preserve current divider if set). */
    {
        u32 cur = readl(TEGRA_PWM_BASE + PWM_CSR(0));
        u32 div = cur & 0x1FFFu;
        if (!div) {
            div = 0x10u;
        }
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

void dc_dump(void)
{
    if (!tegra_dev_accessible(TEGRA_CLK_DISP1)) {
        printk("dc: unclocked (using firmware framebuffer)\n");
        return;
    }
    printk("dc: cmd=0x%08x win_opt=0x%08x backlight=%d%%\n",
           dc_rd(DC_CMD_DISPLAY_COMMAND), dc_rd(DC_WIN_WIN_OPTIONS),
           g_backlight_pct);
}
