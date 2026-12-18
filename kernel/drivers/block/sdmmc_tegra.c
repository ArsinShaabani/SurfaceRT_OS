/*
 * SurfaceRT_OS - Tegra SDHCI host controller driver (Tegra 3 & Tegra 4)
 *
 * Drives internal eMMC (SDMMC4), microSD (SDMMC3 on Surface 2, SDMMC1 on
 * Surface RT), and exports the Wi-Fi SDIO slot (SDMMC1 on Surface 2, SDMMC2
 * on Surface RT) for CMD52/CMD53 transport drivers.
 */
#include <srtos/types.h>
#include <srtos/kernel.h>
#include <srtos/block.h>
#include <srtos/arch.h>
#include <srtos/string.h>
#include <srtos/gpio.h>
#include <srtos/clock.h>
#include <srtos/soc.h>
#include <srtos/sd_bits.h>

#define SDMMC_TIMEOUT_MS 500u
#define MAX_BLOCKS_PER_XFER 64u

struct sdmmc_host {
    const char *name;
    int index;          /* SDMMC controller number 1..4 */
    int clk_id;
    u32 base;
    u32 ocr;
    u32 rca;
    u32 capacity_blocks;
    int high_capacity;
    int present;
    int is_sdio;
    int read_only;
    struct block_device bd;
};

static struct sdmmc_host hosts[4];

static int sdmmc_clk_id(int index)
{
    switch (index) {
    case 1: return TEGRA_CLK_SDMMC1;
    case 3: return TEGRA_CLK_SDMMC3;
    case 4: return TEGRA_CLK_SDMMC4;
    default: return -1;
    }
}

static inline u32 mmc_rd32(struct sdmmc_host *h, u32 off) { return readl(h->base + off); }
static inline void mmc_wr32(struct sdmmc_host *h, u32 off, u32 v) { writel(v, h->base + off); }
static inline u16 mmc_rd16(struct sdmmc_host *h, u32 off) { return readw(h->base + off); }
static inline void mmc_wr16(struct sdmmc_host *h, u32 off, u16 v) { writew(v, h->base + off); }
static inline u8 mmc_rd8(struct sdmmc_host *h, u32 off) { return readb(h->base + off); }
static inline void mmc_wr8(struct sdmmc_host *h, u32 off, u8 v) { writeb(v, h->base + off); }

static inline u32 mmc_state(struct sdmmc_host *h)
{
    return mmc_rd32(h, SDHCI_PRESENT_STATE);
}

static int mmc_wait_state(struct sdmmc_host *h, u32 mask, u32 value)
{
    u32 start = (u32)clock_uptime_ms();
    while ((mmc_state(h) & mask) != value) {
        if ((u32)clock_uptime_ms() - start > SDMMC_TIMEOUT_MS) {
            return -1;
        }
    }
    return 0;
}

static int mmc_reset(struct sdmmc_host *h)
{
    u32 start = (u32)clock_uptime_ms();
    mmc_wr8(h, SDHCI_SOFTWARE_RESET, 0x01u); /* reset all */
    while (mmc_rd8(h, SDHCI_SOFTWARE_RESET) & 0x01u) {
        if ((u32)clock_uptime_ms() - start > SDMMC_TIMEOUT_MS) {
            return -1;
        }
    }
    mmc_wr8(h, SDHCI_TIMEOUT_CONTROL, 0x0Eu);
    mmc_wr16(h, SDHCI_NORMAL_INT_STATUS, 0xFFFFu);
    mmc_wr16(h, SDHCI_ERROR_INT_STATUS, 0xFFFFu);
    mmc_wr16(h, SDHCI_NORMAL_INT_ENABLE, 0x0033u); /* cmd/xfer/buf rdy */
    mmc_wr16(h, SDHCI_ERROR_INT_ENABLE, 0xFFFFu);
    mmc_wr16(h, SDHCI_NORMAL_INT_SIGNAL, 0x0000u);
    mmc_wr16(h, SDHCI_ERROR_INT_SIGNAL, 0x0000u);
    return 0;
}

