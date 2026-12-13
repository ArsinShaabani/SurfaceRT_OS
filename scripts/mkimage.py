#!/usr/bin/env python3
"""Build bootable SurfaceRT_OS images - no external tools required.

Produces, in --out:

  BOOTARM.EFI        the UEFI loader (ARMNT Thumb-2 PE)
  esp.img            FAT32 EFI system partition (40 MiB by default)
  srtos-disk.img     GPT disk image for the internal eMMC (1 MiB aligned)
  srtos-usb.img      GPT USB image: ESP + INSTALL partition with disk image
  MANIFEST.txt       sizes and SHA-256 of every artefact
"""

import argparse
import hashlib
import os
import shutil
import sys
import time
from pathlib import Path

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))

import fat32
import gpt
from platforms import PLATFORMS, DEFAULT_PLATFORM

MIB = 1024 * 1024
SECTOR = 512
ESP_START_LBA = 2048      # 1 MiB alignment
BACKUP_GPT_SECTORS = 33   # 32 entry sectors + 1 backup header sector
ROOT = Path(__file__).resolve().parent.parent

BOOT_CFG = """# SurfaceRT_OS boot configuration - read by BOOTARM.EFI
#
# kernel      name of the kernel ELF inside \\SRTOS on this partition
# kernel_base preferred physical load address (the loader relocates anyway)
# cmdline     passed to the kernel as one string
# timeout     seconds to wait for boot-menu key press (0 = fast boot)

kernel=KERNEL.ELF
kernel_base=0x82000000
cmdline=console=fb,uart loglevel=info
timeout=0
"""


def boot_cfg(platform):
    soc = PLATFORMS[platform]
    return (BOOT_CFG +
            "#\n# built for: %s\n# %s, %s\n# timer: %s, panel %s\n"
            "platform=%s\n" % (soc["board"], soc["soc"], soc["cpu"],
                                 soc["timer"], soc["panel"], platform))


README_INSTALL = """SurfaceRT_OS installation media
================================

1. Boot the tablet from this stick (hold Volume-Down while powering on,
   release at the Surface logo).

2. Open the shell (or press Vol-Up/Vol-Down for the on-screen Control Center)
   and run:

     install /install/srtos-disk.img 1

   The '1' is the explicit confirmation to write the internal eMMC.

3. Power cycle. The tablet now boots SurfaceRT_OS from internal storage.
"""


def sha256_file(path):
    h = hashlib.sha256()
    with open(path, "rb") as f:
        for chunk in iter(lambda: f.read(1 << 20), b""):
            h.update(chunk)
    return h.hexdigest()


def mount_into(image, start_lba, partition_image):
    off = start_lba * SECTOR
    end = off + len(partition_image)
    if end > len(image):
        raise ValueError("partition (%d bytes) exceeds image bounds" % len(partition_image))
    image[off:end] = partition_image


