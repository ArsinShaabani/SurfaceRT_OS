#!/usr/bin/env python3
"""SurfaceRT_OS Bootable USB Creator (GUI + CLI).

Creates a bootable USB stick for Microsoft Surface 2 (Tegra 4, default) or
Surface RT (Tegra 3) in two safe modes:

  1. Simple FAT32 Bootable USB (Recommended, no Rufus needed):
     Stages EFI/BOOT/BOOTARM.EFI, EFI/Microsoft/Boot/bootmgfw.efi, SRTOS/*,
     SERVICES/*, INSTALL/SRTOS-DISK.IMG, and device-check.ps1 onto a FAT32 USB
     drive (optionally formatting it MBR + FAT32 + Active as documented on
     windows-rt-devices.gitbook.io), then verifies SHA-256 + verify_stick.py.

  2. Raw GPT Image Flash (dist/srtos-usb.img):
     Invokes flash-windows.ps1 (elevated) or flash-linux.sh, writing the
     complete GPT disk image with byte-for-byte readback verification.

Also includes a step-by-step Surface 2 Unlock & Boot checklist matching
https://windows-rt-devices.gitbook.io/windows/tools/tegra-jailbreak-usb.
"""

import argparse
import hashlib
import json
import os
import shutil
import struct
import subprocess
import sys
from pathlib import Path

HERE = Path(__file__).resolve().parent
ROOT = HERE.parent.parent if (HERE.parent.parent / "scripts").is_dir() else HERE

for cand in (ROOT / "scripts", HERE / "scripts", HERE):
    if cand.is_dir():
        sys.path.insert(0, str(cand))

from platforms import PLATFORMS, DEFAULT_PLATFORM  # noqa: E402
import fat32  # noqa: E402
import gpt    # noqa: E402
import verify_stick  # noqa: E402


UNLOCK_GUIDE = """SURFACE 2 (TEGRA 4) UNLOCK & BOOT CHECKLIST
Source: windows-rt-devices.gitbook.io/windows/tools/tegra-jailbreak-usb

PREREQUISITES (verify on the tablet first using device-check.ps1):
  1. Model: Surface 2 ("Surface RT 2", Tegra 4) - or Surface RT (Tegra 3).
  2. UEFI Version: 4.22.500 (Surface 2) or 3.31.500 (Surface RT).
  3. Windows RT 8.1 NOT updated past October 2016 ("Jailbreak Killing"
     updates block Golden Keys; if updated past Oct 2016, use Bare Metal
     Recovery or cleared eMMC first).
  4. BitLocker on C: suspended/decrypted before touching internal ESP.

STEP A - DISABLE SECURE BOOT (Tegra Jailbreak USB v1.61+):
  * Note: Antivirus often flags Yahallo.efi as a false positive.
  1. Format an 8MB+ USB drive as MBR / FAT32 / Active.
  2. Extract Tegra_Jailbreak_USB.zip to the USB root.
  3. Boot from USB: Power OFF -> hold Volume-Down -> press Power ->
     release Volume-Down when the Surface logo appears.
  4. Run in order (external USB keyboard recommended):
       (a) "Install Golden Keys" -> "Accept and Install" -> auto-reboots
       (b) Boot USB again -> "Install Yahallo" -> power off when prompted
       (c) Boot USB again -> "Uninstall Golden Keys" -> auto-reboots
     (Without a keyboard, configure Jailbreak_USB_Menu.cmd in Windows RT 8.1
      and confirm with Volume keys + capacitive Windows button.)

STEP B - BOOT SURFACERT_OS FROM USB:
  1. Use Mode 1 ("Simple FAT32 Bootable USB") or Mode 2 ("Raw GPT Flash")
     in the Create USB tab of this tool.
  2. Insert the SurfaceRT_OS USB stick into the Surface 2 USB port.
  3. Power OFF completely. Hold Volume-Down, press Power, release Volume-Down
     at the Surface logo.
  4. Use Volume-Up / Volume-Down / Windows button on the tablet to navigate
     the on-screen Control Center, or connect USB keyboard / UART!
"""


def sha256_bytes(data):
    return hashlib.sha256(data).hexdigest()


def sha256_file(path):
    h = hashlib.sha256()
    with open(path, "rb") as f:
        for chunk in iter(lambda: f.read(1 << 20), b""):
            h.update(chunk)
    return h.hexdigest()


