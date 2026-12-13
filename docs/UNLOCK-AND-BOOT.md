# Making the USB stick actually boot on a Surface RT / Surface 2

This is the practical, step by step version of
`docs/BOOT-AND-SECUREBOOT.md`.  It is written for the two Tegra tablets this
project supports:

| Tablet | SoC | Platform id | UEFI version Yahallo needs |
|---|---|---|---|
| Surface RT (2012) | Tegra 3 (T30) | `tegra30` | **3.31.500** |
| Surface 2, a.k.a. "Surface RT 2" (2013) | Tegra 4 (T114) | `tegra114` | **4.22.500** |

The short version: the firmware *will* boot from USB on both tablets, but only
images signed by Microsoft until Secure Boot is switched off.  Turning it off is
a solved problem on these Tegra devices - and it is a firmware/key operation,
not a patch to our OS.

---

## What this repository ships, and what it does not

| Step | Who provides it |
|---|---|
| Interactive Bootable USB Creator (GUI + CLI, Simple FAT32 or Raw GPT) | **us** (`tools/usb/srtos_usb_creator.py`, `create-usb.cmd`) |
| A bootable GPT + ESP USB image (`dist/srtos-usb.img`) | **us** (`dist/srtos-usb.img` = `tegra114` Surface 2 default) |
| Flashers for Windows and Linux, with read-back verification | **us** (`tools/usb/flash-*.ps1|sh`) |
| A stick verifier (primary & backup GPT CRCs, ESP, PE loader, platform) | **us** (`tools/usb/verify_stick.py`) |
| A device readiness check (model, UEFI version, Secure Boot, BitLocker) | **us** (`tools/usb/device-check.ps1`) |
| A permanent installer / dual-boot selector on internal ESP | **us** (`tools/usb/install-esp.ps1`) |
| Tegra Jailbreak USB (Golden Keys + Yahallo) | **third-party community tool** - see `windows-rt-devices.gitbook.io`. We do not redistribute Microsoft policy blobs or community exploit binaries. |

---

## Step 1 - build and flash the stick

One command builds everything for **Surface 2 (`tegra114`, default)** and puts the USB creator + image + scripts in `dist/usb/`:

```sh
make usb                                          # Surface 2 / "RT 2" (default)
make usb PLATFORM=tegra30 OUT=dist/tegra30        # Surface RT (Tegra 3)
# -> dist/usb/  = create-usb.cmd + srtos-usb.img + flashers + verifier + this guide
```

Windows equivalent:

```bat
build.cmd -UsbPackage
:: or:
py scripts\build.py all --platform tegra114 --usb-package
```

### Option A (simplest): Bootable USB Creator (`create-usb.cmd`)

Double-click `dist\usb\create-usb.cmd` (or run `py tools\usb\srtos_usb_creator.py`). It provides a simple GUI (and CLI) with two modes:

1. **Simple FAT32 Copy** — copies `\EFI\BOOT\BOOTARM.EFI`, `\SRTOS\KERNEL.ELF`, `\SRTOS\CMDLINE.TXT` and installer files straight onto an existing **FAT32** USB stick (no image wiping required), or optionally formats a removable USB stick with **MBR + FAT32 + Active** via `diskpart` (Windows) and verifies the drive layout.
2. **Raw GPT Flash** — writes `srtos-usb.img` bit-for-bit onto a removable USB drive using `flash-windows.ps1` / `dd`.

### Option B (CLI raw flash)

The folder also contains `srtos-usb.img`, `flash-windows.ps1`, `flash-linux.sh`,
`device-check.ps1`, `install-esp.ps1`, `verify_stick.py`, `SHA256SUMS.txt`,
`README.txt` and this document. Then flash it:

```sh
sudo tools/usb/flash-linux.sh dist/usb/srtos-usb.img
```

```powershell
powershell -ExecutionPolicy Bypass -File dist\usb\flash-windows.ps1
```

Both flashers only offer removable disks, refuse the system disk, dismount the
volumes, write, **read the image back and compare it**, and finally run
`verify_stick.py` (which checks both primary and backup GPT CRCs as well as ARMNT
Thumb-2 PE headers). If `verify_stick.py` says `all checks passed`, the stick is
good and any remaining problem is the tablet's boot policy, not the stick.

---

## Step 2 - check the tablet

Copy `tools/usb/device-check.ps1` to the tablet and run it in an elevated
PowerShell.  It prints the model, the UEFI version, the Secure Boot state, the
Windows RT build and the BitLocker state, and tells you whether this tablet is
supported and whether the stick you inserted is built for it.

Expected before unlocking: `Secure Boot ... ON`.  That is why the stick does
nothing yet when you try the button combination.

---

## Step 3 & 4 - Unlock Secure Boot with Tegra Jailbreak USB (Golden Keys -> Yahallo)

Needs **Windows RT 8.1** on the tablet, with an installation that has **not been
updated past October 2016** (later updates such as KB3185319 block Golden Keys;
on Tegra devices a Bare Metal Recovery image resets the state), plus UEFI
**4.22.500** on Surface 2 or **3.31.500** on Surface RT. Decrypt BitLocker before
starting.

The community **Tegra Jailbreak USB** (`v1.61+`) automates both Golden Keys and
Yahallo in one FAT32 stick (see `windows-rt-devices.gitbook.io`):

1. Format a USB stick as **FAT32** (not exFAT/NTFS) and extract **Tegra Jailbreak
   USB** to its root.
   * Note: Windows Defender / antivirus on a host PC may flag `Yahallo.efi`; if
     using Defender, exclude the extracted folder rather than downloading from
     unofficial mirrors.