static void mmc_set_clock(struct sdmmc_host *h, u32 hz)
{
    u32 caps = mmc_rd32(h, SDHCI_CAPABILITIES);
    u32 base_mhz = (caps >> 8) & 0xFFu;
    u32 base_hz = base_mhz ? base_mhz * 1000000u : 48000000u;
    u32 div = 0;
    u16 clk;
    u32 start;

    mmc_wr16(h, SDHCI_CLOCK_CONTROL, 0);
    if (!hz) {
        return;
    }
    if (base_hz > hz) {
        div = (base_hz + (2u * hz) - 1u) / (2u * hz);
        if (div == 0) {
            div = 1;
        }
        if (div > 0x3FFu) {
            div = 0x3FFu;
        }
    }
    clk = (u16)(((div & 0xFFu) << 8) | (((div >> 8) & 0x03u) << 6) | BIT(0));
    mmc_wr16(h, SDHCI_CLOCK_CONTROL, clk);
    start = (u32)clock_uptime_ms();
    while (!(mmc_rd16(h, SDHCI_CLOCK_CONTROL) & BIT(1))) {
        if ((u32)clock_uptime_ms() - start > 50u) {
            break;
        }
    }
    mmc_wr16(h, SDHCI_CLOCK_CONTROL, (u16)(clk | BIT(2)));
    mdelay(1);
}

static void mmc_set_bus_width(struct sdmmc_host *h, int width)
{
    u8 ctrl = (u8)(mmc_rd8(h, SDHCI_HOST_CONTROL) & ~0x22u);
    if (width == 4) {
        ctrl |= 0x02u;
    } else if (width == 8) {
        ctrl |= 0x20u;
    }
    mmc_wr8(h, SDHCI_HOST_CONTROL, ctrl);
}

static int mmc_send_cmd(struct sdmmc_host *h, u32 idx, u32 arg, u32 flags,
                        u32 *resp)
{
    u16 cmd = (u16)(((idx & 0x3Fu) << 8) | (flags & 0xFFu));
    u32 start;
    int i;

    if (mmc_wait_state(h, BIT(0) | BIT(1), 0) != 0) {
        return -1;
    }
    mmc_wr16(h, SDHCI_NORMAL_INT_STATUS, 0xFFFFu);
    mmc_wr16(h, SDHCI_ERROR_INT_STATUS, 0xFFFFu);
    mmc_wr32(h, SDHCI_ARGUMENT, arg);
    mmc_wr16(h, SDHCI_COMMAND, cmd);

    start = (u32)clock_uptime_ms();
    for (;;) {
        u16 st = mmc_rd16(h, SDHCI_NORMAL_INT_STATUS);
        if (st & BIT(15)) {
            u16 err = mmc_rd16(h, SDHCI_ERROR_INT_STATUS);
            mmc_wr16(h, SDHCI_ERROR_INT_STATUS, err);
            mmc_wr16(h, SDHCI_NORMAL_INT_STATUS, 0xFFFFu);
            pr_debug("sdmmc%d: cmd%u err 0x%04x\n", h->index, idx, err);
            return -1;
        }
        if (st & BIT(0)) {
            mmc_wr16(h, SDHCI_NORMAL_INT_STATUS, BIT(0));
            break;
        }
        if ((u32)clock_uptime_ms() - start > SDMMC_TIMEOUT_MS) {
            return -1;
        }
    }
    if ((flags & 0x03u) == 0x03u) { /* R1b busy wait */
        (void)mmc_wait_state(h, BIT(1), 0);
    }
    if (resp) {
        for (i = 0; i < 4; i++) {
            resp[i] = mmc_rd32(h, SDHCI_RESPONSE + (u32)i * 4u);
        }
    }
    return 0;
}

