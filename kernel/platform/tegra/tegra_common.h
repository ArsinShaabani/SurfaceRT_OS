/*
 * NVIDIA Tegra register map - shared by Tegra 3 (T30) and Tegra 4 (T114).
 *
 * All addresses are physical. Nothing outside kernel/platform/ may contain
 * hardcoded peripheral base addresses.
 */
#ifndef SRTOS_TEGRA_COMMON_H
#define SRTOS_TEGRA_COMMON_H

#include <srtos/types.h>

/* ---------------------------------------------------- ARM periph / GIC --- */
#define TEGRA_GIC_DIST_BASE 0x50041000u
#define TEGRA_GIC_CPU_BASE  0x50042000u

/* ---------------------------------------------------------------- memory --- */
#define TEGRA_RAM_BASE     0x80000000u
#define TEGRA_RAM_SIZE_MAX 0x80000000u /* up to 2 GiB */

/* -------------------------------------------------------------- timers --- */
#define TEGRA_TMR_BASE       0x60005000u
#define TMR_USEC_CNTR        0x10u
#define TMR_USEC_CFG         0x14u
#define TMR_FREEZE           0x4Cu
#define TEGRA_TMR_TIMER_BASE 0x60005008u
#define TMR_PTV              0x00
#define TMR_PCR              0x04
#define TMR_PCR_INTR         BIT(30)
#define TMR_PTV_EN           BIT(31)
#define TMR_PTV_PERIODIC     BIT(30)

/* ---------------------------------------------------- CAR (clocks/reset) --- */
#define TEGRA_CAR_BASE       0x60006000u
#define CAR_RST_DEVICES_L    0x004u
#define CAR_RST_DEVICES_H    0x008u
#define CAR_RST_DEVICES_U    0x00Cu
#define CAR_CLK_OUT_ENB_L    0x010u
#define CAR_CLK_OUT_ENB_H    0x014u
#define CAR_CLK_OUT_ENB_U    0x018u
#define CAR_RST_DEVICES_V    0x358u
#define CAR_RST_DEVICES_W    0x35Cu
#define CAR_CLK_OUT_ENB_V    0x360u
#define CAR_CLK_OUT_ENB_W    0x364u

#define TEGRA_CLK_UARTA      6
#define TEGRA_CLK_I2C1       12
#define TEGRA_CLK_SDMMC1     14
#define TEGRA_CLK_SDMMC4     15
#define TEGRA_CLK_PWM        17
#define TEGRA_CLK_USB1       22
#define TEGRA_CLK_DISP1      27
#define TEGRA_CLK_I2C5       47
#define TEGRA_CLK_I2C2       54
#define TEGRA_CLK_USB2       58
#define TEGRA_CLK_USB3       59
#define TEGRA_CLK_I2C3       67
#define TEGRA_CLK_SDMMC3     69
#define TEGRA_CLK_XUSB_HOST  89
#define TEGRA_CLK_I2C4       103

static inline int tegra_clk_is_enabled(int id)
{
    u32 off, bit;
    if (id < 0 || id >= 160) {
        return 0;
    }
    bit = BIT(id & 31);
    if (id < 32) {
        off = CAR_CLK_OUT_ENB_L;
    } else if (id < 64) {
        off = CAR_CLK_OUT_ENB_H;
    } else if (id < 96) {
        off = CAR_CLK_OUT_ENB_U;
    } else if (id < 128) {
        off = CAR_CLK_OUT_ENB_V;
    } else {
        off = CAR_CLK_OUT_ENB_W;
    }
    return (readl(TEGRA_CAR_BASE + off) & bit) != 0;
}

static inline int tegra_dev_in_reset(int id)
{
    u32 off, bit;
    if (id < 0 || id >= 160) {
        return 1;
    }
    bit = BIT(id & 31);
    if (id < 32) {
        off = CAR_RST_DEVICES_L;
    } else if (id < 64) {
        off = CAR_RST_DEVICES_H;
    } else if (id < 96) {
        off = CAR_RST_DEVICES_U;
    } else if (id < 128) {
        off = CAR_RST_DEVICES_V;
    } else {
        off = CAR_RST_DEVICES_W;
    }
    return (readl(TEGRA_CAR_BASE + off) & bit) != 0;
}

static inline int tegra_dev_accessible(int id)
{
    return tegra_clk_is_enabled(id) && !tegra_dev_in_reset(id);
}

