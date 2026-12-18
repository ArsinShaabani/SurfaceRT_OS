#!/usr/bin/env python3
"""SurfaceRT_OS Wireless ROM Drop Tool (CLI + Built-in Browser Drag-and-Drop UI).

Beam .nes, .gb, .gbc, .rom, .ch8, or text files wirelessly straight into
/ROMS/ on your Surface 2 over Wi-Fi (UDP port 47780 with CRC32 verification).

Usage:
    python rom_drop.py --host 192.168.1.50 game.nes
    python rom_drop.py --host 192.168.1.50 --web --port 8080
"""

import argparse
import http.server
import os
import socket
import struct
import sys
import zlib

ROMDROP_PORT = 47780
ROMDROP_MAGIC = 0x50444D52  # "RMDP"
RD_OP_BEGIN = 1
RD_OP_CHUNK = 2
RD_OP_COMMIT = 3
RD_OP_ACK = 4
RD_OP_ERR = 5
CHUNK_SIZE = 1024


def pack_hdr(op, data_len, offset, total_or_crc):
    return struct.pack("<IBBHII", ROMDROP_MAGIC, op, 0, data_len, offset, total_or_crc)


def send_rom(host, filename, data, timeout=2.0):
    if not data or len(data) > 384 * 1024:
        raise ValueError("File must be between 1 byte and 384 KiB")
    crc = zlib.crc32(data) & 0xFFFFFFFF
    base = os.path.basename(filename).encode("ascii", errors="ignore")[:44] or b"ROM.NES"

    sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    sock.settimeout(timeout)
    try:
        # 1. BEGIN
        sock.sendto(pack_hdr(RD_OP_BEGIN, len(base), len(data), crc) + base, (host, ROMDROP_PORT))
        rsp, _ = sock.recvfrom(64)
        _, op, _, _, _, _ = struct.unpack("<IBBHII", rsp[:16])
        if op != RD_OP_ACK:
            raise RuntimeError("Surface 2 rejected BEGIN")

        # 2. CHUNKS
        for off in range(0, len(data), CHUNK_SIZE):
            chunk = data[off:off + CHUNK_SIZE]
            for attempt in range(3):
                sock.sendto(pack_hdr(RD_OP_CHUNK, len(chunk), off, 0) + chunk, (host, ROMDROP_PORT))
                try:
                    rsp, _ = sock.recvfrom(64)
                    _, op, _, _, _, _ = struct.unpack("<IBBHII", rsp[:16])
                    if op == RD_OP_ACK:
                        break
                except socket.timeout:
                    if attempt == 2:
                        raise RuntimeError("Timeout at offset %d" % off)

        # 3. COMMIT
        sock.sendto(pack_hdr(RD_OP_COMMIT, 0, len(data), crc), (host, ROMDROP_PORT))
        rsp, _ = sock.recvfrom(64)
        _, op, _, _, _, _ = struct.unpack("<IBBHII", rsp[:16])
        if op != RD_OP_ACK:
            raise RuntimeError("Surface 2 CRC/write verification failed")
        return crc
    finally:
        sock.close()


WEB_HTML = """<!doctype html>
<html><head><meta charset="utf-8"><title>SurfaceRT_OS Wireless ROM Drop</title>
<style>
body{font-family:system-ui,sans-serif;background:#0b1220;color:#e2e8f0;max-width:600px;margin:40px auto;padding:20px}
.card{background:#131d31;border:1px solid #38bdf8;border-radius:16px;padding:28px;text-align:center}
h1{color:#38bdf8;margin-top:0}
input[type=file]{margin:16px 0;color:#fff}
button{background:#10b981;color:#fff;border:0;padding:12px 26px;border-radius:10px;font-size:16px;cursor:pointer}
#log{margin-top:16px;color:#fbbf24;font-family:monospace}
</style></head><body><div class="card">
<h1>SurfaceRT_OS Wireless ROM Drop</h1>
<p>Target Surface 2: <b>__HOST__:47780</b> (/ROMS/)</p>
<form method="POST" action="/upload" enctype="application/octet-stream" id="f">
<input type="file" id="file" accept=".nes,.gb,.gbc,.rom,.ch8,.smd,.md,.txt,.bmp"><br>
<button type="button" onclick="send()">Beam to Surface 2 /ROMS/</button>
</form><div id="log">Ready.</div></div>
<script>
async function send(){
  const inp=document.getElementById('file');
  if(!inp.files.length){alert('Pick a ROM file first');return;}
  const f=inp.files[0];
  document.getElementById('log').textContent='Beaming '+f.name+' ('+f.size+' B)...';
  const r=await fetch('/upload?name='+encodeURIComponent(f.name),{method:'POST',body:await f.arrayBuffer()});
  document.getElementById('log').textContent=await r.text();
}
</script></body></html>
"""


def run_web_server(target_host, port):
    class Handler(http.server.BaseHTTPRequestHandler):
        def do_GET(self):
            body = WEB_HTML.replace("__HOST__", target_host).encode("utf-8")
            self.send_response(200)
            self.send_header("Content-Type", "text/html; charset=utf-8")
            self.send_header("Content-Length", str(len(body)))
            self.end_headers()
            self.wfile.write(body)

        def do_POST(self):
            from urllib.parse import urlparse, parse_qs
            q = parse_qs(urlparse(self.path).query)
            name = (q.get("name") or ["UPLOAD.NES"])[0]
            n = int(self.headers.get("Content-Length", "0"))
            data = self.rfile.read(n)
            try:
                crc = send_rom(target_host, name, data)
                msg = ("OK! Saved /ROMS/%s (%d B, CRC %08x)" % (name, len(data), crc)).encode()
                self.send_response(200)
            except Exception as e:
                msg = ("ERROR: %s" % e).encode()
                self.send_response(500)
            self.end_headers()
            self.wfile.write(msg)

    srv = http.server.HTTPServer(("0.0.0.0", port), Handler)
    print("ROM Drop Web UI running at http://127.0.0.1:%d -> Surface 2 %s:%d" % (port, target_host, ROMDROP_PORT))
    srv.serve_forever()


def main():
    ap = argparse.ArgumentParser(description="Wireless ROM Drop for SurfaceRT_OS")
    ap.add_argument("--host", required=True, help="Surface 2 IP address")
    ap.add_argument("--web", action="store_true", help="Start browser drag-and-drop web UI")
    ap.add_argument("--port", type=int, default=8080, help="Local web UI port")
    ap.add_argument("file", nargs="?", help="ROM file to upload")
    args = ap.parse_args()
    if args.web:
        run_web_server(args.host, args.port)
    elif args.file:
        data = open(args.file, "rb").read()
        crc = send_rom(args.host, args.file, data)
        print("Uploaded /ROMS/%s (%d bytes, CRC32 %08x)!" % (os.path.basename(args.file), len(data), crc))
    else:
        ap.print_help()
        sys.exit(1)


if __name__ == "__main__":
    main()