def _extract_partitions_from_usb_img(usb_img_path):
    """Read raw ESP partition bytes (and optional SRTOS-DISK.IMG) from srtos-usb.img."""
    with open(usb_img_path, "rb") as f:
        f.seek(512)
        hdr = f.read(512)
        if hdr[:8] != b"EFI PART":
            return None, None
        entries_lba = struct.unpack_from("<Q", hdr, 72)[0]
        count = struct.unpack_from("<I", hdr, 80)[0]
        esize = struct.unpack_from("<I", hdr, 84)[0]
        f.seek(entries_lba * 512)
        table = f.read(count * esize)
        parts = []
        for i in range(count):
            e = table[i * esize:(i + 1) * esize]
            if e[:16] == bytes(16):
                continue
            start = struct.unpack_from("<Q", e, 32)[0]
            end = struct.unpack_from("<Q", e, 40)[0]
            parts.append((e[:16], start, end - start + 1))

        esp_guid = gpt.guid_bytes(gpt.TYPE_ESP)
        esp_bytes = None
        disk_bytes = None
        for ptype, start, sectors in parts:
            if ptype == esp_guid and esp_bytes is None:
                f.seek(start * 512)
                esp_bytes = f.read(sectors * 512)
            elif ptype != esp_guid and disk_bytes is None:
                f.seek(start * 512)
                inst_raw = f.read(sectors * 512)
                try:
                    inst_fs = fat32.Fat32Reader(inst_raw)
                    disk_bytes = inst_fs.read("/SRTOS-DISK.IMG")
                except Exception:  # noqa: BLE001
                    disk_bytes = None
        return esp_bytes, disk_bytes


def find_artefacts(platform):
    """Locate BOOTARM.EFI, esp.img, srtos-disk.img, srtos-usb.img."""
    candidates = [
        ROOT / "dist" / platform,
        ROOT / "dist",
        HERE,
    ]
    for d in candidates:
        esp = d / "esp.img"
        usb = d / "srtos-usb.img"
        disk = d / "srtos-disk.img"
        efi = d / "BOOTARM.EFI"
        if esp.exists():
            # Make sure this dist/ matches the requested platform when possible
            try:
                rd = fat32.Fat32Reader(esp.read_bytes())
                plat_txt = rd.read("/SRTOS/PLATFORM").decode(errors="ignore").splitlines()[0].strip()
                if plat_txt != platform and d != (ROOT / "dist" / platform):
                    continue
            except Exception:  # noqa: BLE001
                pass
            return dict(dir=d, esp=esp, usb=usb if usb.exists() else None,
                        disk=disk if disk.exists() else None,
                        efi=efi if efi.exists() else None)
        if usb.exists():
            esp_bytes, _disk_bytes = _extract_partitions_from_usb_img(usb)
            if esp_bytes:
                try:
                    rd = fat32.Fat32Reader(esp_bytes)
                    plat_txt = rd.read("/SRTOS/PLATFORM").decode(errors="ignore").splitlines()[0].strip()
                    if plat_txt != platform and d != HERE:
                        continue
                except Exception:  # noqa: BLE001
                    pass
                return dict(dir=d, esp=None, usb=usb,
                            disk=disk if disk.exists() else None,
                            efi=efi if efi.exists() else None)
    return None


def _stage_wifi_and_cfg(dest, ssid="", pw=""):
    """Copy cached Marvell Wi-Fi firmware into /FIRMWARE and optional /SRTOS/WIFI.CFG."""
    added = []
    fw_candidates = [ROOT / ".firmware", HERE / ".firmware", HERE / "firmware"]
    for fdir in fw_candidates:
        if not fdir.is_dir():
            continue
        for fname in ("sd8897.bin", "88w8797.bin"):
            src = fdir / fname
            if src.is_file() and src.stat().st_size >= 1024:
                out_dir = dest / "FIRMWARE"
                out_dir.mkdir(exist_ok=True)
                out_f = out_dir / fname.upper()
                if not out_f.exists() or out_f.stat().st_size != src.stat().st_size:
                    shutil.copy2(src, out_f)
                added.append("FIRMWARE/" + fname.upper())
        break
    if ssid and ssid.strip():
        sdir = dest / "SRTOS"
        sdir.mkdir(exist_ok=True)
        (sdir / "WIFI.CFG").write_text("ssid=%s\npass=%s\n" % (ssid.strip(), pw),
                                       encoding="utf-8")
        added.append("SRTOS/WIFI.CFG")
    return added


