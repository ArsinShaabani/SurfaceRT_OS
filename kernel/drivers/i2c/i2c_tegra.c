/*
 * SurfaceRT_OS - Tegra I2C controller (single-master register mode)
 *
 * Uses the real Tegra 3/4 I2C base addresses (0x7000C000, 0x7000C400,
 * 0x7000C500, 0x7000C700, 0x7000D000), checks CAR clock/reset per bus, and
 * triggers I2C_CONFIG_LOAD after divider/config updates.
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
        writel(I2C_CNFG_NEW_MASTER, base + I2C_CNFG);
        writel(0xFFFFFFFFu, base + I2C_INTR_MASK);
        i2c_config_load(base);
        g_bus_ready[bus] = 1;
        alive++;
    }
    pr_info("i2c: %d/%d buses clocked and ready\n", alive, I2C_BUSES);
    return alive ? 0 : -1;
}

static int i2c_wait_xfer(uptr base)
{
    u64 start = clock_uptime_us();
    u32 spin = 0;
    while (readl(base + I2C_CNFG) & I2C_CNFG_SEND) {
        if ((clock_uptime_us() - start) > (u64)I2C_TIMEOUT_US || ++spin > I2C_SPIN_MAX) {
            return -1;
        }
    }
    return 0;
}

static int i2c_xfer_raw(uptr base, u8 addr, int read_op, u32 *word, u32 len)
{
    u32 cnfg;
    if (len < 1 || len > 4) {
        return -1;
    }
    writel(((u32)addr << 1) | (read_op ? 1u : 0u), base + I2C_CMD_ADDR0);
    if (!read_op) {
        writel(*word, base + I2C_CMD_DATA1);
    }
    cnfg = I2C_CNFG_NEW_MASTER | (((len - 1u) & 3u) << 1) |
           (read_op ? I2C_CNFG_READ_MODE : 0u);
    writel(cnfg, base + I2C_CNFG);
    i2c_config_load(base);
    writel(cnfg | I2C_CNFG_SEND, base + I2C_CNFG);
    if (i2c_wait_xfer(base) != 0) {
        return -1;
    }
    if (readl(base + I2C_STATUS) & I2C_STATUS_NOACK) {
        return -1;
    }
    if (read_op) {
        *word = readl(base + I2C_CMD_DATA1);
    }
    return 0;
}

int i2c_write_regs(int bus, u8 addr, u8 reg, const u8 *buf, u32 len)
{
    uptr base;
    u32 data = reg;
    u32 i;
    if (bus < 0 || bus >= I2C_BUSES || !g_bus_ready[bus] || len > 3u) {
        return -1;
    }
    base = TEGRA_I2C_BASE(bus);
    for (i = 0; i < len; i++) {
        data |= ((u32)buf[i]) << (8u * (i + 1u));
    }
    return i2c_xfer_raw(base, addr, 0, &data, len + 1u);
}

int i2c_read_regs(int bus, u8 addr, u8 reg, u8 *buf, u32 len)
{
    uptr base;
    u32 data = reg;
    u32 i;
    if (bus < 0 || bus >= I2C_BUSES || !g_bus_ready[bus] || !len || len > 4u) {
        return -1;
    }
    base = TEGRA_I2C_BASE(bus);
    if (i2c_xfer_raw(base, addr, 0, &data, 1u) != 0) {
        return -1;
    }
    if (i2c_xfer_raw(base, addr, 1, &data, len) != 0) {
        return -1;
    }
    for (i = 0; i < len; i++) {
        buf[i] = (u8)(data >> (8u * i));
    }
    return 0;
}

int i2c_read_reg(int bus, u8 addr, u8 reg, u8 *val)
{
    return i2c_read_regs(bus, addr, reg, val, 1);
}

int i2c_write_reg(int bus, u8 addr, u8 reg, u8 val)
{
    return i2c_write_regs(bus, addr, reg, &val, 1);
}

int i2c_probe(int bus, u8 addr)
{
    u8 tmp = 0;
    return i2c_read_reg(bus, addr, 0x00, &tmp);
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
