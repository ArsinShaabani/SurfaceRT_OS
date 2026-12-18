/*
 * SurfaceRT_OS - Tegra I2C controller (Packet Mode master)
 *
 * Uses the real Tegra 3/4 I2C base addresses (0x7000C000, 0x7000C400,
 * 0x7000C500, 0x7000C700, 0x7000D000), preserves firmware clock divisors,
 * and drives the hardware Packet Mode TX/RX FIFOs so multi-byte HID-over-I2C,
 * PMIC, and thermal reads complete cleanly with genuine NO_ACK detection.
 */
#include <srtos/i2c.h>
#include <srtos/kernel.h>
#include <srtos/arch.h>
#include <srtos/clock.h>
#include <srtos/string.h>
#include <srtos/soc.h>

#define I2C_TIMEOUT_US 20000u
#define I2C_SPIN_MAX   500000u
#define I2C_BUSES      5

static u8 g_bus_ready[I2C_BUSES];

static void i2c_config_load(uptr base)
{
    u64 start = clock_uptime_us();
    u32 spin = 0;
    writel(I2C_MSTR_CONFIG_LOAD, base + I2C_CONFIG_LOAD);
    while (readl(base + I2C_CONFIG_LOAD) & I2C_MSTR_CONFIG_LOAD) {
        if ((clock_uptime_us() - start) > 2000ull || ++spin > I2C_SPIN_MAX) {
            break;
        }
    }
}

static void i2c_flush_fifos(uptr base)
{
    u64 start = clock_uptime_us();
    u32 spin = 0;
    writel(I2C_FIFO_TX_FLUSH | I2C_FIFO_RX_FLUSH, base + I2C_FIFO_CONTROL);
    while (readl(base + I2C_FIFO_CONTROL) & (I2C_FIFO_TX_FLUSH | I2C_FIFO_RX_FLUSH)) {
        if ((clock_uptime_us() - start) > 2000ull || ++spin > I2C_SPIN_MAX) {
            break;
        }
    }
}

int i2c_init(void)
{
    int bus, alive = 0;
    for (bus = 0; bus < I2C_BUSES; bus++) {
        int clk_id = tegra_i2c_clk_id(bus);
        uptr base = TEGRA_I2C_BASE(bus);
        if (!base || clk_id < 0 || !tegra_dev_accessible(clk_id)) {
            g_bus_ready[bus] = 0;
            continue;
        }
        /* Preserve firmware's I2C_CLK_DIV; switch to Packet Mode master. */
        writel(0u, base + I2C_INT_MASK);
        writel(0xFFFFFFFFu, base + I2C_INT_STATUS);
        writel(I2C_CNFG_NEW_MASTER | I2C_CNFG_PACKET_MODE_EN | I2C_CNFG_DEBOUNCE_2,
               base + I2C_CNFG);
        i2c_flush_fifos(base);
        i2c_config_load(base);
        writel(0xFFFFFFFFu, base + I2C_INT_STATUS);
        g_bus_ready[bus] = 1;
        alive++;
    }
    pr_info("i2c: %d/%d buses ready (Packet Mode)\n", alive, I2C_BUSES);
    return alive ? 0 : -1;
}

static void i2c_recover(uptr base)
{
    writel(0xFFFFFFFFu, base + I2C_INT_STATUS);
    i2c_flush_fifos(base);
    writel(I2C_CNFG_NEW_MASTER | I2C_CNFG_PACKET_MODE_EN | I2C_CNFG_DEBOUNCE_2,
           base + I2C_CNFG);
    i2c_config_load(base);
    writel(0xFFFFFFFFu, base + I2C_INT_STATUS);
}

