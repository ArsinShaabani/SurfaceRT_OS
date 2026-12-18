#!/usr/bin/env python3
"""
mkbcd.py - Clean-room minimal Windows BCD Registry Hive (regf v1.3) generator
for SurfaceRT_OS 3-second FastBoot on Microsoft Surface 2 / Surface RT.

Why this exists
---------------
Surface 2's Tegra 4 UEFI firmware stalls ~7 minutes before executing an unsigned
EFI_APPLICATION (Subsystem 10), even from internal eMMC, whereas it executes a
Microsoft-signed Windows Boot Manager (bootmgfw.efi / bootarm.efi) in ~1 second.
Microsoft's bootarm.efi then reads \\EFI\\Microsoft\\Boot\\BCD and immediately
chainloads a Windows Boot Application (Subsystem 16, Machine 0x01C4, Type
0x1020000a) such as \\EFI\\SRTOS\\BOOTAPP.EFI in <1 second with zero menu delay.

Windows RT 8.1's bcdedit.exe does not recognize '/application bootapp' (added in
Windows 10), so this generator builds a clean-room, self-contained 12 KiB BCD
hive containing ONLY the {bootmgr} and SurfaceRT_OS bootapp entries with
'device = boot' (portable across internal R:\\ eMMC and FAT32 USB sticks).

Zero Microsoft binaries or copyrighted code are included; the hive format is
the standard documented Windows Registry Hive (regf v1.3).
"""

import argparse
import os
import struct
import sys

# Well-known {bootmgr} GUID and deterministic SurfaceRT_OS BootApp GUID
BOOTMGR_GUID = "{9dea862c-5cdd-4e70-acc1-f32b344d4795}"
SRTOS_GUID = "{5352544f-5300-4000-8000-000000000001}"

# BCD Object Types
BCD_TYPE_BOOTMGR = 0x10100002
BCD_TYPE_BOOTAPP = 0x1020000A

# Registry value types
REG_SZ = 1
REG_BINARY = 3
REG_DWORD = 4
REG_MULTI_SZ = 7

# Portable "device = boot" BCD device descriptor (88 bytes, PartitionType=5=Boot)
BCD_DEVICE_BOOT = (
    b"\x00" * 16
    + struct.pack("<Q", 5)      # DeviceType = 5 (Locate/Boot device)
    + struct.pack("<Q", 0x48)   # Size = 72 bytes following
    + b"\x00" * 56
)
assert len(BCD_DEVICE_BOOT) == 88


def _align8(n):
    return (n + 7) & ~7


def _lh_hash(name):
    """Standard Windows regf 'lh' subkey name hash (ASCII uppercase)."""
    h = 0
    for ch in name.upper().encode("ascii"):
        h = ((h * 37) + ch) & 0xFFFFFFFF
    return h


