/*
 * SurfaceRT_OS - PMIC driver
 *
 *   Surface 2  (tegra114): TI TPS65913 (Palmas) @ I2C-4 0x58 + TPS65090 @ 0x48
 *   Surface RT (tegra30) : Maxim MAX77663 @ I2C-4 0x3C + MAX17047 @ 0x36
 */
#include <srtos/pmic.h>
#include <srtos/i2c.h>
#include <srtos/kernel.h>
#include <srtos/arch.h>
#include <srtos/clock.h>
#include <srtos/string.h>
#include <srtos/soc.h>

#define PMIC_I2C_BUS PLATFORM_PMIC_I2C_BUS
#define PMIC_ADDR    PLATFORM_PMIC_I2C_ADDR

static int g_present;
#if defined(PLATFORM_PMIC_PALMAS)
static int g_charger_present;
#endif

#if defined(PLATFORM_PMIC_PALMAS)

/* Palmas (TPS65913) global / power / RTC registers */
#define PALMAS_DEV_CTRL       0xA0
#define PALMAS_SW_REVISION    0x57
#define PALMAS_RTC_SECONDS    0x00 /* on page 0x58 or base RTC offset */
#define TPS65090_CG_CTRL0     0x04
#define TPS65090_CG_STATUS1   0x0A

int pmic_init(void)
{
    u8 rev = 0, chg = 0;
    int i;

    g_present = 0;
    for (i = 0; i < 4; i++) {
        if (i2c_read_reg(PMIC_I2C_BUS, PMIC_ADDR, PALMAS_SW_REVISION, &rev) == 0) {
            g_present = 1;
            break;
        }
        mdelay(2);
    }
    if (!g_present) {
        pr_warn("pmic: TPS65913 (Palmas) did not ACK on i2c%d/0x%02x\n",
                PMIC_I2C_BUS, PMIC_ADDR);
        return -1;
    }
    pr_info("pmic: %s ready on i2c%d/0x%02x (rev 0x%02x)\n",
            PLATFORM_PMIC_NAME, PMIC_I2C_BUS, PMIC_ADDR, rev);

    if (i2c_read_reg(PMIC_I2C_BUS, PLATFORM_CHARGER_I2C_ADDR,
                     TPS65090_CG_STATUS1, &chg) == 0) {
        g_charger_present = 1;
        pr_info("pmic: TPS65090 charger @ 0x%02x (status=0x%02x)\n",
                PLATFORM_CHARGER_I2C_ADDR, chg);
    }
    return 0;
}

int pmic_read_reg(int reg, u8 *val)
{
    return g_present ? i2c_read_reg(PMIC_I2C_BUS, PMIC_ADDR, (u8)reg, val) : -1;
}

int pmic_write_reg(int reg, u8 val)
{
    return g_present ? i2c_write_reg(PMIC_I2C_BUS, PMIC_ADDR, (u8)reg, val) : -1;
}

void pmic_poweroff_prepare(void)
{
    /* Nothing destructive needed before PMC reset/poweroff. */
}

int pmic_poweroff(void)
{
    if (!g_present) {
        return -1;
    }
    /* Clear DEV_ON (bit 0) in Palmas DEV_CTRL to cut main rails cleanly. */
    return pmic_write_reg(PALMAS_DEV_CTRL, 0x00);
}

int pmic_reboot(void)
{
    /* Reboot uses Tegra PMC_CNTRL_MAIN_RST in panic.c. */
    return -1;
}

int pmic_read_rtc(u32 *seconds)
{
    /* Tegra internal RTC is readable directly via tegra_rtc_read(); return
     * unavailable if caller asks specifically for Palmas page-0 RTC. */
    (void)seconds;
    return -1;
}

int pmic_set_rtc(u32 seconds)
{
    (void)seconds;
    return -1;
}

int pmic_battery_percent(void)
{
    u8 st = 0;
    if (!g_charger_present) {
        return -1;
    }
    if (i2c_read_reg(PMIC_I2C_BUS, PLATFORM_CHARGER_I2C_ADDR,
                     TPS65090_CG_STATUS1, &st) != 0) {
        return -1;
    }
    /* TPS65090 reports AC/charging state rather than SoC % directly. */
    return (st & 0x0C) ? 100 : -1;
}