2. Insert the stick into the Surface 2 / Surface RT while booted into Windows RT 8.1.
   * **With a Touch/Type Cover or USB keyboard:** run `scripts\Jailbreak_USB_Menu.cmd`
     as Administrator, install **Golden Keys** (`Test Mode` enabled after reboot).
   * **Without a keyboard / touch screen only:** use the numbered batch scripts in
     the root (`Install Golden Keys`, wait for reboot + *Accept and Install* prompt).
3. On the next boot, **Test Mode** watermark appears at the bottom-right corner
   (Windows RT 8.1); unsigned/test-signed payloads like `Yahallo.efi` can now run.
4. Boot from the Tegra Jailbreak USB stick (**hold Volume-Down, press Power**,
   release Volume-Down at the **Surface logo**).
5. **Yahallo** runs the TrustZone UEFI variable-services exploit, disables Secure
   Boot, and clears the Golden Keys policy cleanly when prompted (or select
   **Uninstall Golden Keys** afterward so Windows RT doesn't stay stuck with old
   policy locks).
6. Verify back in Windows RT: run `msinfo32` (or `device-check.ps1`) -> **Secure Boot
   State** must now read **Off**.

From this point the firmware will happily load our unsigned
`\EFI\BOOT\BOOTARM.EFI`. (If you get `0xc0000428`, Secure Boot is still On.)

---

## Step 5 - boot SurfaceRT_OS

1. Power off, insert the SurfaceRT_OS stick from Step 1.
2. Hold **Volume-Down**, press **Power**, release Volume-Down at the **Surface
   logo** (same combination for Surface RT and Surface 2).
3. The firmware boot menu appears; pick the USB device.
4. You should see the loader banner, then the kernel, then the shell on the
   panel and on UART-A at 115200 8N1.

If the firmware shows *"Windows cannot verify the digital signature for this
file"* (0xc0000428), Secure Boot is still on - go back to Step 4.
If it shows nothing at all, try the other USB port, and re-check the stick with
`python3 tools/usb/verify_stick.py <device>`.

---

## Step 6 (optional) - install to the internal eMMC

From the tablet's serial shell, with the stick still inserted:

```
srtos> blk
srtos> install /install/srtos-disk.img 1
```

The install writes the GPT + ESP + data partition to `mmcblk0` and verifies it.
Windows RT is gone after this - see `docs/INSTALL.md` for the recovery notes.

## Step 6b (optional) - keep Windows and dual boot from the internal ESP

Once Secure Boot is off, the tablet can start SRTOS from its own storage and keep
Windows RT intact.  The script refuses to run while BitLocker is on and is fully
reversible:

```powershell
:: preferred: keep Windows' boot manager, add a firmware boot entry
powershell -ExecutionPolicy Bypass -File tools\usb\install-esp.ps1 -Source D:\

:: only if the firmware ignores the extra entry: take over bootmgfw.efi
tools\usb\install-esp.ps1 -Source D:\ -ReplaceBootmgr

:: undo everything
powershell -ExecutionPolicy Bypass -File tools\usb\install-esp.ps1 -Restore
```

How the choice works:

* the default mode copies the loader to `\EFI\SRTOS\BOOTARM.EFI` and the
  kernel to `\SRTOS`, then registers a firmware entry with `bcdedit /copy`,
  `/set path` and `{fwbootmgr} displayorder`.  Windows keeps its own entry, so
  the firmware boot menu lists both;
* with `-ReplaceBootmgr` our loader takes the place the firmware always tries
  (`\EFI\Microsoft\Boot\bootmgfw.efi`).  The original is preserved as
  `bootmgfw-windows.efi`, and the loader reads the 16 byte selector
  `\SRTOS\DEFAULT`: `srtos` boots the kernel, `windows` chainloads the
  preserved Windows boot manager.  Flip it from the tablet's own shell:

  ```
  srtos> boot
  next boot: srtos   (usage: boot srtos|windows)
  srtos> boot windows
  boot: next boot -> windows (reboot to apply)
  ```

---

## Why this works (and what it costs)

* The Surface RT and Surface 2 are **end of life**; Microsoft and NVIDIA both
  declined to fix the Tegra TrustZone issue (2020), which is why this path
exists at all.
* Turning Secure Boot off weakens the device's boot integrity permanently: any
  code on a stick or on the ESP will run.  That is exactly what a hobby OS
  needs, and exactly what you should not do to a device holding data you care
  about.  Decrypt BitLocker and back up first.
* Some antivirus products flag the Yahallo binary (it is an exploit).  Download
  it from the project's own releases, never from a mirror.
* We do not ship any of those files.  Everything in this repository is ours and
  MIT licensed; the unlock tools are third party and under their own licences.

## Sources

* Tegra Jailbreak USB (all-in-one Golden Keys + Yahallo):
  <https://windows-rt-devices.gitbook.io/windows/tools/tegra-jailbreak-usb>
* Boot button combinations: <https://windows-rt-devices.gitbook.io/windows/miscellaneous/boot-from-usb>
* Golden Keys / Longhorn: <https://windows-rt-devices.gitbook.io/windows/jailbreaks/golden-keys-longhorn>
* Yahallo: <https://windows-rt-devices.gitbook.io/windows/jailbreaks/yahallo>
* Bare Metal Recovery (if the tablet was updated past October 2016):
  <https://windows-rt-devices.gitbook.io/windows/miscellaneous/bare-metal-recovery>
* Our own take on the firmware and the signing chain: `docs/BOOT-AND-SECUREBOOT.md`