class RegfBuilder:
    """Minimal clean-room Windows Registry Hive (regf v1.3) writer."""

    def __init__(self):
        # Single hbin starting at file offset 0x1000; cell offsets are relative
        # to hbin start (first cell is at 0x20, right after the 32-byte hbin hdr).
        self.buf = bytearray(0x20)  # placeholder for hbin header
        self.sk_off = None
        self.sk_refcount = 0

    def _alloc_cell(self, payload):
        raw_size = _align8(4 + len(payload))
        off = len(self.buf)
        self.buf.extend(struct.pack("<i", -raw_size))  # negative = allocated
        self.buf.extend(payload)
        pad = raw_size - (4 + len(payload))
        if pad:
            self.buf.extend(b"\x00" * pad)
        return off

    def add_security_descriptor(self):
        # Minimal valid self-relative SECURITY_DESCRIPTOR:
        # Owner = S-1-5-18 (SYSTEM), Group = S-1-5-18 (SYSTEM), NULL DACL (full access).
        off = len(self.buf)
        sid_system = bytes([1, 1, 0, 0, 0, 0, 0, 5, 18, 0, 0, 0])  # S-1-5-18 (12 bytes)
        owner_off = 20
        group_off = 32
        sd = struct.pack("<BBHIIII", 1, 0, 0x8004, owner_off, group_off, 0, 0) + sid_system + sid_system
        sk_hdr = struct.pack("<2sHIIII", b"sk", 0, off, off, 0, len(sd))
        self.sk_off = self._alloc_cell(sk_hdr + sd)
        return self.sk_off

    def add_value(self, name, vtype, data):
        name_b = name.encode("ascii")
        if len(data) <= 4:
            dlen = len(data) | 0x80000000
            doff = struct.unpack("<I", data.ljust(4, b"\x00"))[0]
        else:
            dlen = len(data)
            doff = self._alloc_cell(data)
        flags = 0x0001  # VALUE_COMP_NAME (ASCII)
        vk = struct.pack("<2sHIIIHH", b"vk", len(name_b), dlen, doff, vtype, flags, 0)
        return self._alloc_cell(vk + name_b)

    def add_key(self, name, parent_off, sk_off, values_dict=None, children_spec=None, is_root=False):
        """Recursively create an 'nk' key, its values, and its subkeys."""
        name_b = name.encode("ascii")
        flags = 0x0020  # KEY_COMP_NAME (ASCII)
        if is_root:
            flags |= 0x000C  # KEY_HIVE_ENTRY | KEY_NO_DELETE

        # Value list
        val_offs = []
        max_vname = 0
        max_vdata = 0
        if values_dict:
            for vname, (vtype, vdata) in values_dict.items():
                val_offs.append(self.add_value(vname, vtype, vdata))
                if len(vname) * 2 > max_vname:
                    max_vname = len(vname) * 2
                if len(vdata) > max_vdata:
                    max_vdata = len(vdata)
        val_list_off = 0xFFFFFFFF
        if val_offs:
            val_list_off = self._alloc_cell(struct.pack("<%dI" % len(val_offs), *val_offs))

        # Allocate nk cell first so children know our exact cell offset
        nk_payload_len = 76 + len(name_b)
        nk_off = self._alloc_cell(b"\x00" * nk_payload_len)

        # Build children sorted case-insensitively (required by Windows regf lookup!)
        sub_list_off = 0xFFFFFFFF
        nsub = 0
        max_sname = 0
        if children_spec:
            sorted_children = sorted(children_spec, key=lambda item: item[0].upper())
            child_entries = []
            for cname, cvals, ckids in sorted_children:
                coff = self.add_key(cname, nk_off, sk_off, cvals, ckids, is_root=False)
                child_entries.append((coff, _lh_hash(cname)))
                if len(cname) * 2 > max_sname:
                    max_sname = len(cname) * 2
            nsub = len(child_entries)
            lh_body = bytearray(struct.pack("<2sH", b"lh", nsub))
            for coff, chash in child_entries:
                lh_body.extend(struct.pack("<II", coff, chash))
            sub_list_off = self._alloc_cell(bytes(lh_body))

        # Fill nk cell in place (skipping the 4-byte cell size prefix at nk_off)
        nk = struct.pack(
            "<2sHQIIIIIIIIIIIIIIIHH",
            b"nk",
            flags,
            0x01DB000000000000,  # deterministic FILETIME
            0,                   # spare/access bits
            0xFFFFFFFF if is_root else parent_off,
            nsub,
            0,                   # volatile subkeys
            sub_list_off,
            0xFFFFFFFF,          # volatile subkeys list
            len(val_offs),
            val_list_off,
            sk_off,
            0xFFFFFFFF,          # class name
            max_sname,
            0,                   # max class len
            max_vname,
            max_vdata,
            0,                   # workvar
            len(name_b),
            0,                   # class len
        )
        assert len(nk) == 76
        self.buf[nk_off + 4 : nk_off + 4 + 76] = nk
        self.buf[nk_off + 4 + 76 : nk_off + 4 + 76 + len(name_b)] = name_b
        self.sk_refcount += 1
        return nk_off

    def finalize(self, root_off):
        if self.sk_off is not None:
            struct.pack_into("<I", self.buf, self.sk_off + 4 + 12, self.sk_refcount)
        # Pad hbin to 4 KiB page boundary with a trailing free cell
        total_hbin = (len(self.buf) + 0xFFF) & ~0xFFF
        if total_hbin < 0x2000:
            total_hbin = 0x2000
        rem = total_hbin - len(self.buf)
        if rem >= 8:
            self.buf.extend(struct.pack("<i", rem))  # positive = free cell
            self.buf.extend(b"\x00" * (rem - 4))
        elif rem > 0:
            self.buf.extend(b"\x00" * rem)

        # Write 32-byte hbin header at offset 0
        struct.pack_into("<4sIIIIQI", self.buf, 0, b"hbin", 0, total_hbin, 0, 0, 0, 0)

        # Build 4 KiB regf base block
        hdr = bytearray(0x1000)
        struct.pack_into(
            "<4sIIQIIIIIII",
            hdr,
            0,
            b"regf",
            1,                   # seq1
            1,                   # seq2 (matches seq1 = clean hive)
            0x01DB000000000000,  # timestamp
            1,                   # major version 1
            3,                   # minor version 3 (Vista/7/8/RT/10/11 compatible)
            0,                   # type = primary
            1,                   # format = direct memory load
            root_off,            # root cell offset (relative to first hbin)
            total_hbin,          # hive bins data size
            1,                   # clustering factor
        )
        # File name hint in header (UTF-16LE at 0x30, 64 bytes)
        fname = "BCD".encode("utf-16le")
        hdr[0x30 : 0x30 + len(fname)] = fname

        # Header XOR checksum over first 127 DWORDs (0x000..0x1FC) at offset 0x1FC
        csum = 0
        for i in range(0, 0x1FC, 4):
            csum ^= struct.unpack_from("<I", hdr, i)[0]
        if csum == 0:
            csum = 1
        elif csum == 0xFFFFFFFF:
            csum = 0xFFFFFFFE
        struct.pack_into("<I", hdr, 0x1FC, csum)

        return bytes(hdr) + bytes(self.buf)