static inline void tegra_clk_enable_unreset(int id)
{
    u32 clk_off, rst_off, bit;
    volatile int spin;
    if (id < 0 || id >= 160) {
        return;
    }
    bit = BIT(id & 31);
    if (id < 32) {
        clk_off = CAR_CLK_OUT_ENB_L; rst_off = CAR_RST_DEVICES_L;
    } else if (id < 64) {
        clk_off = CAR_CLK_OUT_ENB_H; rst_off = CAR_RST_DEVICES_H;
    } else if (id < 96) {
        clk_off = CAR_CLK_OUT_ENB_U; rst_off = CAR_RST_DEVICES_U;
    } else if (id < 128) {
        clk_off = CAR_CLK_OUT_ENB_V; rst_off = CAR_RST_DEVICES_V;
    } else {
        clk_off = CAR_CLK_OUT_ENB_W; rst_off = CAR_RST_DEVICES_W;
    }
    writel(readl(TEGRA_CAR_BASE + clk_off) | bit, TEGRA_CAR_BASE + clk_off);
    for (spin = 0; spin < 200; spin++) { __asm__ volatile(""); }
    if (readl(TEGRA_CAR_BASE + rst_off) & bit) {
        writel(readl(TEGRA_CAR_BASE + rst_off) & ~bit, TEGRA_CAR_BASE + rst_off);
        for (spin = 0; spin < 400; spin++) { __asm__ volatile(""); }
    }
}

/* ---------------------------------------------------------------- GPIO --- */
#define TEGRA_GPIO_BASE      0x6000D000u
#define TEGRA_GPIO_BANKS     8
#define GPIO_CNF             0x00u
#define GPIO_OE              0x10u
#define GPIO_OUT             0x20u
#define GPIO_IN              0x30u
#define GPIO_INT_STA         0x40u
#define GPIO_INT_ENB         0x50u
#define GPIO_INT_LVL         0x60u
#define GPIO_INT_CLR         0x70u
#define GPIO_MSK_CNF         0x80u
#define GPIO_MSK_OE          0x90u
#define GPIO_MSK_OUT         0xA0u

/* -------------------------------------------------------------- pin mux --- */
#define TEGRA_PINMUX_BASE    0x70000868u
#define TEGRA_PINGROUP_BASE  0x70000000u

/* ------------------------------------------------------------------ UART --- */
#define TEGRA_UART_BASE(n)   (0x70006000u + (u32)(n) * 0x40u)
#define UART_THR             0x00
#define UART_RBR             0x00
#define UART_IER             0x04
#define UART_IIR             0x08
#define UART_FCR             0x08
#define UART_LCR             0x0C
#define UART_MCR             0x10
#define UART_LSR             0x14
#define UART_MSR             0x18
#define UART_SPR             0x1C
#define UART_LSR_DR          0x01
#define UART_LSR_OE          0x02
#define UART_LSR_THRE        0x20
#define UART_LSR_TEMT        0x40
#define UART_LCR_DLAB        0x80
#define UART_LCR_8N1         0x03
#define UART_FCR_EN          0x01
#define UART_FCR_CLR_RX      0x02
#define UART_FCR_CLR_TX      0x04
#define UART_IER_RDA         0x01
#define UART_IER_THRE        0x02

/* ------------------------------------------------------------------- PWM --- */
#define TEGRA_PWM_BASE       0x7000A000u
#define PWM_CSR(ch)          ((u32)(ch) * 0x10u)
#define PWM_CSR_ENABLE       BIT(31)

/* ------------------------------------------------------------------- I2C --- */
/* Real Tegra 3 / Tegra 4 I2C bus apertures (bus 4 = DVC / PMIC at 0x7000D000). */
static inline uptr tegra_i2c_base(int bus)
{
    static const u32 addrs[5] = {
        0x7000C000u, /* bus 0: GEN1 / I2C1 */
        0x7000C400u, /* bus 1: GEN2 / I2C2 */
        0x7000C500u, /* bus 2: GEN3 / I2C3 */
        0x7000C700u, /* bus 3: CAM  / I2C4 */
        0x7000D000u, /* bus 4: DVC  / I2C5 */
    };
    return (bus >= 0 && bus < 5) ? addrs[bus] : 0u;
}

static inline int tegra_i2c_clk_id(int bus)
{
    static const int ids[5] = {
        TEGRA_CLK_I2C1, TEGRA_CLK_I2C2, TEGRA_CLK_I2C3,
        TEGRA_CLK_I2C4, TEGRA_CLK_I2C5
    };
    return (bus >= 0 && bus < 5) ? ids[bus] : -1;
}