def extract_esp_to_dir(esp_path, dest_dir, disk_img_path=None, usb_img_path=None,
                       wifi_ssid="", wifi_pass=""):
    """Extract all files from esp.img (or srtos-usb.img) into dest_dir and verify SHA-256."""
    dest = Path(dest_dir)
    dest.mkdir(parents=True, exist_ok=True)
    embedded_disk = None
    if esp_path and Path(esp_path).exists():
        esp_bytes = Path(esp_path).read_bytes()
    elif usb_img_path and Path(usb_img_path).exists():
        esp_bytes, embedded_disk = _extract_partitions_from_usb_img(usb_img_path)
        if not esp_bytes:
            raise RuntimeError("No ESP partition found inside %s" % usb_img_path)
    else:
        raise RuntimeError("Neither esp.img nor srtos-usb.img was found")
    rd = fat32.Fat32Reader(esp_bytes)

    copied = []

    def walk_copy(fat_dir):
        for name, is_dir, _size in rd.listdir(fat_dir):
            fat_path = (fat_dir.rstrip("/") + "/" + name) if fat_dir != "/" else ("/" + name)
            rel = fat_path.strip("/").split("/")
            target = dest.joinpath(*rel)
            if is_dir:
                target.mkdir(parents=True, exist_ok=True)
                walk_copy(fat_path)
            else:
                data = rd.read(fat_path)
                target.parent.mkdir(parents=True, exist_ok=True)
                target.write_bytes(data)
                if sha256_file(target) != sha256_bytes(data):
                    raise RuntimeError("SHA-256 verification failed for %s" % target)
                copied.append(str(target.relative_to(dest)))

    walk_copy("/")

    if disk_img_path and Path(disk_img_path).exists():
        inst_dir = dest / "INSTALL"
        inst_dir.mkdir(exist_ok=True)
        out_disk = inst_dir / "SRTOS-DISK.IMG"
        shutil.copy2(disk_img_path, out_disk)
        copied.append("INSTALL/SRTOS-DISK.IMG")
    elif embedded_disk:
        inst_dir = dest / "INSTALL"
        inst_dir.mkdir(exist_ok=True)
        out_disk = inst_dir / "SRTOS-DISK.IMG"
        out_disk.write_bytes(embedded_disk)
        copied.append("INSTALL/SRTOS-DISK.IMG")

    for helper in ("device-check.ps1", "install-esp.ps1",
                   "install-dualboot.cmd", "restore-windows-boot.cmd"):
        src = HERE / helper
        if src.exists():
            shutil.copy2(src, dest / helper)
            copied.append(helper)

    copied.extend(_stage_wifi_and_cfg(dest, wifi_ssid, wifi_pass))
    return copied


def list_windows_usb_volumes():
    """Return removable USB volumes on Windows via PowerShell Get-Disk/Get-Partition."""
    if os.name != "nt":
        return []
    ps = (
        "Get-Disk | Where-Object { -not $_.IsSystem -and -not $_.IsBoot -and "
        "($_.BusType -eq 'USB' -or $_.BusType -eq 'SD') } | ForEach-Object { "
        "$d = $_; "
        "$vols = @(Get-Partition -DiskNumber $d.Number -ErrorAction SilentlyContinue | "
        "Get-Volume -ErrorAction SilentlyContinue | Where-Object { $_.DriveLetter }); "
        "$letters = ($vols | ForEach-Object { $_.DriveLetter + ':' }) -join ','; "
        "$fs = ($vols | ForEach-Object { $_.FileSystem }) -join ','; "
        "[PSCustomObject]@{ Number=$d.Number; Name=$d.FriendlyName; "
        "SizeMB=[math]::Round($d.Size/1MB); Bus=$d.BusType; "
        "Drives=$letters; FS=$fs } } | ConvertTo-Json -Compress"
    )
    proc = subprocess.run(
        ["powershell", "-NoProfile", "-Command", ps],
        capture_output=True, text=True, timeout=15
    )
    if proc.returncode != 0 or not proc.stdout.strip():
        return []
    raw = json.loads(proc.stdout.strip())
    return raw if isinstance(raw, list) else [raw]


