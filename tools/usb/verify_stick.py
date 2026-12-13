#!/usr/bin/env python3
"""Verify that a SurfaceRT_OS USB stick, directory, or image is bootable.

Supports:
  1. Image files (dist/srtos-usb.img, dist/srtos-disk.img)
  2. Raw block devices (/dev/sdX or \\\\.\\PhysicalDriveN)
  3. Mounted FAT32 USB drive roots or staged directories (E:\\, /mnt/usb)
"""

import argparse
import os
import struct
import sys
import zlib

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(os.path.dirname(HERE))

for candidate in (os.path.join(ROOT, "scripts"),
                  os.path.join(HERE, "scripts"),
                  HERE):
    if os.path.isdir(candidate):
        sys.path.insert(0, candidate)

import fat32  # noqa: E402
import gpt    # noqa: E402

IMAGE_FILE_MACHINE_ARMTHUMB_MIXED = 0x1C2


class Source:
    def __init__(self, path, length):
        self.path = path
        self.length = length
        self.f = open(path, "rb", buffering=0)

    def read(self, offset, size):
        self.f.seek(offset)
        return self.f.read(size)

    def close(self):
        self.f.close()


def size_of(path):
    try:
        with open(path, "rb") as f:
            f.seek(0, os.SEEK_END)
            return f.tell()
    except OSError as exc:
        raise SystemExit("cannot open %s: %s" % (path, exc))


def check(name, ok, detail=""):
    print("  %-46s %s%s" % (name, "OK" if ok else "FAIL",
                           ("  (%s)" % detail) if detail else ""))
    return ok


def verify_boot_files(read_fn):
    failures = 0
    for path in ("/EFI/BOOT/BOOTARM.EFI", "/EFI/MICROSOFT/BOOT/BOOTMGFW.EFI"):
        detail = ""
        try:
            data = read_fn(path)
        except Exception:  # noqa: BLE001
            failures += not check("loader at %s" % path, False)
            continue
        ok = len(data) >= 0x100 and data[:2] == b"MZ"
        if ok:
            e_lfanew = struct.unpack_from("<I", data, 0x3C)[0]
            if data[e_lfanew:e_lfanew + 4] != b"PE\0\0":
                ok = False
            else:
                machine = struct.unpack_from("<H", data, e_lfanew + 4)[0]
                opt = e_lfanew + 4 + 20
                entry = struct.unpack_from("<I", data, opt + 16)[0]
                subsystem = struct.unpack_from("<H", data, opt + 68)[0]
                ok = machine == IMAGE_FILE_MACHINE_ARMTHUMB_MIXED and subsystem == 10
                detail = "ARMTHUMB (0x1c2) PE, subsys %d, entry 0x%x, %d bytes" % (
                    subsystem, entry, len(data))
        failures += not check("loader at %s" % path, ok,
                              detail if ok else "not an EFI ARMTHUMB (0x1c2) application")

    try:
        kernel = read_fn("/SRTOS/KERNEL.ELF")
        is_elf = (len(kernel) >= 52 and kernel[:4] == b"\x7fELF" and
                  struct.unpack_from("<H", kernel, 18)[0] == 40)
        failures += not check("kernel at /SRTOS/KERNEL.ELF", is_elf,
                              "%d bytes" % len(kernel) if is_elf else "not an ARM ELF")
    except Exception:  # noqa: BLE001
        kernel = b""
        failures += not check("kernel at /SRTOS/KERNEL.ELF", False)

    try:
        platform = read_fn("/SRTOS/PLATFORM").decode("ascii", "replace").splitlines()[0].strip()
    except Exception:  # noqa: BLE001
        platform = ""
    mark = ("SRTOS-PLATFORM:%s" % platform).encode() if platform else b""
    failures += not check("kernel matches /SRTOS/PLATFORM",
                          bool(platform) and mark in kernel, platform or "missing")

    try:
        default = read_fn("/SRTOS/DEFAULT")
        val = default.rstrip(b"\x00").decode("ascii", "replace").strip()
        failures += not check("boot selector /SRTOS/DEFAULT",
                              len(default) == 16 and val.lower() in ("srtos", "windows"),
                              val)
    except Exception:  # noqa: BLE001
        failures += not check("boot selector /SRTOS/DEFAULT", False)

    try:
        cfg = read_fn("/SRTOS/BOOT.CFG").decode("ascii", "replace")
        failures += not check("BOOT.CFG present", "kernel=" in cfg)
    except Exception:  # noqa: BLE001
        failures += not check("BOOT.CFG present", False)

    return failures, platform