static int mmc_pio_cmd(struct sdmmc_host *h, u16 cmd_idx, u32 arg, u32 blocks,
                       void *buf, int write)
{
    u32 *p = (u32 *)buf;
    u32 b, w;
    u16 xfer_mode = (u16)((blocks > 1u ? (BIT(5) | BIT(1)) : 0u) |
                          (write ? 0u : BIT(4)));
    u16 cmd_reg = (u16)((cmd_idx << 8) | BIT(5) | BIT(4) | BIT(3) | 0x02u);

    if (!blocks) {
        blocks = 1;
    }
    if (mmc_wait_state(h, BIT(0) | BIT(1), 0) != 0) {
        return -1;
    }
    mmc_wr16(h, SDHCI_NORMAL_INT_STATUS, 0xFFFFu);
    mmc_wr16(h, SDHCI_ERROR_INT_STATUS, 0xFFFFu);
    mmc_wr16(h, SDHCI_BLOCK_SIZE, 512u);
    mmc_wr16(h, SDHCI_BLOCK_COUNT, (u16)blocks);
    mmc_wr32(h, SDHCI_ARGUMENT, arg);
    mmc_wr16(h, SDHCI_TRANSFER_MODE, xfer_mode);
    mmc_wr16(h, SDHCI_COMMAND, cmd_reg);

    /* Wait for command complete first. */
    {
        u32 start = (u32)clock_uptime_ms();
        while (!(mmc_rd16(h, SDHCI_NORMAL_INT_STATUS) & BIT(0))) {
            if (mmc_rd16(h, SDHCI_NORMAL_INT_STATUS) & BIT(15)) {
                mmc_wr16(h, SDHCI_ERROR_INT_STATUS, 0xFFFFu);
                mmc_wr16(h, SDHCI_NORMAL_INT_STATUS, 0xFFFFu);
                mmc_wr8(h, SDHCI_SOFTWARE_RESET, 0x06u); /* reset CMD+DAT */
                return -1;
            }
            if ((u32)clock_uptime_ms() - start > SDMMC_TIMEOUT_MS) {
                mmc_wr8(h, SDHCI_SOFTWARE_RESET, 0x06u);
                return -1;
            }
        }
        mmc_wr16(h, SDHCI_NORMAL_INT_STATUS, BIT(0));
    }

    for (b = 0; b < blocks; b++) {
        u32 start = (u32)clock_uptime_ms();
        u32 ready_bit = write ? BIT(10) : BIT(11);
        while (!(mmc_state(h) & ready_bit)) {
            if (mmc_rd16(h, SDHCI_NORMAL_INT_STATUS) & BIT(15)) {
                mmc_wr16(h, SDHCI_ERROR_INT_STATUS, 0xFFFFu);
                mmc_wr16(h, SDHCI_NORMAL_INT_STATUS, 0xFFFFu);
                return -1;
            }
            if ((u32)clock_uptime_ms() - start > SDMMC_TIMEOUT_MS) {
                return -1;
            }
        }
        for (w = 0; w < 128u; w++) {
            if (write) {
                mmc_wr32(h, SDHCI_BUFFER, *p++);
            } else {
                *p++ = mmc_rd32(h, SDHCI_BUFFER);
            }
        }
    }

    {
        u32 start = (u32)clock_uptime_ms();
        while (!(mmc_rd16(h, SDHCI_NORMAL_INT_STATUS) & BIT(1))) {
            if (mmc_rd16(h, SDHCI_NORMAL_INT_STATUS) & BIT(15)) {
                mmc_wr16(h, SDHCI_ERROR_INT_STATUS, 0xFFFFu);
                mmc_wr16(h, SDHCI_NORMAL_INT_STATUS, 0xFFFFu);
                return -1;
            }
            if ((u32)clock_uptime_ms() - start > SDMMC_TIMEOUT_MS) {
                return -1;
            }
        }
    }
    mmc_wr16(h, SDHCI_NORMAL_INT_STATUS, 0xFFFFu);
    if (blocks > 1u) {
        (void)mmc_send_cmd(h, 12u, 0, 0x03u | 0x18u, 0); /* STOP_TRANSMISSION */
    }
    return 0;
}

