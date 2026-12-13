# Driver status

"Implemented" means the register programming and the kernel integration are
written and compile; "validated" means it has been run on a real Surface RT and
survived.  Be honest with yourself about the difference before flashing a device.

| Driver | File | State | Notes |
|---|---|---|---|
| UART-A console + RX interrupt | `drivers/serial/uart_tegra.c` | implemented | CAR clock guard, 115200 8N1 (or firmware baud preserved), MCR=0x03 (DTR\|RTS), 256 byte RX ring |
| GPIO | `drivers/gpio/gpio_tegra.c` | implemented | 256 pins (8 banks), atomic masked CNF/OE/OUT writes (`+0x80/+0x90/+0xA0`), HW button polling |
| Pin mux & board map | `platform/tegra114/tegra114.h`, `platform/tegra30/tegra30.h` | partial | Surface 2 DTS board wiring + Surface RT wiring; full pinmux table not yet driven |
| I2C (polled master) | `drivers/i2c/i2c_tegra.c` | implemented | exact 5-controller aperture table + `I2C_CONFIG_LOAD` + `i2c_scan()` |
| PMIC (Palmas + TPS65090 / MAX77663) | `drivers/pmic/max77663.c` | implemented | `tegra114`: TI TPS65913 Palmas (`0x58`) + TPS65090 (`0x48`) on I2C-4; `tegra30`: MAX77663 (`0x3C`); power off, reboot, RTC |
| SDHCI host (eMMC/microSD) | `drivers/block/sdmmc_tegra.c` | implemented | 8/16/32-bit MMIO, `tegra114`: eMMC `SDMMC4`, microSD `SDMMC3`, `safemode` read-only guard |
| SDIO transport | `drivers/block/sdmmc_tegra.c` | implemented | `tegra114`: `SDMMC1` (`tegra30`: `SDMMC2`), CMD52 (`sdio_readb`/`writeb`) + byte/block CMD53 |
| Display controller + Backlight | `drivers/video/dc_tegra.c`, `drivers/video/fb.c` | implemented | Non-destructive `simplefb` firmware FB handover (1920x1080 / 1366x768), PWM0 + backlight GPIO control |
| EHCI host + HID + USB Net | `drivers/usb/ehci_tegra.c`, `drivers/net/usb_net.c` | implemented | Tegra USB `CAP (+0x100)` / `OP` + `USBMODE=3`, bulk/ctrl DMA, HID keyboard, RNDIS/CDC-ECM (`usb0`); note Surface 2 also has Tegra XUSB (`ACPI\NVDA0214`) |
| Marvell 88W8797 / 88W8897 Wi-Fi | `drivers/net/wlan_88w8797.c` | implemented (`mwifiex`) | Auto-detects `02DF:9129` (`88W8797`, verified in Surface 2 `mrvlsd8797.inf`) vs `02DF:912D` via SDIO CIS, uploads `88w8797.bin`/`sd8897.bin`, HostCmd + `wlan0` |
| Thermal / fuse / RTC | `drivers/misc/tegra_misc.c` | partial | `HIDREV` T30/T114 ID, Tegra SoC RTC, NCT1008 (`0x4C` on I2C-2) on `tegra114` |
| Input core | `drivers/input/input.c` | implemented | queue, USB HID translator, GPIO button injection, shell/UI menu routing |

## SoC specific pieces (Tegra 3 vs Tegra 4)

Most drivers are family-wide.  These four are not, and are selected by the
platform headers:

| Piece | Tegra 3 (T30) | Tegra 4 (T114) |
|---|---|---|
| Counter / uptime | `arch/arm/timer_a9.c` (A9 global timer) | `arch/arm/timer_generic.c` (`CNTPCT`) |
| Scheduler tick | A9 private timer, PPI 29 | `CNTP_TVAL`, PPI 30 |
| L2 cache | PL310 programming in `cache.c` | no-op (cluster L2) |
| Exception level at boot | SVC | SVC or HYP; `start.S` drops EL2 -> EL1 |

The EL2 drop clears `HCR.VM/IMO/FMO/AMO` and sets `CNTHCTL.EL1PCTEN|EL1PCEN`.
If a Surface 2 boots and immediately faults on the first timer access, that is
the code to look at (and the firmware probably needs the timer PPI routed to
non-secure, see the GIC section).

## What "not yet validated" means in practice

Three things are most likely to need adjustment on a real device, in this order:

1. **SDHCI vendor clocks.** Tegra 3 needs its vendor clock control
   (`0x100`) programmed for high speed modes. The driver runs at 25 MHz after
   identification, which works for the boot partitions but not at full eMMC
   speed. Add `SDHCI_VENDOR_CLOCK_CTRL` programming once measured.
2. **Panel / DC hand-off.** The driver keeps the firmware's timing and only
   reprograms the window, which is the least invasive option. If the panel goes
   blank, revert to the firmware framebuffer (`dc_init()` returning -1 keeps it).
3. **EHCI reset timing.** The port reset delays (50 ms + 20 ms) are the USB 2.0
   maxima; some hubs need the port status polled rather than delayed.

Each of these is a small, localised change - which is why the drivers are split
by block and the register map is centralised.

## Adding a driver

1. Add the register block to `kernel/platform/tegra30/tegra30.h`.
2. Write the driver under `kernel/drivers/<class>/` with an `xxx_init()` entry.
3. Call it from `platform_init()` in the right order.
4. Register the device with the subsystem (`block_register`, `net_register_device`,
   `driver_register`, ...).

No build changes are needed: `scripts/build.py` globs `kernel/drivers/*/*.c`.
That is also why the tree builds identically on Windows and Linux - there is
no per-file list to keep in sync.