void pmic_dump(void)
{
    u8 rev = 0, chg = 0;
    printk("pmic: %s on i2c%d/0x%02x %s\n", PLATFORM_PMIC_NAME, PMIC_I2C_BUS,
           PMIC_ADDR, g_present ? "present" : "absent");
    if (g_present && pmic_read_reg(PALMAS_SW_REVISION, &rev) == 0) {
        printk("pmic: sw_rev=0x%02x\n", rev);
    }
    if (g_charger_present &&
        i2c_read_reg(PMIC_I2C_BUS, PLATFORM_CHARGER_I2C_ADDR,
                     TPS65090_CG_STATUS1, &chg) == 0) {
        printk("charger: TPS65090 @ 0x%02x status=0x%02x\n",
               PLATFORM_CHARGER_I2C_ADDR, chg);
    }
}

#else /* Maxim MAX77663 (Surface RT) */

#define PMIC_REG_STATUS      0x01
#define PMIC_REG_CNFG_GLBL   0x10
#define PMIC_REG_ONOFF_CNFG  0x12
#define PMIC_REG_RTC_UPDATE0 0x14
#define PMIC_REG_RTC_UPDATE1 0x15
#define PMIC_REG_RTC0        0x16
#define PMIC_ONOFF_OFF       0x04
#define PMIC_ONOFF_RESET     0x08

int pmic_init(void)
{
    u8 id = 0;
    int i;
    for (i = 0; i < 4; i++) {
        if (i2c_read_reg(PMIC_I2C_BUS, PMIC_ADDR, PMIC_REG_STATUS, &id) == 0) {
            g_present = 1;
            break;
        }
        mdelay(2);
    }
    if (!g_present) {
        pr_warn("pmic: MAX77663 not found on i2c%d/0x%02x\n", PMIC_I2C_BUS,
                PMIC_ADDR);
        return -1;
    }
    pr_info("pmic: MAX77663 ready on i2c%d/0x%02x (status=0x%02x)\n",
            PMIC_I2C_BUS, PMIC_ADDR, id);
    return 0;
}

int pmic_read_reg(int reg, u8 *val)
{
    return g_present ? i2c_read_reg(PMIC_I2C_BUS, PMIC_ADDR, (u8)reg, val) : -1;
}

int pmic_write_reg(int reg, u8 val)
{
    return g_present ? i2c_write_reg(PMIC_I2C_BUS, PMIC_ADDR, (u8)reg, val) : -1;
}

void pmic_poweroff_prepare(void)
{
    if (g_present) {
        pmic_write_reg(PMIC_REG_ONOFF_CNFG,
                       (u8)(PMIC_ONOFF_OFF | PMIC_ONOFF_RESET));
        mdelay(5);
    }
}

int pmic_poweroff(void)
{
    return g_present ? pmic_write_reg(PMIC_REG_ONOFF_CNFG, PMIC_ONOFF_OFF) : -1;
}

int pmic_reboot(void)
{
    return g_present ? pmic_write_reg(PMIC_REG_ONOFF_CNFG, PMIC_ONOFF_RESET) : -1;
}

int pmic_read_rtc(u32 *seconds)
{
    u8 b[4];
    if (!g_present || pmic_write_reg(PMIC_REG_RTC_UPDATE0, 0x01) != 0) {
        return -1;
    }
    if (i2c_read_regs(PMIC_I2C_BUS, PMIC_ADDR, PMIC_REG_RTC0, b, 4) != 0) {
        pmic_write_reg(PMIC_REG_RTC_UPDATE0, 0x00);
        return -1;
    }
    pmic_write_reg(PMIC_REG_RTC_UPDATE0, 0x00);
    *seconds = (u32)b[0] | ((u32)b[1] << 8) | ((u32)b[2] << 16) |
               ((u32)b[3] << 24);
    return 0;
}

int pmic_set_rtc(u32 seconds)
{
    u8 b[4];
    if (!g_present) {
        return -1;
    }
    b[0] = (u8)seconds;
    b[1] = (u8)(seconds >> 8);
    b[2] = (u8)(seconds >> 16);
    b[3] = (u8)(seconds >> 24);
    if (i2c_write_regs(PMIC_I2C_BUS, PMIC_ADDR, PMIC_REG_RTC0, b, 4) != 0) {
        return -1;
    }
    return pmic_write_reg(PMIC_REG_RTC_UPDATE1, 0x01);
}

int pmic_battery_percent(void)
{
    u8 soc = 0;
    if (i2c_read_regs(PMIC_I2C_BUS, 0x36, 0x04, &soc, 1) != 0) {
        return -1;
    }
    return soc;
}

void pmic_dump(void)
{
    u8 v = 0;
    printk("pmic: MAX77663 %s\n", g_present ? "present" : "absent");
    if (g_present && pmic_read_reg(PMIC_REG_STATUS, &v) == 0) {
        printk("pmic: status=0x%02x battery=%d%%\n", v, pmic_battery_percent());
    }
}

#endif