def build_esp(build_dir, size, loader, kernel, modules, platform=DEFAULT_PLATFORM,
              firmware_dir=None, wifi_ssid="", wifi_pass=""):
    fs = fat32.Fat32Builder(size, cluster_bytes=512, label="SRTOSESP")
    fs.mkdir("/EFI/BOOT")
    fs.add_file("/EFI/BOOT/BOOTARM.EFI", loader)
    fs.mkdir("/EFI/MICROSOFT/BOOT")
    fs.add_file("/EFI/MICROSOFT/BOOT/BOOTMGFW.EFI", loader)
    fs.mkdir("/SRTOS")
    fs.add_file("/SRTOS/KERNEL.ELF", kernel)
    fs.add_file("/SRTOS/BOOT.CFG", boot_cfg(platform).encode())
    soc = PLATFORMS[platform]
    fs.add_file("/SRTOS/PLATFORM",
                ("%s\n%s\n%s\n%s\n" %
                 (platform, soc["board"], soc["soc"], soc["cpu"])).encode())
    fs.add_file("/SRTOS/DEFAULT", b"srtos".ljust(16, b"\x00"))
    fs.add_file("/SRTOS/VERSION", ("SurfaceRT_OS 1.2.0 (Tegra Wi-Fi + Sink)\n"
                                   "built %s\n" % time.strftime("%Y-%m-%d %H:%M:%S")
                                   ).encode())

    fw_dir = Path(firmware_dir) if firmware_dir else (ROOT / ".firmware")
    ssid = wifi_ssid.strip()
    pw = wifi_pass
    if not ssid and (fw_dir / "wifi.cfg").exists():
        for line in (fw_dir / "wifi.cfg").read_text(encoding="utf-8", errors="ignore").splitlines():
            if line.startswith("ssid="):
                ssid = line[5:].strip()
            elif line.startswith("pass="):
                pw = line[5:].strip()
    if ssid:
        fs.add_file("/SRTOS/WIFI.CFG", ("ssid=%s\npass=%s\n" % (ssid, pw)).encode("utf-8"))

    fw_files = []
    if fw_dir.is_dir():
        for fname in ("sd8897.bin", "88w8797.bin"):
            p = fw_dir / fname
            if p.is_file() and p.stat().st_size >= 1024:
                fw_files.append((fname.upper(), p.read_bytes()))
    if fw_files:
        fs.mkdir("/FIRMWARE")
        for fat_name, blob in fw_files:
            fs.add_file("/FIRMWARE/%s" % fat_name, blob)
            print("mkimage: bundled Wi-Fi firmware /FIRMWARE/%s (%d KiB)" % (
                fat_name, len(blob) // 1024))

    fs.mkdir("/SERVICES")
    for name, data in modules.items():
        fs.add_file("/SERVICES/%s" % name, data)
    return fs.build()


def build_disk(esp, data_size):
    esp_sectors = len(esp) // SECTOR
    data_sectors = data_size // SECTOR
    data_start = ESP_START_LBA + esp_sectors
    total_sectors = data_start + data_sectors + BACKUP_GPT_SECTORS
    image = bytearray(total_sectors * SECTOR)
    gpt.build(image, [
        dict(start=ESP_START_LBA, sectors=esp_sectors, type=gpt.TYPE_ESP,
             name="EFI System Partition"),
        dict(start=data_start, sectors=data_sectors,
             type=gpt.TYPE_LINUX_DATA, name="SRTOS-DATA"),
    ])
    mount_into(image, ESP_START_LBA, esp)
    gpt.verify_gpt(image)
    return bytes(image)


def emit_usb_package(out_dir, platform, image_path):
    """Copy the flashing/creator/verification tooling next to the image."""
    pkg = Path(out_dir) / "usb"
    pkg.mkdir(parents=True, exist_ok=True)
    shutil.copy2(image_path, pkg / "srtos-usb.img")
    for name in ("flash-windows.ps1", "flash-linux.sh", "device-check.ps1",
                 "install-esp.ps1", "install-dualboot.cmd",
                 "restore-windows-boot.cmd", "verify_stick.py",
                 "srtos_usb_creator.py"):
        shutil.copy2(ROOT / "tools" / "usb" / name, pkg / name)
    if (ROOT / "tools" / "fetch_wifi_firmware.py").exists():
        shutil.copy2(ROOT / "tools" / "fetch_wifi_firmware.py",
                     pkg / "fetch_wifi_firmware.py")
    shutil.copy2(ROOT / "create-usb.cmd", pkg / "create-usb.cmd")
    (pkg / "scripts").mkdir(exist_ok=True)
    for name in ("fat32.py", "gpt.py", "platforms.py"):
        shutil.copy2(ROOT / "scripts" / name, pkg / "scripts" / name)
    shutil.copy2(ROOT / "docs" / "UNLOCK-AND-BOOT.md", pkg / "UNLOCK-AND-BOOT.md")

    soc = PLATFORMS[platform]
    readme = """SurfaceRT_OS USB package
========================

Board   : %(board)s
SoC     : %(soc)s (%(cpu)s)
Platform: %(platform)s
Image   : srtos-usb.img (%(size)d MiB, SHA-256 in SHA256SUMS.txt)

EASIEST WAY (Windows):
   Double-click create-usb.cmd  (or run: py srtos_usb_creator.py)

BOOT ON SURFACE 2 / SURFACE RT:
   Power OFF -> hold Volume-Down -> press Power -> release at Surface logo.
   (If Secure Boot blocks booting with 0xc0000428, see UNLOCK-AND-BOOT.md)

COMMAND LINE:
   Windows (elevated PowerShell):
       powershell -ExecutionPolicy Bypass -File flash-windows.ps1

   Linux / macOS:
       sudo ./flash-linux.sh srtos-usb.img

Verify at any time:
   python3 verify_stick.py <image or drive or device>
""" % dict(board=soc["board"], soc=soc["soc"], cpu=soc["cpu"],
           platform=platform, size=os.path.getsize(image_path) // MIB)
    (pkg / "README.txt").write_text(readme)

    digest = hashlib.sha256((pkg / "srtos-usb.img").read_bytes()).hexdigest()
    (pkg / "SHA256SUMS.txt").write_text(
        "%s  srtos-usb.img\n" % digest)
    return pkg


def main(argv=None):
    ap = argparse.ArgumentParser(description="build SurfaceRT_OS images")
    ap.add_argument("--build-dir", default="build")
    ap.add_argument("--out", default="dist")
    ap.add_argument("--esp-size", type=int, default=40 * MIB)
    ap.add_argument("--data-size", type=int, default=96 * MIB)
    ap.add_argument("--install-size", type=int, default=224 * MIB)
    ap.add_argument("--usb-package", action="store_true",
                    help="also emit a complete usb/ folder with flashers,"
                         " USB creator GUI, verifier, device check, and guide")
    ap.add_argument("--platform", default=DEFAULT_PLATFORM,
                    choices=sorted(PLATFORMS),
                    help="board this image is built for")
    ap.add_argument("--firmware-dir", default=str(ROOT / ".firmware"),
                    help="optional folder holding sd8897.bin / 88w8797.bin")
    ap.add_argument("--wifi-ssid", default="", help="default Wi-Fi SSID to save in /SRTOS/WIFI.CFG")
    ap.add_argument("--wifi-pass", default="", help="default Wi-Fi passphrase for /SRTOS/WIFI.CFG")
    args = ap.parse_args(argv)

    loader_path = os.path.join(args.build_dir, "boot", "BOOTARM.EFI")
    kernel_path = os.path.join(args.build_dir, "kernel", "KERNEL.ELF")
    if not os.path.exists(loader_path) or not os.path.exists(kernel_path):
        print("mkimage: build output missing; run make first", file=sys.stderr)
        return 1

    with open(loader_path, "rb") as f:
        loader = f.read()
    with open(kernel_path, "rb") as f:
        kernel = f.read()

    token = ("SRTOS-PLATFORM:%s" % args.platform).encode()
    if token not in kernel:
        print("mkimage: KERNEL.ELF was not built for %s.\n"
              "         rebuild it first:  py scripts/build.py kernel --platform %s"
              % (args.platform, args.platform), file=sys.stderr)
        return 1

    modules = {}
    svc_dir = os.path.join(args.build_dir, "services")
    if os.path.isdir(svc_dir):
        for name in sorted(os.listdir(svc_dir)):
            if name.upper().endswith(".SVC"):
                with open(os.path.join(svc_dir, name), "rb") as f:
                    modules[name.upper()] = f.read()

    os.makedirs(args.out, exist_ok=True)

    soc = PLATFORMS[args.platform]
    print("mkimage: %s (%s)" % (soc["board"], soc["soc"]))
    print("mkimage: ESP %d MiB" % (args.esp_size // MIB))
    esp = build_esp(args.build_dir, args.esp_size, loader, kernel, modules,
                    args.platform, firmware_dir=args.firmware_dir,
                    wifi_ssid=args.wifi_ssid, wifi_pass=args.wifi_pass)
    if len(esp) != args.esp_size:
        print("mkimage: ESP size mismatch", file=sys.stderr)
        return 1

    disk = build_disk(esp, args.data_size)
    print("mkimage: install disk image %d MiB" % (len(disk) // MIB))

    esp_sectors = len(esp) // SECTOR
    install_sectors = args.install_size // SECTOR
    install_start = ESP_START_LBA + esp_sectors
    usb_total_sectors = install_start + install_sectors + BACKUP_GPT_SECTORS
    usb = bytearray(usb_total_sectors * SECTOR)

    install_fs = fat32.Fat32Builder(install_sectors * SECTOR, cluster_bytes=512,
                                    label="SRTOSINST")
    install_fs.add_file("/SRTOS-DISK.IMG", disk)
    install_fs.add_file("/README.TXT", README_INSTALL.encode())
    install_img = install_fs.build()

    gpt.build(usb, [
        dict(start=ESP_START_LBA, sectors=esp_sectors, type=gpt.TYPE_ESP,
             name="EFI System Partition"),
        dict(start=install_start, sectors=install_sectors,
             type=gpt.TYPE_LINUX_DATA, name="SRTOS-INSTALL"),
    ])
    mount_into(usb, ESP_START_LBA, esp)
    mount_into(usb, install_start, install_img)
    gpt.verify_gpt(usb)
    print("mkimage: USB image %d MiB" % (len(usb) // MIB))

    outputs = {
        "BOOTARM.EFI": loader,
        "esp.img": esp,
        "srtos-disk.img": disk,
        "srtos-usb.img": bytes(usb),
    }
    manifest = ["SurfaceRT_OS image manifest", "built: %s" % time.ctime(),
                "platform: %s - %s (%s)" % (args.platform, soc["board"],
                                           soc["soc"]), ""]
    for name, data in outputs.items():
        path = os.path.join(args.out, name)
        with open(path, "wb") as f:
            f.write(data)
        digest = hashlib.sha256(data).hexdigest()
        manifest.append("%-18s %10d bytes  sha256 %s" % (name, len(data), digest))
        print("  %-18s %10d bytes" % (name, len(data)))

    if args.usb_package:
        pkg = emit_usb_package(args.out, args.platform,
                               os.path.join(args.out, "srtos-usb.img"))
        print("mkimage: USB package: %s" % pkg)

    parts = gpt.read(usb)
    manifest.append("")
    manifest.append("USB layout:")
    for p in parts:
        manifest.append("  %d: %-20s start LBA %-8d %d sectors" %
                        (p["index"], p["name"], p["start"], p["sectors"]))
    with open(os.path.join(args.out, "MANIFEST.txt"), "w") as f:
        f.write("\n".join(manifest) + "\n")

    print("\nmkimage: done. write the stick with:")
    print("  create-usb.cmd   (Windows GUI)   or   dd if=%s/srtos-usb.img of=/dev/sdX bs=4M"
          % args.out)
    return 0


if __name__ == "__main__":
    sys.exit(main())