#define TEGRA_I2C_BASE(n)    tegra_i2c_base(n)
#define I2C_CNFG             0x00
#define I2C_CMD_ADDR0        0x04
#define I2C_CMD_ADDR1        0x08
#define I2C_CMD_DATA1        0x0C
#define I2C_CMD_DATA2        0x10
#define I2C_STATUS           0x1C
#define I2C_SLCG             0x20
#define I2C_TX_FIFO          0x50
#define I2C_RX_FIFO          0x54
#define I2C_PACKET_TRANSFER_STATUS 0x58
#define I2C_FIFO_CONTROL     0x5C
#define I2C_FIFO_RX_FLUSH    BIT(0)
#define I2C_FIFO_TX_FLUSH    BIT(1)
#define I2C_FIFO_STATUS      0x60
#define I2C_INT_MASK         0x64
#define I2C_INT_STATUS       0x68
#define I2C_CLK_DIV          0x6C
#define I2C_CONFIG_LOAD      0x8C
#define I2C_MSTR_CONFIG_LOAD BIT(0)
#define I2C_CNFG_PACKET_MODE_EN BIT(10)
#define I2C_CNFG_NEW_MASTER  BIT(11)
#define I2C_CNFG_DEBOUNCE_2  (2u << 12)
#define I2C_CNFG_SEND        BIT(9)
#define I2C_CNFG_READ_MODE   BIT(10)
#define I2C_CNFG_NOACK       BIT(8)
#define I2C_STATUS_BUSY      BIT(0)
#define I2C_STATUS_CMD1_NOACK BIT(4)
#define I2C_STATUS_NOACK     (BIT(3) | BIT(4))
#define I2C_INT_ARB_LOST     BIT(2)
#define I2C_INT_NO_ACK       BIT(3)
#define I2C_INT_ALL_PACKETS_COMPLETE BIT(6)
#define I2C_INT_PACKET_XFER_COMPLETE BIT(7)
#define PACKET_HEADER0_I2C   0x00011010u /* PROTOCOL_I2C(1<<4)|CONT_ID(1<<12)|PKT_ID(1<<16) */
#define I2C_HEADER_REPEAT_START BIT(16)
#define I2C_HEADER_IE_ENABLE    BIT(17)
#define I2C_HEADER_READ         BIT(19)
#define I2C_CMD_READ         0x01
#define I2C_CMD_WRITE        0x00

/* ------------------------------------------------------------- RTC & PMC --- */
#define TEGRA_RTC_BASE       0x7000E000u
#define RTC_SECONDS          0x08u

#define TEGRA_PMC_BASE       0x7000E400u
#define PMC_CNTRL            0x00
#define PMC_CNTRL_MAIN_RST   BIT(4)
#define PMC_CNTRL_PWRREQ_OE  BIT(10)
#define PMC_SCRATCH0         0x50
#define PMC_SCRATCH1         0x54
#define PMC_SCRATCH39        0x138
#define PMC_RST_STATUS       0x1B4

/* ---------------------------------------------------------------- fuses --- */
#define TEGRA_FUSE_BASE      0x7000F800u
#define FUSE_SKU_DIRECT_CONFIG 0x1F8
#define FUSE_SPARE_BIT       0x250

/* --------------------------------------------------------------- SDMMC ---- */
#define TEGRA_SDMMC_BASE(n)  (0x78000000u + (u32)(n) * 0x200u)
#define SDHCI_DMA_ADDRESS    0x00
#define SDHCI_BLOCK_SIZE     0x04
#define SDHCI_BLOCK_COUNT    0x06
#define SDHCI_ARGUMENT       0x08
#define SDHCI_TRANSFER_MODE  0x0C
#define SDHCI_COMMAND        0x0E
#define SDHCI_RESPONSE       0x10
#define SDHCI_BUFFER         0x20
#define SDHCI_PRESENT_STATE  0x24
#define SDHCI_HOST_CONTROL   0x28
#define SDHCI_POWER_CONTROL  0x29
#define SDHCI_CLOCK_CONTROL  0x2C
#define SDHCI_TIMEOUT_CONTROL 0x2E
#define SDHCI_SOFTWARE_RESET 0x2F
#define SDHCI_NORMAL_INT_STATUS 0x30
#define SDHCI_ERROR_INT_STATUS  0x32
#define SDHCI_NORMAL_INT_ENABLE 0x34
#define SDHCI_ERROR_INT_ENABLE  0x36
#define SDHCI_NORMAL_INT_SIGNAL 0x38
#define SDHCI_ERROR_INT_SIGNAL  0x3A
#define SDHCI_CAPABILITIES   0x40
#define SDHCI_HOST_VERSION   0xFE