static int mmc_pio_transfer(struct sdmmc_host *h, u32 addr, u32 blocks, void *buf,
                            int write)
{
    u16 cmd_idx = write ? (blocks > 1u ? 25u : 24u) : (blocks > 1u ? 18u : 17u);
    return mmc_pio_cmd(h, cmd_idx, addr, blocks, buf, write);
}

#define CMD_RESP_NONE    0x00u
#define CMD_RESP_136     0x01u
#define CMD_RESP_48      0x02u
#define CMD_RESP_48_BUSY 0x03u
#define CMD_CRC_CHECK    0x08u
#define CMD_IDX_CHECK    0x10u

#define extract_bits(resp, start, end) sd_extract_bits((resp), (start), (end))

static int sd_send_acmd(struct sdmmc_host *h, u32 acmd, u32 arg, u32 *resp)
{
    u32 rca = h->rca << 16;
    if (mmc_send_cmd(h, 55, rca, CMD_RESP_48 | CMD_CRC_CHECK | CMD_IDX_CHECK,
                     0) != 0) {
        return -1;
    }
    return mmc_send_cmd(h, acmd, arg,
                        CMD_RESP_48 | CMD_CRC_CHECK | CMD_IDX_CHECK, resp);
}

static int sdmmc_identify(struct sdmmc_host *h, int is_sd)
{
    u32 resp[4];
    u32 ocr = 0;
    int i, tries = 100;

    mmc_set_clock(h, 400000);
    mdelay(2);
    mmc_send_cmd(h, 0, 0, CMD_RESP_NONE, 0);
    mdelay(2);

    if (is_sd) {
        mmc_send_cmd(h, 8, 0x1AAu, CMD_RESP_48 | CMD_CRC_CHECK | CMD_IDX_CHECK,
                     resp);
    }

    for (i = 0; i < tries; i++) {
        if (is_sd) {
            if (sd_send_acmd(h, 41, 0x40FF8000u, &ocr) != 0) {
                mdelay(10);
                continue;
            }
        } else {
            if (mmc_send_cmd(h, 1, 0x40FF8080u, CMD_RESP_48, &ocr) != 0) {
                mdelay(10);
                continue;
            }
        }
        if (ocr & BIT(31)) {
            break;
        }
        mdelay(10);
    }
    if (!(ocr & BIT(31))) {
        return -1;
    }
    h->ocr = ocr;
    h->high_capacity = (ocr & BIT(30)) ? 1 : 0;

    if (mmc_send_cmd(h, 2, 0, CMD_RESP_136 | CMD_CRC_CHECK, resp) != 0) {
        return -1;
    }
    if (is_sd) {
        if (mmc_send_cmd(h, 3, 0, CMD_RESP_48 | CMD_CRC_CHECK | CMD_IDX_CHECK,
                         resp) != 0) {
            return -1;
        }
        h->rca = (resp[0] >> 16) & 0xFFFFu;
    } else {
        h->rca = 1;
        if (mmc_send_cmd(h, 3, h->rca << 16,
                         CMD_RESP_48 | CMD_CRC_CHECK | CMD_IDX_CHECK, resp) != 0) {
            return -1;
        }
    }

    if (mmc_send_cmd(h, 9, h->rca << 16, CMD_RESP_136 | CMD_CRC_CHECK, resp) != 0) {
        return -1;
    }
    {
        /* SDHCI R2 shifts the 128-bit CSD right by 8 bits (CRC7 + end bit stripped),
         * so CSD[s..e] lives at bits [(s - 8)..(e - 8)] in resp[0..3]. */
        u32 read_bl_len = extract_bits(resp, 72, 75);
        if (is_sd && extract_bits(resp, 118, 119) == 1u) {
            /* SD CSD v2.0 (SDHC/SDXC): C_SIZE is CSD[69:48] -> resp[61:40] */
            u32 c_size_v2 = extract_bits(resp, 40, 61);
            h->capacity_blocks = (c_size_v2 + 1u) * 1024u;
        } else {
            /* SD CSD v1.0 & eMMC CSD: C_SIZE is CSD[73:62] -> resp[65:54],
             * C_SIZE_MULT is CSD[49:47] -> resp[41:39]. */
            u32 c_size = extract_bits(resp, 54, 65);
            u32 c_size_mult = extract_bits(resp, 39, 41);
            if (read_bl_len > 11u) read_bl_len = 9u;
            {
                u64 blocks = (u64)(c_size + 1u) << (c_size_mult + 2u);
                u64 bytes = blocks << read_bl_len;
                h->capacity_blocks = (u32)(bytes / 512u);
            }
        }
    }

    if (mmc_send_cmd(h, 7, h->rca << 16, CMD_RESP_48_BUSY | CMD_CRC_CHECK, 0) != 0) {
        return -1;
    }
    mmc_send_cmd(h, 16, 512, CMD_RESP_48, 0);
    if (!is_sd) {
        static u8 ext_csd[512] __aligned(4);
        int tries_ext;
        for (tries_ext = 0; tries_ext < 3; tries_ext++) {
            memset(ext_csd, 0, sizeof(ext_csd));
            if (mmc_pio_cmd(h, 8u, 0u, 1u, ext_csd, 0) == 0) {
                u32 sec_count = (u32)ext_csd[212] | ((u32)ext_csd[213] << 8) |
                                ((u32)ext_csd[214] << 16) | ((u32)ext_csd[215] << 24);
                if (sec_count > 0u) {
                    h->capacity_blocks = sec_count;
                    h->high_capacity = 1;
                    break;
                }
            }
            mmc_wr8(h, SDHCI_SOFTWARE_RESET, 0x06u);
            mdelay(2);
        }
    }
    if (is_sd) {
        if (sd_send_acmd(h, 6, 2, 0) == 0) {
            mmc_set_bus_width(h, 4);
        }
    } else {
        /* Switch eMMC bus width via CMD6 and verify with an actual LBA 0 read;
         * automatically fall back 8-bit -> 4-bit -> 1-bit if PIO read fails. */
        static u8 probe_sec[512] __aligned(4);
        int widths[3] = { 8, 4, 1 };
        u32 args[3]   = { 0x03B70200u, 0x03B70100u, 0x03B70000u };
        int wi, ok_width = 1;
        for (wi = 0; wi < 3; wi++) {
            if (mmc_send_cmd(h, 6, args[wi],
                             CMD_RESP_48_BUSY | CMD_CRC_CHECK | CMD_IDX_CHECK, 0) == 0) {
                mmc_set_bus_width(h, widths[wi]);
                mdelay(1);
                if (mmc_pio_cmd(h, 17u, 0u, 1u, probe_sec, 0) == 0) {
                    ok_width = widths[wi];
                    break;
                }
                mmc_wr8(h, SDHCI_SOFTWARE_RESET, 0x06u);
                mdelay(1);
            }
        }
        mmc_set_bus_width(h, ok_width);
        pr_info("sdmmc%d: eMMC verified %d-bit bus (%u MiB)\n",
                h->index, ok_width,
                (u32)(((u64)h->capacity_blocks * 512ull) >> 20));
    }
    mmc_set_clock(h, 25000000);
    return 0;
}