def format_usb_fat32_windows(disk_number):
    """Format a removable USB disk as MBR + 512 MiB FAT32 (4K cluster) + Active (elevated)."""
    script = (
        "select disk %d\n"
        "clean\n"
        "convert mbr\n"
        "create partition primary size=512\n"
        "format fs=fat32 unit=4096 quick label=SRTOSUSB\n"
        "assign\n"
        "active\n"
        "exit\n" % int(disk_number)
    )
    tmp = ROOT / "build" / "diskpart_usb.txt"
    tmp.parent.mkdir(parents=True, exist_ok=True)
    tmp.write_text(script, encoding="ascii")
    cmd = (
        "Start-Process diskpart -ArgumentList '/s \"%s\"' -Verb RunAs -Wait"
        % str(tmp).replace('"', '`"')
    )
    subprocess.run(["powershell", "-NoProfile", "-Command", cmd], check=True)


def run_cli(args):
    art = find_artefacts(args.platform)
    if not art:
        print("error: no built images found for %s. Run: py scripts/build.py all --platform %s"
              % (args.platform, args.platform), file=sys.stderr)
        return 1

    if args.stage_dir:
        copied = extract_esp_to_dir(art["esp"], args.stage_dir, art["disk"], art["usb"])
        print("staged %d file(s) into %s" % (len(copied), args.stage_dir))
        return verify_stick.verify_directory(args.stage_dir)

    if args.drive:
        target = args.drive
        if len(target) == 1 and target.isalpha():
            target = target + ":\\"
        elif len(target) == 2 and target[1] == ":":
            target = target + "\\"
        copied = extract_esp_to_dir(art["esp"], target, art["disk"], art["usb"])
        print("wrote %d file(s) to %s" % (len(copied), target))
        return verify_stick.verify_directory(target)

    print("specify --stage-dir <path> or --drive <X:> (or run without --cli for GUI)")
    return 1


def self_check():
    import tempfile
    art = find_artefacts(DEFAULT_PLATFORM)
    if not art:
        print("self-check: build images first (py scripts/build.py all)")
        return 1
    with tempfile.TemporaryDirectory() as tmp:
        copied = extract_esp_to_dir(art["esp"], tmp, art["disk"], art["usb"])
        rc = verify_stick.verify_directory(tmp)
        if rc != 0:
            return rc
        print("self-check OK: %d files staged and verified for %s" %
              (len(copied), DEFAULT_PLATFORM))
    return 0


