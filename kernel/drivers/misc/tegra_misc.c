/*
 * SurfaceRT_OS - Tegra fuse/HIDREV, internal RTC, and NCT1008 thermal sensor
 */
#include <srtos/kernel.h>
#include <srtos/arch.h>
#include <srtos/i2c.h>
#include <srtos/string.h>
#include <srtos/soc.h>

static u32 g_chip_id;
static u32 g_major_rev;
static u32 g_minor_rev;
static int g_nct_present;

u32 tegra_chip_id(void) { return g_chip_id; }

u32 tegra_rtc_read(void)
{
    return readl(TEGRA_RTC_BASE + RTC_SECONDS);
}

int fuse_init(void)
{
    u32 hidrev = readl(TEGRA_APB_MISC_BASE + APB_MISC_GP_HIDREV);
    const char *name = "unknown";
    g_chip_id = (hidrev >> 8) & 0xFFu;
    g_major_rev = (hidrev >> 4) & 0x0Fu;
    g_minor_rev = (hidrev >> 16) & 0x0Fu;
    if (g_chip_id == 0x30u) {
        name = "Tegra 3 (T30)";
    } else if (g_chip_id == 0x35u) {
        name = "Tegra 4 (T114)";
    }
    pr_info("fuse: SoC id 0x%02x (%s), rev A%02u.%u (hidrev=0x%08x)\n",
            g_chip_id, name, g_major_rev, g_minor_rev, hidrev);
    return 0;
}

int thermal_read_mc(int *board_c, int *cpu_c)
{
#ifdef PLATFORM_TEMP_I2C_BUS
    u8 local_t = 0, rem_t = 0;
    if (i2c_read_reg(PLATFORM_TEMP_I2C_BUS, PLATFORM_TEMP_I2C_ADDR, 0x00,
                     &local_t) != 0 ||
        i2c_read_reg(PLATFORM_TEMP_I2C_BUS, PLATFORM_TEMP_I2C_ADDR, 0x01,
                     &rem_t) != 0) {
        return -1;
    }
    if (board_c) {
        *board_c = (int)(s8)local_t;
    }
    if (cpu_c) {
        *cpu_c = (int)(s8)rem_t;
    }
    return 0;
#else
    (void)board_c;
    (void)cpu_c;
    return -1;
#endif
}

int thermal_init(void)
{
    int board_c = 0, cpu_c = 0;
    if (thermal_read_mc(&board_c, &cpu_c) == 0) {
        g_nct_present = 1;
        pr_info("thermal: NCT1008 ready (board %d C, cpu die %d C)\n",
                board_c, cpu_c);
        return 0;
    }
    pr_info("thermal: Tegra RTC @ %u s (no NCT1008 response)\n",
            tegra_rtc_read());
    return 0;
}

u32 tegra_div_round(u32 clk, u32 div)
{
    return div ? (clk + div / 2) / div : 0;
}