static int sdmmc_bd_read(struct block_device *bd, u64 lba, u32 count, void *buf)
{
    struct sdmmc_host *h = (struct sdmmc_host *)bd->priv;
    u8 *p = (u8 *)buf;
    /* Use rock-solid single-block CMD17 reads on Tegra 4 SDHCI to avoid
     * CMD18/CMD12 multi-block PIO timeout/CRC errors on eMMC & microSD. */
    while (count) {
        u32 addr = h->high_capacity ? (u32)lba : (u32)(lba * 512u);
        if (mmc_pio_transfer(h, addr, 1u, p, 0) != 0) {
            mmc_wr8(h, SDHCI_SOFTWARE_RESET, 0x06u);
            mdelay(1);
            if (mmc_pio_transfer(h, addr, 1u, p, 0) != 0) {
                return -1;
            }
        }
        lba += 1u;
        count -= 1u;
        p += 512u;
    }
    return 0;
}

static int sdmmc_bd_write(struct block_device *bd, u64 lba, u32 count,
                          const void *buf)
{
    struct sdmmc_host *h = (struct sdmmc_host *)bd->priv;
    const u8 *p = (const u8 *)buf;
    if (h->read_only) {
        pr_warn("%s: write blocked in safe mode\n", h->name);
        return -1;
    }
    /* Use single-block CMD24 writes for maximum eMMC stability on Tegra 4
     * (avoids CMD25/CMD12 multi-block busy-state hangs). */
    while (count) {
        u32 addr = h->high_capacity ? (u32)lba : (u32)(lba * 512u);
        if (mmc_pio_transfer(h, addr, 1u, (void *)p, 1) != 0) {
            mmc_wr8(h, SDHCI_SOFTWARE_RESET, 0x06u);
            return -1;
        }
        lba += 1u;
        count -= 1u;
        p += 512u;
    }
    return 0;
}

