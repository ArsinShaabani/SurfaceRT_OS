#!/usr/bin/env python3
"""Fetch non-redistributable Marvell Avastar Wi-Fi firmware from linux-firmware.

Surface 2 (tegra114) uses Marvell 88W8897 -> sd8897.bin  (mrvl/sd8897_uapsta.bin)
Surface RT (tegra30) uses Marvell 88W8797 -> 88w8797.bin (mrvl/sd8797_uapsta.bin)

Blobs are stored in .firmware/ (gitignored) and automatically embedded into the
ESP (/FIRMWARE/) by scripts/mkimage.py and tools/usb/srtos_usb_creator.py.
"""

import argparse
import hashlib
import os
import sys
import urllib.error
import urllib.request
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
DEFAULT_OUT = ROOT / ".firmware"

SOURCES = {
    "tegra114": {
        "dest": "88w8797.bin",
        "chip": "Marvell 88W8797 (Surface 2 SD\\VID_02DF&PID_9129)",
        "min_bytes": 300_000,
        "urls": [
            "https://git.kernel.org/pub/scm/linux/kernel/git/firmware/linux-firmware.git/plain/mrvl/sd8797_uapsta.bin",
            "https://raw.githubusercontent.com/RPi-Distro/firmware-nonfree/bookworm/mrvl/sd8797_uapsta.bin",
        ],
    },
    "tegra30": {
        "dest": "88w8797.bin",
        "chip": "Marvell 88W8797 (Surface RT)",
        "min_bytes": 300_000,
        "urls": [
            "https://git.kernel.org/pub/scm/linux/kernel/git/firmware/linux-firmware.git/plain/mrvl/sd8797_uapsta.bin",
            "https://raw.githubusercontent.com/RPi-Distro/firmware-nonfree/bookworm/mrvl/sd8797_uapsta.bin",
        ],
    },
    "sd8897": {
        "dest": "sd8897.bin",
        "chip": "Marvell 88W8897 (optional SDIO 02DF:912D)",
        "min_bytes": 400_000,
        "urls": [
            "https://git.kernel.org/pub/scm/linux/kernel/git/firmware/linux-firmware.git/plain/mrvl/sd8897_uapsta.bin",
            "https://raw.githubusercontent.com/RPi-Distro/firmware-nonfree/bookworm/mrvl/sd8897_uapsta.bin",
        ],
    },
}


def sha256_file(path):
    h = hashlib.sha256()
    with open(path, "rb") as f:
        for chunk in iter(lambda: f.read(1 << 16), b""):
            h.update(chunk)
    return h.hexdigest()


def check_dir(out_dir):
    out = Path(out_dir)
    found = {}
    for pid, meta in SOURCES.items():
        p = out / meta["dest"]
        if p.exists() and p.stat().st_size >= meta["min_bytes"]:
            found[pid] = (p, p.stat().st_size, sha256_file(p))
    return found


def download_blob(pid, out_dir):
    meta = SOURCES[pid]
    out = Path(out_dir)
    out.mkdir(parents=True, exist_ok=True)
    dest = out / meta["dest"]
    part = out / (meta["dest"] + ".part")

    if dest.exists() and dest.stat().st_size >= meta["min_bytes"]:
        print("ok (cached): %s -> %s (%d bytes, sha256 %s)" % (
            meta["chip"], dest, dest.stat().st_size, sha256_file(dest)[:16]))
        return dest

    last_err = None
    for url in meta["urls"]:
        try:
            print("downloading %s from %s ..." % (meta["dest"], url))
            req = urllib.request.Request(
                url, headers={"User-Agent": "SurfaceRT_OS-FirmwareFetcher/1.2"})
            with urllib.request.urlopen(req, timeout=30) as resp:
                data = resp.read()
            if len(data) < meta["min_bytes"]:
                raise RuntimeError("file too small (%d bytes)" % len(data))
            part.write_bytes(data)
            os.replace(part, dest)
            print("saved: %s (%d bytes, sha256 %s)" % (
                dest, len(data), hashlib.sha256(data).hexdigest()[:16]))
            return dest
        except (OSError, urllib.error.URLError, RuntimeError) as exc:
            last_err = exc
            if part.exists():
                part.unlink(missing_ok=True)
            print("mirror failed (%s): %s" % (url, exc), file=sys.stderr)

    raise RuntimeError("failed to download firmware for %s: %s" % (pid, last_err))


def main(argv=None):
    ap = argparse.ArgumentParser(description="Fetch Marvell Wi-Fi firmware blobs")
    ap.add_argument("--platform", default="tegra114",
                    choices=["tegra114", "tegra30", "sd8897", "all"])
    ap.add_argument("--out-dir", default=str(DEFAULT_OUT))
    ap.add_argument("--check", action="store_true",
                    help="only check cached firmware files without downloading")
    args = ap.parse_args(argv)

    targets = ["tegra114", "tegra30", "sd8897"] if args.platform == "all" else [args.platform]
    if args.check:
        cached = check_dir(args.out_dir)
        for pid in targets:
            meta = SOURCES[pid]
            if pid in cached:
                p, sz, dg = cached[pid]
                print("PRESENT %-8s %s (%d bytes, sha256 %s)" % (
                    pid, p.name, sz, dg[:16]))
            else:
                print("MISSING %-8s %s (%s)" % (pid, meta["dest"], meta["chip"]))
        return 0

    for pid in targets:
        try:
            download_blob(pid, args.out_dir)
        except Exception as exc:  # noqa: BLE001
            print("error: %s" % exc, file=sys.stderr)
            return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