def run_gui():
    import tkinter as tk
    from tkinter import messagebox, ttk

    win = tk.Tk()
    win.title("SurfaceRT_OS Bootable USB Creator (Surface 2 / Surface RT)")
    win.geometry("780x630")
    win.configure(bg="#0d1420")

    style = ttk.Style()
    style.theme_use("clam")
    style.configure("TNotebook", background="#0d1420", borderwidth=0)
    style.configure("TFrame", background="#0d1420")
    style.configure("TLabel", background="#0d1420", foreground="#e6eef8",
                    font=("Segoe UI", 10))
    style.configure("Header.TLabel", background="#0d1420", foreground="#60e0ff",
                    font=("Segoe UI", 15, "bold"))
    style.configure("TButton", font=("Segoe UI", 10, "bold"), padding=6)

    ttk.Label(win, text="SurfaceRT_OS Bootable USB Creator",
              style="Header.TLabel").pack(anchor="w", padx=16, pady=(12, 2))
    ttk.Label(win, text="Default target: Microsoft Surface 2 (Tegra 4 / tegra114)").pack(
        anchor="w", padx=16, pady=(0, 8))

    nb = ttk.Notebook(win)
    nb.pack(fill="both", expand=True, padx=14, pady=(0, 14))

    tab_usb = ttk.Frame(nb)
    tab_guide = ttk.Frame(nb)
    nb.add(tab_usb, text="  1. Create Bootable USB  ")
    nb.add(tab_guide, text="  2. Surface 2 Unlock & Boot Guide  ")

    plat_var = tk.StringVar(value=DEFAULT_PLATFORM)
    mode_var = tk.StringVar(value="fat32")
    drive_var = tk.StringVar()
    disks_cache = []

    row1 = ttk.Frame(tab_usb)
    row1.pack(fill="x", padx=14, pady=10)
    ttk.Label(row1, text="Target Tablet:").pack(side="left")
    for pid, info in sorted(PLATFORMS.items(), reverse=True):
        ttk.Radiobutton(
            row1, text="%s (%s)" % (info["board"], pid),
            variable=plat_var, value=pid
        ).pack(side="left", padx=12)

    row2 = ttk.Frame(tab_usb)
    row2.pack(fill="x", padx=14, pady=6)
    ttk.Label(row2, text="USB Drive:").pack(side="left")
    drive_box = ttk.Combobox(row2, textvariable=drive_var, width=54, state="readonly")
    drive_box.pack(side="left", padx=8)

    log_box = tk.Text(tab_usb, height=13, bg="#080c14", fg="#b8d4f0",
                      font=("Consolas", 9), relief="flat", padx=8, pady=8)

    def log(msg):
        log_box.insert("end", msg + "\n")
        log_box.see("end")
        win.update_idletasks()

    def refresh_drives():
        disks_cache.clear()
        items = []
        if os.name == "nt":
            try:
                for d in list_windows_usb_volumes():
                    disks_cache.append(d)
                    items.append("Disk %s: %s (%s MiB, %s) [%s]" % (
                        d["Number"], d["Name"], d["SizeMB"],
                        d["FS"] or "unformatted", d["Drives"] or "no drive letter"))
            except Exception as exc:  # noqa: BLE001
                log("Drive scan error: %s" % exc)
        drive_box["values"] = items
        if items:
            drive_box.current(0)
        else:
            drive_var.set("")
            log("No removable USB stick detected. Insert a USB drive and click Refresh.")

    ttk.Button(row2, text="Refresh", command=refresh_drives).pack(side="left")

    row3 = ttk.Frame(tab_usb)
    row3.pack(fill="x", padx=14, pady=8)
    ttk.Label(row3, text="Method:").pack(side="left")
    ttk.Radiobutton(
        row3, text="Simple FAT32 Copy (Recommended - keeps stick usable)",
        variable=mode_var, value="fat32"
    ).pack(side="left", padx=10)
    ttk.Radiobutton(
        row3, text="Raw GPT Flash (Erases entire USB)",
        variable=mode_var, value="raw"
    ).pack(side="left", padx=10)

    ssid_var = tk.StringVar()
    pass_var = tk.StringVar()
    row4 = ttk.Frame(tab_usb)
    row4.pack(fill="x", padx=14, pady=6)
    ttk.Label(row4, text="Wi-Fi SSID (optional):").pack(side="left")
    ttk.Entry(row4, textvariable=ssid_var, width=20).pack(side="left", padx=6)
    ttk.Label(row4, text="Password:").pack(side="left", padx=(6, 0))
    ttk.Entry(row4, textvariable=pass_var, width=20, show="*").pack(side="left", padx=6)

    def do_fetch_fw():
        plat = plat_var.get()
        script = ROOT / "tools" / "fetch_wifi_firmware.py"
        if not script.exists():
            script = HERE / "fetch_wifi_firmware.py"
        if not script.exists():
            log("fetch_wifi_firmware.py not found.")
            return
        log("Downloading official Marvell Wi-Fi firmware for %s (kernel.org)..." % plat)
        rc = subprocess.run([sys.executable, str(script), "--platform", plat],
                            capture_output=True, text=True)
        for line in (rc.stdout + "\n" + rc.stderr).splitlines():
            if line.strip():
                log("  " + line.strip())
        if rc.returncode == 0:
            log("Wi-Fi firmware cached in .firmware/ and will be bundled on USB!")
        else:
            messagebox.showwarning("Download Issue", "Could not fetch firmware automatically.\nCheck internet connection.")

    ttk.Button(row4, text="Download Wi-Fi Firmware", command=do_fetch_fw).pack(side="right")

    def selected_disk():
        idx = drive_box.current()
        if idx < 0 or idx >= len(disks_cache):
            return None
        return disks_cache[idx]

    def do_format():
        d = selected_disk()
        if not d:
            messagebox.showwarning("No USB", "Select a removable USB disk first.")
            return
        if not messagebox.askyesno(
            "Confirm FAT32 Format",
            "Format Disk %s (%s, %s MiB) as MBR FAT32 Active?\nAll data on it will be erased."
            % (d["Number"], d["Name"], d["SizeMB"])
        ):
            return
        try:
            log("Formatting Disk %s as MBR FAT32 Active..." % d["Number"])
            format_usb_fat32_windows(d["Number"])
            refresh_drives()
            log("Format complete.")
        except Exception as exc:  # noqa: BLE001
            log("Format failed: %s" % exc)

    def do_create():
        plat = plat_var.get()
        art = find_artefacts(plat)
        if not art:
            messagebox.showerror(
                "Images Missing",
                "Built images for %s not found.\nRun: build.cmd (or py scripts/build.py all --platform %s)"
                % (plat, plat))
            return
        d = selected_disk()
        if not d:
            messagebox.showwarning("No USB", "Select a removable USB drive first.")
            return

        if mode_var.get() == "fat32":
            drives = [x.strip() for x in (d.get("Drives") or "").split(",") if x.strip()]
            if not drives:
                messagebox.showwarning(
                    "No Drive Letter",
                    "This USB disk has no mounted FAT32 volume.\nClick 'Format FAT32 (MBR)' first.")
                return
            target = drives[0] + "\\"
            log("Writing %s boot files to %s ..." % (plat, target))
            try:
                copied = extract_esp_to_dir(art["esp"], target, art["disk"], art["usb"],
                                            ssid_var.get(), pass_var.get())
                log("Copied & SHA-256 verified %d file(s)." % len(copied))
                rc = verify_stick.verify_directory(target)
                log("verify_stick: %s" % ("ALL CHECKS PASSED" if rc == 0 else "FAILED"))
                if rc == 0:
                    messagebox.showinfo(
                        "USB Ready",
                        "SurfaceRT_OS (%s) bootable USB is ready on %s!\n\n"
                        "To boot Surface 2: Power off -> Hold Volume-Down -> Press Power -> Release at Surface logo."
                        % (plat, target))
            except Exception as exc:  # noqa: BLE001
                log("ERROR: %s" % exc)
        else:
            if not art["usb"]:
                messagebox.showerror("Missing srtos-usb.img", "srtos-usb.img not found.")
                return
            flash_ps = HERE / "flash-windows.ps1"
            cmd = ("Start-Process powershell -Verb RunAs -Wait -ArgumentList "
                   "'-ExecutionPolicy Bypass -File \"%s\" -Image \"%s\" -DiskNumber %s'"
                   % (flash_ps, art["usb"], d["Number"]))
            log("Launching elevated flash-windows.ps1 for Disk %s..." % d["Number"])
            subprocess.run(["powershell", "-NoProfile", "-Command", cmd])
            log("Flash process finished.")

    btns = ttk.Frame(tab_usb)
    btns.pack(fill="x", padx=14, pady=6)
    ttk.Button(btns, text="Format FAT32 (MBR + Active)", command=do_format).pack(
        side="left", padx=(0, 10))
    ttk.Button(btns, text="Create Bootable USB Now", command=do_create).pack(side="left")

    log_box.pack(fill="both", expand=True, padx=14, pady=(6, 12))

    guide_txt = tk.Text(tab_guide, bg="#080c14", fg="#d8e8f8",
                        font=("Consolas", 10), relief="flat", padx=12, pady=12,
                        wrap="word")
    guide_txt.insert("1.0", UNLOCK_GUIDE)
    guide_txt.configure(state="disabled")
    guide_txt.pack(fill="both", expand=True, padx=14, pady=14)

    log("SurfaceRT_OS USB Creator ready. Default platform: %s" % DEFAULT_PLATFORM)
    refresh_drives()
    win.mainloop()
    return 0


def main(argv=None):
    ap = argparse.ArgumentParser(description="SurfaceRT_OS Bootable USB Creator")
    ap.add_argument("--cli", action="store_true", help="run without GUI")
    ap.add_argument("--self-check", action="store_true",
                    help="stage & verify ESP files into a temp directory")
    ap.add_argument("--platform", default=DEFAULT_PLATFORM, choices=sorted(PLATFORMS))
    ap.add_argument("--stage-dir", default="", help="stage FAT32 USB files to directory")
    ap.add_argument("--drive", default="", help="target USB drive letter (e.g. E:)")
    args = ap.parse_args(argv)

    if args.self_check:
        return self_check()
    if args.cli or args.stage_dir or args.drive:
        return run_cli(args)
    return run_gui()


if __name__ == "__main__":
    sys.exit(main())