def verify_directory(root_dir):
    print("checking directory %s" % root_dir)

    def read_rel(rel_path):
        full = os.path.join(root_dir, *rel_path.strip("/").split("/"))
        # Case-insensitive lookup for FAT32 compatibility on POSIX
        if not os.path.exists(full):
            cur = root_dir
            for part in rel_path.strip("/").split("/"):
                hits = [e for e in os.listdir(cur) if e.lower() == part.lower()]
                if not hits:
                    raise FileNotFoundError(rel_path)
                cur = os.path.join(cur, hits[0])
            full = cur
        with open(full, "rb") as f:
            return f.read()

    failures, platform = verify_boot_files(read_rel)
    if failures:
        print("\n%d check(s) failed - do not expect this stick to boot" % failures)
        return 1
    print("\nall checks passed: this FAT32 USB boots SurfaceRT_OS on %s" % platform)
    return 0


def main(argv=None):
    ap = argparse.ArgumentParser(description="verify a SurfaceRT_OS USB stick")
    ap.add_argument("target", help="image file, directory/drive root, /dev/sdX or \\\\.\\PhysicalDriveN")
    args = ap.parse_args(argv)

    if os.path.isdir(args.target):
        return verify_directory(args.target)

    length = size_of(args.target)
    print("checking %s (%d MiB)" % (args.target, length // (1024 * 1024)))
    src = Source(args.target, length)
    failures = 0

    mbr = src.read(0, 512)
    failures += not check("protective MBR", len(mbr) == 512 and
                          mbr[510:512] == b"\x55\xaa" and mbr[450] == 0xEE)
    hdr = src.read(512, 512)
    hdr_ok = hdr[:8] == b"EFI PART"
    if hdr_ok:
        h = bytearray(hdr[:92])
        stored = struct.unpack_from("<I", h, 16)[0]
        struct.pack_into("<I", h, 16, 0)
        hdr_ok = (zlib.crc32(bytes(h)) & 0xFFFFFFFF) == stored
    failures += not check("primary GPT header & CRC", hdr_ok)
    if not hdr_ok:
        src.close()
        print("\n%d check(s) failed - this stick will not boot" % failures)
        return 1

    alt_lba = struct.unpack_from("<Q", hdr, 32)[0]
    entries_lba = struct.unpack_from("<Q", hdr, 72)[0]
    count = struct.unpack_from("<I", hdr, 80)[0]
    esize = struct.unpack_from("<I", hdr, 84)[0]
    entries_crc = struct.unpack_from("<I", hdr, 88)[0]
    table = src.read(entries_lba * 512, count * esize)
    failures += not check("partition table CRC",
                          (zlib.crc32(table) & 0xFFFFFFFF) == entries_crc)

    if os.path.isfile(args.target) and alt_lba * 512 + 512 <= length:
        bhdr = src.read(alt_lba * 512, 512)
        bh_ok = bhdr[:8] == b"EFI PART"
        if bh_ok:
            bh = bytearray(bhdr[:92])
            bstored = struct.unpack_from("<I", bh, 16)[0]
            struct.pack_into("<I", bh, 16, 0)
            bh_ok = (zlib.crc32(bytes(bh)) & 0xFFFFFFFF) == bstored
        failures += not check("backup GPT header & CRC", bh_ok)

    parts = []
    for i in range(count):
        e = table[i * esize:(i + 1) * esize]
        if e[:16] == bytes(16):
            continue
        parts.append(dict(
            index=i + 1,
            type=e[:16],
            start=struct.unpack_from("<Q", e, 32)[0],
            sectors=(struct.unpack_from("<Q", e, 40)[0] -
                     struct.unpack_from("<Q", e, 32)[0] + 1),
            name=e[56:128].decode("utf-16-le", "ignore").rstrip("\x00")))
    failures += not check("partitions present", bool(parts),
                          ", ".join("%d:%s" % (p["index"], p["name"]) for p in parts))

    esp = next((p for p in parts if p["type"] == gpt.guid_bytes(gpt.TYPE_ESP)), None)
    failures += not check("EFI system partition", esp is not None)
    if not esp:
        src.close()
        print("\n%d check(s) failed" % failures)
        return 1

    esp_off = esp["start"] * 512
    esp_len = min(esp["sectors"] * 512, 256 * 1024 * 1024)
    esp_bytes = src.read(esp_off, esp_len)
    bs = esp_bytes[0:512]
    failures += not check("FAT32 boot sector inside ESP",
                          bs[510:512] == b"\x55\xaa" and bs[82:87] == b"FAT32")

    try:
        fs = fat32.Fat32Reader(esp_bytes)
    except Exception as exc:  # noqa: BLE001
        failures += not check("ESP can be parsed", False, str(exc))
        src.close()
        print("\n%d check(s) failed" % failures)
        return 1

    file_failures, platform = verify_boot_files(fs.read)
    failures += file_failures

    src.close()
    if failures:
        print("\n%d check(s) failed - do not expect this stick to boot" % failures)
        return 1
    print("\nall checks passed: this stick boots SurfaceRT_OS on %s" % platform)
    return 0


if __name__ == "__main__":
    sys.exit(main())
