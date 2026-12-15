#!/usr/bin/env python3
"""
SurfaceRT_OS - Wireless Kernel & .SVC Module OTA Pusher (UDP 47780)

Usage:
    py host/srdisplay/ota_push.py --host 192.168.1.50 build/kernel/KERNEL.ELF --reboot
    py host/srdisplay/ota_push.py --host 192.168.1.50 build/services/SYSMON.SVC --target /services/sysmon.svc
"""
import argparse
import socket
import struct
import sys
import zlib
from pathlib import Path

OTA_MAGIC = 0x41544F53  # "SOTA"
OTA_PORT = 47780
OTA_T_HELLO = 1
OTA_T_CHUNK = 2
OTA_T_COMMIT = 3
OTA_T_REBOOT = 4
OTA_T_ACK = 10
OTA_T_ERR = 11

HDR = struct.Struct("<IBBHII")
HELLO_PAYLOAD = struct.Struct("<II48s")


def build_packet(ptype, seq, offset=0, data=b""):
    return HDR.pack(OTA_MAGIC, ptype, 0, len(data), seq, offset) + data


def send_and_wait(sock, addr, pkt, expect_seq, retries=5, timeout=1.0):
    sock.settimeout(timeout)
    for _ in range(retries):
        sock.sendto(pkt, addr)
        try:
            resp, _ = sock.recvfrom(256)
            if len(resp) >= HDR.size:
                magic, rtype, status, _dl, rseq, roff = HDR.unpack_from(resp, 0)
                if magic == OTA_MAGIC and rseq == expect_seq:
                    return (rtype, status, roff)
        except socket.timeout:
            continue
    return None


def push_file(host, path, target="/srtos/kernel.elf", port=OTA_PORT,
              chunk_size=1024, reboot=False):
    blob = Path(path).read_bytes()
    crc = zlib.crc32(blob) & 0xFFFFFFFF
    addr = (host, port)
    sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)

    print(f"OTA push -> {host}:{port} | {path} ({len(blob)} bytes, CRC32={crc:08x}) -> {target}")
    hello_data = HELLO_PAYLOAD.pack(len(blob), crc, target.encode("ascii")[:47])
    res = send_and_wait(sock, addr, build_packet(OTA_T_HELLO, 1, 0, hello_data), 1)
    if not res or res[0] != OTA_T_ACK:
        print(f"ERROR: OTA HELLO failed: {res}")
        return 1

    seq = 2
    offset = 0
    while offset < len(blob):
        chunk = blob[offset:offset + chunk_size]
        res = send_and_wait(sock, addr, build_packet(OTA_T_CHUNK, seq, offset, chunk), seq)
        if not res or res[0] != OTA_T_ACK:
            print(f"\nERROR: OTA chunk failed at offset {offset}: {res}")
            return 1
        offset += len(chunk)
        seq += 1
        if seq % 32 == 0 or offset == len(blob):
            pct = (offset * 100) // max(1, len(blob))
            print(f"\r  Progress: {pct:3d}% ({offset}/{len(blob)} bytes)", end="", flush=True)
    print()

    res = send_and_wait(sock, addr, build_packet(OTA_T_COMMIT, seq, 0), seq, timeout=3.0)
    if not res or res[0] != OTA_T_ACK:
        print(f"ERROR: OTA COMMIT failed (CRC32/ELF check): {res}")
        return 1
    print(f"SUCCESS: Verified & written to {target} (CRC32={res[2]:08x})")

    if reboot:
        seq += 1
        send_and_wait(sock, addr, build_packet(OTA_T_REBOOT, seq, 0), seq, retries=2, timeout=0.5)
        print("Reboot command sent.")
    return 0


def main(argv=None):
    ap = argparse.ArgumentParser(description="Push KERNEL.ELF or .SVC over Wi-Fi OTA")
    ap.add_argument("--host", required=True, help="Surface 2 tablet IP address")
    ap.add_argument("--port", type=int, default=OTA_PORT)
    ap.add_argument("--target", default="/srtos/kernel.elf",
                    help="VFS path on tablet (default: /srtos/kernel.elf)")
    ap.add_argument("--reboot", action="store_true", help="Reboot tablet after commit")
    ap.add_argument("file", help="Local file to push (e.g. build/kernel/KERNEL.ELF)")
    args = ap.parse_args(argv)
    return push_file(args.host, args.file, target=args.target,
                     port=args.port, reboot=args.reboot)


if __name__ == "__main__":
    sys.exit(main())
