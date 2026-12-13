/*
 * SurfaceRT_OS - Marvell Avastar SDIO Wi-Fi driver (88W8897 on Surface 2,
 * 88W8797 on Surface RT).
 *
 * Probes SDIO via CMD5/CMD3/CMD7/CCCR and looks for the non-redistributable
 * vendor firmware blob on the ESP (/firmware/sd8897.bin or /firmware/88w8797.bin).
 */
#include <srtos/kernel.h>
#include <srtos/net.h>
#include <srtos/vfs.h>
#include <srtos/mm.h>
#include <srtos/arch.h>
#include <srtos/string.h>
#include <srtos/clock.h>
#include <srtos/soc.h>

#define SDIO_HOST_INDEX PLATFORM_SDMMC_WIFI
#define SDIO_CCCR_BASE  0x00u

#if defined(SRTOS_SOC_TEGRA114)
#define FW_PATH_PRIMARY   "/firmware/sd8897.bin"
#define FW_PATH_FALLBACK  "/firmware/88w8797.bin"
#else
#define FW_PATH_PRIMARY   "/firmware/88w8797.bin"
#define FW_PATH_FALLBACK  "/firmware/sd8897.bin"
#endif

struct wlan_state {
    int present;
    int firmware_loaded;
    u16 rca;
    u8 cccr_rev;
    u8 func_count;
};

static struct wlan_state W;

int sdio_cmd(int host_index, u32 cmd, u32 arg, u32 flags, u32 *resp);
int sdio_cmd53(int host_index, int write, u32 addr, void *buf, u32 blocks,
               u32 block_size);

static int wlan_read_cccr(void)
{
    u32 resp[4];
    int i;
    for (i = 0; i < 8; i++) {
        if (sdio_cmd(SDIO_HOST_INDEX, 52, (0u << 28) | (SDIO_CCCR_BASE << 9),
                     0, resp) == 0) {
            W.cccr_rev = (u8)(resp[0] & 0xFFu);
            return 0;
        }
        mdelay(5);
    }
    return -1;
}

static int wlan_load_firmware(void)
{
    const char *path = FW_PATH_PRIMARY;
    u32 size = 0;
    u8 *fw = (u8 *)kmalloc(256 * 1024);
    int r;

    if (!fw) {
        return -1;
    }
    r = vfs_read_file(path, fw, 256 * 1024, &size);
    if (r != 0 || size < 1024) {
        path = FW_PATH_FALLBACK;
        r = vfs_read_file(path, fw, 256 * 1024, &size);
    }
    if (r != 0 || size < 1024) {
        kfree(fw);
        return -1;
    }
    pr_info("wlan: uploading %u KiB firmware from %s\n", size / 1024u, path);
    if (sdio_cmd53(SDIO_HOST_INDEX, 1, 0x00010000u, fw, (size + 511u) / 512u,
                   512u) != 0) {
        pr_err("wlan: firmware SDIO transfer failed\n");
        kfree(fw);
        return -1;
    }
    kfree(fw);
    return 0;
}

int wlan_init(void)
{
    u32 resp[4];

    memset(&W, 0, sizeof(W));
    pr_info("wlan: probing %s on sdmmc%d (SDIO)\n", PLATFORM_WIFI_NAME,
            SDIO_HOST_INDEX);

    if (sdio_cmd(SDIO_HOST_INDEX, 5, 0, 0, resp) != 0 ||
        !(resp[0] & 0x80000000u)) {
        pr_info("wlan: no SDIO answer on sdmmc%d (power-seq or clock off)\n",
                SDIO_HOST_INDEX);
        return -1;
    }
    W.present = 1;
    if (sdio_cmd(SDIO_HOST_INDEX, 3, 0, 0, resp) != 0) {
        return -1;
    }
    W.rca = (u16)(resp[0] >> 16);
    if (sdio_cmd(SDIO_HOST_INDEX, 7, (u32)W.rca << 16, 0, resp) != 0) {
        return -1;
    }
    if (wlan_read_cccr() != 0) {
        pr_warn("wlan: CCCR unreadable\n");
        return -1;
    }
    W.func_count = (u8)((W.cccr_rev >> 4) & 0x7u);
    pr_info("wlan: SDIO card rca 0x%04x, CCCR 0x%02x, %u fn(s)\n",
            W.rca, W.cccr_rev, W.func_count);

    if (wlan_load_firmware() != 0) {
        pr_warn("wlan: no firmware blob at %s (proprietary Marvell blob not "
                "redistributable)\n", FW_PATH_PRIMARY);
        W.firmware_loaded = 0;
        return -1;
    }
    W.firmware_loaded = 1;
    pr_warn("wlan: firmware uploaded; 802.11 command ring not yet implemented\n");
    return -1;
}

void wlan_dump(void)
{
    printk("wlan: %s (sdmmc%d) %s, rca 0x%04x, firmware %s\n",
           PLATFORM_WIFI_NAME, SDIO_HOST_INDEX,
           W.present ? "present" : "absent", W.rca,
           W.firmware_loaded ? "loaded" : "missing");
}