def _sz(s):
    return (REG_SZ, (s + "\x00").encode("utf-16le"))


def _msz(items):
    return (REG_MULTI_SZ, ("\x00".join(items) + "\x00\x00").encode("utf-16le"))


def _bin(b):
    return (REG_BINARY, bytes(b))


def _dword(v):
    return (REG_DWORD, struct.pack("<I", v & 0xFFFFFFFF))


def _elem(hex_id, typed_val):
    return (hex_id, {"Element": typed_val}, [])


def build_fastboot_bcd(
    app_path=r"\EFI\SRTOS\BOOTAPP.EFI",
    description="SurfaceRT_OS",
    bootmgr_desc="SurfaceRT_OS FastBoot",
    timeout=0,
):
    """Build a clean-room Windows BCD hive that chainloads app_path immediately."""
    reg = RegfBuilder()
    sk_off = reg.add_security_descriptor()

    bootmgr_elements = [
        _elem("12000004", _sz(bootmgr_desc)),
        _elem("12000005", _sz("en-US")),
        _elem("16000048", _bin(b"\x01")),  # nointegritychecks = Yes
        _elem("16000049", _bin(b"\x01")),  # testsigning = Yes
        _elem("16000060", _bin(b"\x01")),  # allowprereleasesignatures = Yes
        _elem("1600007e", _bin(b"\x01")),  # graphics / bootmgr option (matches Yahallo BCD)
        _elem("23000003", _sz(SRTOS_GUID)),
        _elem("24000001", _msz([SRTOS_GUID])),
        _elem("25000004", _bin(struct.pack("<Q", int(timeout)))),
    ]

    srtos_elements = [
        _elem("11000001", _bin(BCD_DEVICE_BOOT)),
        _elem("12000002", _sz(app_path)),
        _elem("12000004", _sz(description)),
        _elem("12000005", _sz("en-US")),
        _elem("16000048", _bin(b"\x01")),  # nointegritychecks = Yes
        _elem("16000049", _bin(b"\x01")),  # testsigning = Yes
        _elem("16000060", _bin(b"\x01")),  # allowprereleasesignatures = Yes
    ]

    objects_children = [
        (
            BOOTMGR_GUID,
            {},
            [
                ("Description", {"Type": _dword(BCD_TYPE_BOOTMGR)}, []),
                ("Elements", {}, bootmgr_elements),
            ],
        ),
        (
            SRTOS_GUID,
            {},
            [
                ("Description", {"Type": _dword(BCD_TYPE_BOOTAPP)}, []),
                ("Elements", {}, srtos_elements),
            ],
        ),
    ]

    root_children = [
        ("Description", {"KeyName": _sz("BCD00000001")}, []),
        ("Objects", {}, objects_children),
    ]

    root_off = reg.add_key("System", 0xFFFFFFFF, sk_off, {}, root_children, is_root=True)
    return reg.finalize(root_off)