static int sdmmc_bd_flush(struct block_device *bd)
{
    struct sdmmc_host *h = (struct sdmmc_host *)bd->priv;
    return mmc_send_cmd(h, 13, h->rca ? (h->rca << 16) : 0, CMD_RESP_48, 0);
}

struct sdmmc_host *sdmmc_host_get(int index)
{
    int i;
    for (i = 0; i < 4; i++) {
        if (hosts[i].index == index) {
            return &hosts[i];
        }
    }
    return 0;
}

static const struct {
    int index;
    const char *name;
    const char *what;
    int is_sd;
    int is_sdio;
} board_slots[] = {
    { PLATFORM_SDMMC_EMMC, "mmcblk0", "eMMC", 0, 0 },
    { PLATFORM_SDMMC_SD,   "mmcblk1", "microSD", 1, 0 },
    { PLATFORM_SDMMC_WIFI, "sdio0",   "Wi-Fi SDIO", 0, 1 },
};

int sdmmc_init(void)
{
    unsigned i;
    int found = 0;
    int safe = cmdline_has("safemode=1");

    memset(hosts, 0, sizeof(hosts));
    for (i = 0; i < ARRAY_SIZE(board_slots); i++) {
        struct sdmmc_host *h = &hosts[i];
        u32 state;

        h->index = board_slots[i].index;
        h->name = board_slots[i].name;
        h->is_sdio = board_slots[i].is_sdio;
        h->read_only = (safe && !board_slots[i].is_sd && !board_slots[i].is_sdio);
        h->clk_id = sdmmc_clk_id(h->index);
        h->base = TEGRA_SDMMC_BASE(h->index - 1);

        if (h->clk_id >= 0 && !tegra_dev_accessible(h->clk_id)) {
            pr_info("sdmmc%d: %s clock inactive (skipping)\n", h->index,
                    board_slots[i].what);
            continue;
        }

        mmc_wr8(h, SDHCI_POWER_CONTROL, 0);
        if (mmc_reset(h) != 0) {
            pr_warn("sdmmc%d: controller reset failed\n", h->index);
            continue;
        }
        mmc_wr8(h, SDHCI_POWER_CONTROL, 0x0Eu | BIT(0)); /* 3.3V, bus power */
        mdelay(2);
        mmc_set_clock(h, 400000);

        if (h->is_sdio) {
            h->present = 1;
            continue;
        }
        if (board_slots[i].is_sd) {
            state = mmc_state(h);
            if (!(state & BIT(16))) {
                pr_info("sdmmc%d: no card on %s\n", h->index, board_slots[i].what);
                continue;
            }
        }
        if (sdmmc_identify(h, board_slots[i].is_sd) != 0) {
            pr_warn("sdmmc%d: %s identification failed\n", h->index,
                    board_slots[i].what);
            continue;
        }
        h->present = 1;
        strlcpy(h->bd.name, h->name, sizeof(h->bd.name));
        h->bd.block_size = 512;
        h->bd.block_count = h->capacity_blocks;
        h->bd.priv = h;
        h->bd.read = sdmmc_bd_read;
        h->bd.write = sdmmc_bd_write;
        h->bd.flush = sdmmc_bd_flush;
        block_register(&h->bd);
        pr_info("sdmmc%d: %s ready, %u MiB%s, RCA 0x%04x\n", h->index,
                board_slots[i].what,
                (u32)(((u64)h->capacity_blocks * 512ull) >> 20),
                h->read_only ? " [RO]" : "", h->rca);
        found++;
    }
    return found ? 0 : -1;
}