/* ------------------------------------------------------------------- DC ---- */
#define TEGRA_DC_BASE(n)             ((n) ? 0x54240000u : 0x54200000u)
/* Tegra DC registers are 32-bit word-indexed (byte offset = reg_idx * 4). */
#define DC_CMD_DISPLAY_COMMAND       0x032
#define DC_CMD_INT_STATUS            0x037 /* TRM p.1950: BIT(2) = V_BLANK_INT */
#define DC_CMD_INT_MASK              0x038 /* TRM p.1950 */
#define DC_CMD_STATE_ACCESS          0x040
#define DC_CMD_STATE_CONTROL         0x041 /* TRM p.1959: ACT_REQ / UPDATE */
#define DC_CMD_DISPLAY_WINDOW_HEADER 0x042
#define DC_WIN_WIN_OPTIONS           0x700
#define DC_WIN_COLOR_DEPTH           0x703
#define DC_WIN_POSITION              0x704
#define DC_WIN_SIZE                  0x705
#define DC_WIN_BUF_ADDR              0x800

#define TEGRA_CLK_2D                 21 /* TRM p.282: CLK_OUT_ENB_L BIT(21) */
#define TEGRA_CLK_3D                 24 /* TRM p.281: CLK_OUT_ENB_L BIT(24) */
#define TEGRA_CLK_HOST1X             28 /* TRM p.281: CLK_OUT_ENB_L BIT(28) */

/* ------------------------------------------------------------------ USB ---- */
#define TEGRA_USB_BASE(n)         (0x7D000000u + (u32)(n) * 0x4000u)
#define TEGRA_XUSB_BASE           0x70090000u
#define TEGRA_XUSB_PADCTL_BASE    0x7009F000u /* TRM p.24 / p.1649 */
#define XUSB_PADCTL_USB2_PAD_MUX  0x04u       /* bits [3:0]: 0=SNPS(EHCI), 1=XUSB */
#define TEGRA_USB_CAP_OFFSET      0x100u

/* ------------------------------------------- Tegra 4 TRM Verified Blocks --- */
#define TEGRA_HOST1X_BASE         0x54000000u /* TRM p.20 */
#define TEGRA_GR2D_BASE           0x54140000u /* TRM p.20, Ch.14 */
#define TEGRA_HDMI_BASE           0x54280000u /* TRM p.20, Ch.28 */
#define TEGRA_FLOW_CTRL_BASE      0x60007000u /* TRM p.20, Ch.19 */
#define TEGRA_AHUB_BASE           0x70080000u /* TRM p.24, Ch.24 */
#define TEGRA_SOC_THERM_BASE      0x70014000u /* TRM p.24, Ch.40 */

/* EHCI operational register offsets (relative to OP base = CAP + caplen) */
#define EHCI_USBCMD          0x00
#define EHCI_USBSTS          0x04
#define EHCI_USBINTR         0x08
#define EHCI_FRINDEX         0x0C
#define EHCI_CTRLDSSEGMENT   0x10
#define EHCI_PERIODICLISTBASE 0x14
#define EHCI_ASYNCLISTADDR   0x18
#define EHCI_PORTSC(n)       (0x44u + (u32)(n) * 4u)
#define EHCI_USBCMD_RUN      BIT(0)
#define EHCI_USBCMD_RST      BIT(1)
#define EHCI_USBCMD_PSE      BIT(4)
#define EHCI_USBCMD_ASE      BIT(5)
#define EHCI_USBSTS_HALTED   BIT(12)
#define EHCI_PORTSC_CONN     BIT(0)
#define EHCI_PORTSC_CONN_CHANGE BIT(1)
#define EHCI_PORTSC_ENABLE   BIT(2)
#define EHCI_PORTSC_RESET    BIT(8)
#define EHCI_PORTSC_POWER    BIT(12)
#define EHCI_PORTSC_OWNER    BIT(13)

/* ------------------------------------------------------------- chip IDs ---- */
#define TEGRA_APB_MISC_BASE  0x70000000u
#define APB_MISC_GP_HIDREV   0x804u

#endif /* SRTOS_TEGRA_COMMON_H */