def verify_bcd_hive(data):
    """Self-verify regf header, checksum, hbin, and key/element integrity."""
    errs = []
    if len(data) < 0x2000 or data[:4] != b"regf":
        return ["not a valid regf hive"]
    seq1, seq2 = struct.unpack_from("<II", data, 4)
    if seq1 != seq2:
        errs.append("hive dirty (seq1=%d != seq2=%d)" % (seq1, seq2))
    csum = 0
    for i in range(0, 0x1FC, 4):
        csum ^= struct.unpack_from("<I", data, i)[0]
    stored = struct.unpack_from("<I", data, 0x1FC)[0]
    if csum != stored:
        errs.append("bad regf checksum (calc=0x%x stored=0x%x)" % (csum, stored))
    root_cell, hbin_sz = struct.unpack_from("<II", data, 0x24)
    if data[0x1000:0x1004] != b"hbin":
        errs.append("missing hbin signature at 0x1000")
    if 0x1000 + hbin_sz != len(data):
        errs.append("hbin size mismatch (%d != %d)" % (0x1000 + hbin_sz, len(data)))
    root_off = 0x1000 + root_cell
    if data[root_off + 4 : root_off + 6] != b"nk":
        errs.append("root cell is not an nk node")
    if BOOTMGR_GUID.encode("ascii") not in data:
        errs.append("missing {bootmgr} object")
    if SRTOS_GUID.encode("ascii") not in data:
        errs.append("missing SurfaceRT_OS bootapp object")
    if "\\EFI\\SRTOS\\BOOTAPP.EFI".encode("utf-16le") not in data:
        errs.append("missing BOOTAPP.EFI path")
    return errs


def main(argv=None):
    ap = argparse.ArgumentParser(description="Build clean-room FastBoot BCD hive")
    ap.add_argument("output", nargs="?", help="Output BCD path")
    ap.add_argument("--path", default=r"\EFI\SRTOS\BOOTAPP.EFI")
    ap.add_argument("--desc", default="SurfaceRT_OS")
    ap.add_argument("--timeout", type=int, default=0)
    ap.add_argument("--selftest", action="store_true")
    args = ap.parse_args(argv)

    data = build_fastboot_bcd(app_path=args.path, description=args.desc, timeout=args.timeout)
    errs = verify_bcd_hive(data)
    if errs:
        print("mkbcd: verification failed: %s" % errs, file=sys.stderr)
        return 1

    if args.selftest:
        print("mkbcd: selftest ok (%d bytes, regf v1.3, 2 BCD objects)" % len(data))
        return 0

    if not args.output:
        ap.error("output path is required")
    os.makedirs(os.path.dirname(os.path.abspath(args.output)), exist_ok=True)
    with open(args.output, "wb") as f:
        f.write(data)
    print("mkbcd: wrote %s (%d bytes)" % (args.output, len(data)))
    return 0


if __name__ == "__main__":
    sys.exit(main())