static int i2c_packet_xfer(uptr base, u8 addr, int is_read, int repeat_start,
                           u8 *buf, u32 len)
{
    u64 start = clock_uptime_us();
    u32 spin = 0;
    u32 hdr2, words, w;

    if (!len || len > 4096u || (!buf && len)) {
        return -1;
    }

    i2c_flush_fifos(base);
    writel(0xFFFFFFFFu, base + I2C_INT_STATUS);

    hdr2 = (((u32)addr & 0x7Fu) << 1) | I2C_HEADER_IE_ENABLE |
           (is_read ? I2C_HEADER_READ : 0u) |
           (repeat_start ? I2C_HEADER_REPEAT_START : 0u);

    writel(PACKET_HEADER0_I2C, base + I2C_TX_FIFO);
    writel(len - 1u, base + I2C_TX_FIFO);
    writel(hdr2, base + I2C_TX_FIFO);

    words = (len + 3u) / 4u;
    if (!is_read) {
        for (w = 0; w < words; w++) {
            u32 val = 0, b;
            for (b = 0; b < 4u; b++) {
                u32 idx = w * 4u + b;
                if (idx < len) {
                    val |= ((u32)buf[idx]) << (8u * b);
                }
            }
            while (((readl(base + I2C_FIFO_STATUS) >> 4) & 0xFu) == 0u) {
                u32 st = readl(base + I2C_INT_STATUS);
                if (st & (I2C_INT_NO_ACK | I2C_INT_ARB_LOST)) {
                    i2c_recover(base);
                    return -1;
                }
                if ((clock_uptime_us() - start) > (u64)I2C_TIMEOUT_US ||
                    ++spin > I2C_SPIN_MAX) {
                    i2c_recover(base);
                    return -1;
                }
            }
            writel(val, base + I2C_TX_FIFO);
        }
    } else {
        for (w = 0; w < words; w++) {
            u32 val, b;
            while ((readl(base + I2C_FIFO_STATUS) & 0xFu) == 0u) {
                u32 st = readl(base + I2C_INT_STATUS);
                if (st & (I2C_INT_NO_ACK | I2C_INT_ARB_LOST)) {
                    i2c_recover(base);
                    return -1;
                }
                if ((clock_uptime_us() - start) > (u64)I2C_TIMEOUT_US ||
                    ++spin > I2C_SPIN_MAX) {
                    i2c_recover(base);
                    return -1;
                }
            }
            val = readl(base + I2C_RX_FIFO);
            for (b = 0; b < 4u; b++) {
                u32 idx = w * 4u + b;
                if (idx < len) {
                    buf[idx] = (u8)(val >> (8u * b));
                }
            }
        }
    }

    for (;;) {
        u32 st = readl(base + I2C_INT_STATUS);
        if (st & (I2C_INT_NO_ACK | I2C_INT_ARB_LOST)) {
            i2c_recover(base);
            return -1;
        }
        if (st & (I2C_INT_PACKET_XFER_COMPLETE | I2C_INT_ALL_PACKETS_COMPLETE)) {
            writel(st, base + I2C_INT_STATUS);
            return 0;
        }
        if ((clock_uptime_us() - start) > (u64)I2C_TIMEOUT_US ||
            ++spin > I2C_SPIN_MAX) {
            i2c_recover(base);
            return -1;
        }
    }
}

int i2c_xfer_buf(int bus, u8 addr, const u8 *tx, u32 tx_len, u8 *rx, u32 rx_len)
{
    uptr base;
    if (bus < 0 || bus >= I2C_BUSES || !g_bus_ready[bus]) {
        return -1;
    }
    base = TEGRA_I2C_BASE(bus);
    if (tx && tx_len && rx && rx_len) {
        if (i2c_packet_xfer(base, addr, 0, 1, (u8 *)(uptr)tx, tx_len) != 0) {
            return -1;
        }
        return i2c_packet_xfer(base, addr, 1, 0, rx, rx_len);
    }
    if (tx && tx_len) {
        return i2c_packet_xfer(base, addr, 0, 0, (u8 *)(uptr)tx, tx_len);
    }
    if (rx && rx_len) {
        return i2c_packet_xfer(base, addr, 1, 0, rx, rx_len);
    }
    return -1;
}

int i2c_write_regs(int bus, u8 addr, u8 reg, const u8 *buf, u32 len)
{
    u8 tmp[64];
    if (len > sizeof(tmp) - 1u) {
        return -1;
    }
    tmp[0] = reg;
    if (buf && len) {
        memcpy(tmp + 1, buf, len);
    }
    return i2c_xfer_buf(bus, addr, tmp, len + 1u, 0, 0);
}

int i2c_read_regs(int bus, u8 addr, u8 reg, u8 *buf, u32 len)
{
    if (!buf || !len) {
        return -1;
    }
    return i2c_xfer_buf(bus, addr, &reg, 1u, buf, len);
}

int i2c_read_reg(int bus, u8 addr, u8 reg, u8 *val)
{
    return i2c_read_regs(bus, addr, reg, val, 1u);
}

int i2c_write_reg(int bus, u8 addr, u8 reg, u8 val)
{
    return i2c_write_regs(bus, addr, reg, &val, 1u);
}

int i2c_probe(int bus, u8 addr)
{
    u8 tmp = 0;
    /* Use a clean 1-byte READ (repeat_start=0) so NACKs always end with a
     * proper STOP condition and never wedge the Tegra I2C state machine. */
    return i2c_xfer_buf(bus, addr, 0, 0, &tmp, 1u);
}

int i2c_scan(int bus)
{
    int addr, found = 0;
    if (bus < 0 || bus >= I2C_BUSES) {
        printk("i2c: invalid bus %d (0..4)\n", bus);
        return -1;
    }
    if (!g_bus_ready[bus]) {
        printk("i2c%d: unclocked/inactive\n", bus);
        return -1;
    }
    printk("i2c%d scan (0x%08x):", bus, (u32)TEGRA_I2C_BASE(bus));
    for (addr = 0x03; addr <= 0x77; addr++) {
        if (i2c_probe(bus, (u8)addr) == 0) {
            printk(" 0x%02x", addr);
            found++;
        }
    }
    if (!found) {
        printk(" (no ACKs)");
    }
    printk("\n");
    return found;
}

void i2c_dump(void)
{
    int bus;
    for (bus = 0; bus < I2C_BUSES; bus++) {
        uptr base = TEGRA_I2C_BASE(bus);
        if (!g_bus_ready[bus]) {
            printk("i2c%d @ 0x%08x: inactive\n", bus, (u32)base);
            continue;
        }
        printk("i2c%d @ 0x%08x: status=0x%08x cnfg=0x%08x\n", bus, (u32)base,
               readl(base + I2C_STATUS), readl(base + I2C_CNFG));
    }
}
