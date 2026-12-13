/*
 * NVIDIA Tegra 4 (T114) - Microsoft Surface 2 ("Surface RT 2", 2013).
 *
 * Board wiring verified against tegra114-microsoft-surface-2.dts & factory BMR INFs:
 *   PMIC       TI TPS65913 (Palmas) on I2C-4 @ 0x58
 *   Charger    TI TPS65090 on I2C-4 @ 0x48
 *   Temp       ON Semi NCT1008 on I2C-2 @ 0x4C
 *   Touch      HID-over-I2C on I2C-1 @ 0x4B
 *   Cover      HID-over-I2C on I2C-0 (detect GPIO 0x90)
 *   eMMC       SDMMC4 (0x78000600, 8-bit)
 *   microSD    SDMMC3 (0x78000400, 4-bit, CD GPIO 0xAA)
 *   Wi-Fi      Marvell 88W8797 (SD\VID_02DF&PID_9129) on SDMMC1 (0x78000000)
 *   USB        NVIDIA EHCI (NVDA0103/0203) & Tegra XUSB xHCI (NVDA0214)
 *   Backlight  PWM0 (0x7000A000), enable GPIO 0xE2
 *   Buttons    Power 0xA8, Win 0x45 (MSHW0101), VolDown 0x89, VolUp 0x8A, Hall 0x8C
 */
#ifndef SRTOS_TEGRA114_H
#define SRTOS_TEGRA114_H

#define SRTOS_SOC_TEGRA114    1
#define SRTOS_SOC_NAME        "Tegra 4 (T114)"
#define SRTOS_PLATFORM_TOKEN  "tegra114"
#define SRTOS_BOARD_NAME      "Surface 2 (2013)"

#include "../tegra/tegra_common.h"

/* ------------------------------------------------------------- CPU cores --- */
#define PLATFORM_CPU_CORES    4
#define PLATFORM_CPU_NAME     "Cortex-A15"
#define PLATFORM_CPU_CLOCK_HZ 1800000000u

/* ------------------------------------------------------------ interrupts --- */
#define PLATFORM_IRQ_TIMER    30 /* ARM Generic Timer EL1 physical (PPI 30) */
#define PLATFORM_IRQ_UART_A   68
#define PLATFORM_TIMER_NAME   "arm-generic"

/* --------------------------------------------------------- board wiring ---- */
#define PLATFORM_PMIC_PALMAS     1
#define PLATFORM_PMIC_I2C_BUS    4
#define PLATFORM_PMIC_I2C_ADDR   0x58
#define PLATFORM_CHARGER_I2C_ADDR 0x48
#define PLATFORM_PMIC_NAME       "TPS65913 (Palmas)"

#define PLATFORM_SDMMC_EMMC      4
#define PLATFORM_SDMMC_SD        3
#define PLATFORM_SDMMC_WIFI      1
#define PLATFORM_WIFI_NAME       "Marvell 88W8797 (02DF:9129)"
#define PLATFORM_PANEL_HINT      "1920x1080"

#define PLATFORM_TEMP_I2C_BUS    2
#define PLATFORM_TEMP_I2C_ADDR   0x4C

#define PLATFORM_TOUCH_I2C_BUS   1
#define PLATFORM_TOUCH_I2C_ADDR  0x4B
#define PLATFORM_COVER_I2C_BUS   0
#define PLATFORM_COVER_DETECT_GPIO 0x90

#define PLATFORM_GPIO_BTN_POWER  0xA8
#define PLATFORM_GPIO_BTN_WIN    0x45
#define PLATFORM_GPIO_BTN_VOLDN  0x89
#define PLATFORM_GPIO_BTN_VOLUP  0x8A
#define PLATFORM_GPIO_HALL       0x8C
#define PLATFORM_GPIO_BL_EN      0xE2
#define PLATFORM_GPIO_USB3_VBUS  0x51
#define PLATFORM_PWM_BL_CH       0

#endif /* SRTOS_TEGRA114_H */