/* ------------------------------------------------------------ SDIO access --- */
int sdio_cmd(int host_index, u32 cmd, u32 arg, u32 flags, u32 *resp)
{
    struct sdmmc_host *h = sdmmc_host_get(host_index);
    u32 f = (cmd == 5 || cmd == 3) ? CMD_RESP_48
                                   : (CMD_RESP_48 | CMD_CRC_CHECK | CMD_IDX_CHECK);
    if (!h || !h->present) {
        return -1;
    }
    (void)flags;
    return mmc_send_cmd(h, cmd, arg, f, resp);
}

int sdio_set_clock(int host_index, u32 hz)
{
    struct sdmmc_host *h = sdmmc_host_get(host_index);
    if (!h || !h->present) {
        return -1;
    }
    mmc_set_clock(h, hz);
    return 0;
}

int sdio_set_bus_width(int host_index, int width)
{
    struct sdmmc_host *h = sdmmc_host_get(host_index);
    if (!h || !h->present) {
        return -1;
    }
    mmc_set_bus_width(h, width);
    return 0;
}

int sdio_readb(int host_index, u8 fn, u32 addr, u8 *out)
{
    u32 resp[4];
    u32 arg = ((u32)(fn & 7u) << 28) | ((addr & 0x1FFFFu) << 9);
    if (sdio_cmd(host_index, 52, arg, 0, resp) != 0) {
        return -1;
    }
    if (out) {
        *out = (u8)(resp[0] & 0xFFu);
    }
    return 0;
}

int sdio_writeb(int host_index, u8 fn, u32 addr, u8 val)
{
    u32 resp[4];
    u32 arg = BIT(31) | ((u32)(fn & 7u) << 28) | ((addr & 0x1FFFFu) << 9) |
              (u32)val;
    return sdio_cmd(host_index, 52, arg, 0, resp);
}

int sdio_cmd53_fn(int host_index, u8 fn, int write, int incr_addr, u32 addr,
                  void *buf, u32 blocks, u32 block_size)
{
    struct sdmmc_host *h = sdmmc_host_get(host_index);
    u32 arg, b, w, nblocks, xfer_bytes, words;
    u8 *byte_p = (u8 *)buf;
    int block_mode;

    if (!h || !h->present || !buf || !block_size || block_size > 512u) {
        return -1;
    }
    block_mode = (blocks > 0u) ? 1 : 0;
    nblocks = block_mode ? blocks : 1u;
    xfer_bytes = block_mode ? block_size : block_size;

    if (mmc_wait_state(h, BIT(0) | BIT(1), 0) != 0) {
        return -1;
    }
    mmc_wr16(h, SDHCI_NORMAL_INT_STATUS, 0xFFFFu);
    mmc_wr16(h, SDHCI_ERROR_INT_STATUS, 0xFFFFu);
    mmc_wr16(h, SDHCI_BLOCK_SIZE, (u16)(xfer_bytes & 0xFFFu));
    mmc_wr16(h, SDHCI_BLOCK_COUNT, (u16)nblocks);

    {
        u32 count_field = block_mode
                              ? (blocks & 0x1FFu)
                              : ((block_size == 512u) ? 0u : (block_size & 0x1FFu));
        arg = ((write ? 1u : 0u) << 31) | ((u32)(fn & 7u) << 28) |
              (block_mode ? BIT(27) : 0u) | (incr_addr ? BIT(26) : 0u) |
              ((addr & 0x1FFFFu) << 9) | count_field;
    }
    mmc_wr32(h, SDHCI_ARGUMENT, arg);
    mmc_wr16(h, SDHCI_TRANSFER_MODE,
             (u16)((nblocks > 1u ? (BIT(5) | BIT(1)) : 0u) |
                   (write ? 0u : BIT(4))));
    mmc_wr16(h, SDHCI_COMMAND,
             (u16)((53u << 8) | BIT(5) | BIT(4) | BIT(3) | 0x02u));

    {
        u32 start = (u32)clock_uptime_ms();
        while (!(mmc_rd16(h, SDHCI_NORMAL_INT_STATUS) & BIT(0))) {
            if (mmc_rd16(h, SDHCI_NORMAL_INT_STATUS) & BIT(15)) {
                mmc_wr16(h, SDHCI_ERROR_INT_STATUS, 0xFFFFu);
                mmc_wr16(h, SDHCI_NORMAL_INT_STATUS, 0xFFFFu);
                mmc_wr8(h, SDHCI_SOFTWARE_RESET, 0x06u);
                return -1;
            }
            if ((u32)clock_uptime_ms() - start > SDMMC_TIMEOUT_MS) {
                mmc_wr8(h, SDHCI_SOFTWARE_RESET, 0x06u);
                return -1;
            }
        }
        mmc_wr16(h, SDHCI_NORMAL_INT_STATUS, BIT(0));
    }

    words = (xfer_bytes + 3u) / 4u;
    for (b = 0; b < nblocks; b++) {
        u32 start = (u32)clock_uptime_ms();
        u32 ready_bit = write ? BIT(10) : BIT(11);
        while (!(mmc_state(h) & ready_bit)) {
            if (mmc_rd16(h, SDHCI_NORMAL_INT_STATUS) & BIT(15)) {
                mmc_wr16(h, SDHCI_ERROR_INT_STATUS, 0xFFFFu);
                mmc_wr16(h, SDHCI_NORMAL_INT_STATUS, 0xFFFFu);
                mmc_wr8(h, SDHCI_SOFTWARE_RESET, 0x06u);
                return -1;
            }
            if ((u32)clock_uptime_ms() - start > SDMMC_TIMEOUT_MS) {
                mmc_wr8(h, SDHCI_SOFTWARE_RESET, 0x06u);
                return -1;
            }
        }
        for (w = 0; w < words; w++) {
            u32 rem = xfer_bytes - w * 4u;
            u32 ncpy = rem > 4u ? 4u : rem;
            if (write) {
                u32 v = 0;
                memcpy(&v, byte_p, ncpy);
                mmc_wr32(h, SDHCI_BUFFER, v);
            } else {
                u32 v = mmc_rd32(h, SDHCI_BUFFER);
                memcpy(byte_p, &v, ncpy);
            }
            byte_p += ncpy;
        }
    }
    {
        u32 start = (u32)clock_uptime_ms();
        while (!(mmc_rd16(h, SDHCI_NORMAL_INT_STATUS) & BIT(1))) {
            if (mmc_rd16(h, SDHCI_NORMAL_INT_STATUS) & BIT(15)) {
                mmc_wr16(h, SDHCI_ERROR_INT_STATUS, 0xFFFFu);
                mmc_wr16(h, SDHCI_NORMAL_INT_STATUS, 0xFFFFu);
                return -1;
            }
            if ((u32)clock_uptime_ms() - start > SDMMC_TIMEOUT_MS) {
                return -1;
            }
        }
    }
    mmc_wr16(h, SDHCI_NORMAL_INT_STATUS, 0xFFFFu);
    return 0;
}

int sdio_cmd53(int host_index, int write, u32 addr, void *buf, u32 blocks,
               u32 block_size)
{
    return sdio_cmd53_fn(host_index, 1u, write, 1, addr, buf, blocks, block_size);
}
