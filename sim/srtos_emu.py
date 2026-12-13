#!/usr/bin/env python3
"""SurfaceRT_OS Interactive Surface 2 Simulator (GUI + Wi-Fi + SRDP/1 Display + Shell).

Zero external dependencies beyond Python stdlib (tkinter, socket, threading).
Reuses host/srdisplay/srdp.py for real UDP SRDP/1 frame reception and rendering.
"""

import argparse
import os
import re
import socket
import struct
import subprocess
import sys
import threading
import time
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / "host" / "srdisplay"))
sys.path.insert(0, str(ROOT / "tools"))

import srdp  # noqa: E402


def get_host_ipv4():
    """Return local LAN IPv4 if reachable, else 127.0.0.1."""
    try:
        s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        s.settimeout(0.3)
        s.connect(("8.8.8.8", 53))
        ip = s.getsockname()[0]
        s.close()
        return ip
    except OSError:
        return "127.0.0.1"


def scan_host_wifi():
    """Scan real Wi-Fi APs around this Windows PC via netsh; fallback if disabled."""
    aps = []
    if os.name == "nt":
        try:
            proc = subprocess.run(
                ["netsh", "wlan", "show", "networks", "mode=bssid"],
                capture_output=True, text=True, timeout=4,
                encoding="utf-8", errors="ignore"
            )
            cur = None
            for raw in proc.stdout.splitlines():
                line = raw.strip()
                m_ssid = re.match(r"^SSID\s+\d+\s*:\s*(.*)$", line)
                if m_ssid:
                    if cur and cur.get("ssid"):
                        aps.append(cur)
                    cur = {"ssid": m_ssid.group(1).strip(), "sec": "WPA2-PSK",
                           "rssi": -58, "ch": 6, "bssid": "00:11:22:33:44:55"}
                elif cur:
                    if line.startswith("Authentication") or line.startswith("Auth"):
                        val = line.split(":", 1)[1].strip()
                        cur["sec"] = "OPEN" if "Open" in val else "WPA2-PSK"
                    elif line.startswith("BSSID"):
                        cur["bssid"] = line.split(":", 1)[1].strip()
                    elif line.startswith("Signal"):
                        m_pct = re.search(r"(\d+)\s*%", line)
                        if m_pct:
                            pct = int(m_pct.group(1))
                            cur["rssi"] = int(-100 + pct / 2)
                    elif line.startswith("Channel"):
                        m_ch = re.search(r"(\d+)", line.split(":", 1)[1])
                        if m_ch:
                            cur["ch"] = int(m_ch.group(1))
            if cur and cur.get("ssid"):
                aps.append(cur)
        except Exception:  # noqa: BLE001
            pass

    if not aps:
        aps = [
            {"ssid": "SurfaceLab-5G", "sec": "WPA2-PSK", "rssi": -46, "ch": 6, "bssid": "d8:5d:4c:10:22:01"},
            {"ssid": "AndroidAP_Hotspot", "sec": "WPA2-PSK", "rssi": -54, "ch": 1, "bssid": "42:9f:1b:77:88:12"},
            {"ssid": "Guest-WiFi", "sec": "OPEN", "rssi": -68, "ch": 11, "bssid": "aa:bb:cc:dd:ee:02"},
        ]
    return aps


def decode_rle_bgra(payload, w, h):
    """Decode SRDP RLE stream [u16 count][u8 B][u8 G][u8 R][u8 A] into RGB bytes."""
    total = w * h
    rgb = bytearray(total * 3)
    pos = 0
    idx = 0
    n = len(payload)
    while pos + 6 <= n and idx < total:
        count = payload[pos] | (payload[pos + 1] << 8)
        b, g, r = payload[pos + 2], payload[pos + 3], payload[pos + 4]
        pos += 6
        end = min(total, idx + count)
        trip = bytes((r, g, b))
        span = end - idx
        if span > 0:
            rgb[idx * 3:end * 3] = trip * span
            idx = end
    return rgb


def decode_raw_bgra(payload, w, h):
    """Convert BGRA bytes to tightly packed RGB bytes."""
    total = w * h
    rgb = bytearray(total * 3)
    avail = min(total, len(payload) // 4)
    for i in range(avail):
        off = i * 4
        o3 = i * 3
        rgb[o3] = payload[off + 2]
        rgb[o3 + 1] = payload[off + 1]
        rgb[o3 + 2] = payload[off]
    return rgb


class SrdpReceiver:
    """In-memory SRDP/1 UDP decoder outputting P6 PPM frames."""

    def __init__(self, width=320, height=180):
        self.width = width
        self.height = height
        self.fb = bytearray(width * height * 3)
        self.session = 0x53325254
        self.frames = 0
        self.rects = 0
        self.bytes_in = 0
        self.cur_rect = None
        self.rect_buf = bytearray()

    def _resize(self, w, h):
        if w > 0 and h > 0 and (w != self.width or h != self.height):
            self.width, self.height = w, h
            self.fb = bytearray(w * h * 3)

    def feed(self, data):
        """Parse one SRDP datagram. Returns (reply_bytes_or_None, frame_ppm_or_None)."""
        if len(data) < srdp.HDR.size:
            return None, None
        magic, ver, ptype, _fl, sess, seq, _ts, plen = srdp.HDR.unpack_from(data, 0)
        if magic != srdp.MAGIC or ver != srdp.VERSION:
            return None, None
        self.bytes_in += len(data)
        payload = data[srdp.HDR.size:srdp.HDR.size + plen]

        if ptype == srdp.T_HELLO and len(payload) >= srdp.HELLO.size:
            w, h, _fmt, _fps, max_d, _caps = srdp.HELLO.unpack_from(payload, 0)
            self._resize(min(w, 800), min(h, 480))
            self.session = sess or self.session
            ack = srdp.packet(
                srdp.T_HELLO_ACK,
                srdp.HELLO_ACK.pack(self.width, self.height, srdp.FMT_BGRA,
                                    0, max_d or 1400, self.session),
                session=self.session, seq=seq
            )
            return ack, None

        if ptype == srdp.T_FRAME_BEGIN:
            return None, None

        if ptype == srdp.T_RECT_BEGIN and len(payload) >= srdp.RECT_BEGIN.size:
            idx, x, y, w, h, enc, _r, _frags, dlen = srdp.RECT_BEGIN.unpack_from(payload, 0)
            self.cur_rect = (idx, x, y, w, h, enc, dlen)
            self.rect_buf = bytearray(dlen)
            return None, None

        if ptype == srdp.T_RECT_DATA and len(payload) >= srdp.RECT_DATA.size and self.cur_rect:
            r_idx, _frag, off = srdp.RECT_DATA.unpack_from(payload, 0)
            chunk = payload[srdp.RECT_DATA.size:]
            idx, x, y, w, h, enc, dlen = self.cur_rect
            if r_idx == idx and off + len(chunk) <= dlen:
                self.rect_buf[off:off + len(chunk)] = chunk
            return None, None

        if ptype == srdp.T_FRAME_END:
            if self.cur_rect:
                _idx, x, y, w, h, enc, _dlen = self.cur_rect
                rgb = decode_rle_bgra(self.rect_buf, w, h) if enc == srdp.ENC_RLE \
                    else decode_raw_bgra(self.rect_buf, w, h)
                blit_w = min(w, max(0, self.width - x))
                blit_h = min(h, max(0, self.height - y))
                for row in range(blit_h):
                    src_off = row * w * 3
                    dst_off = ((y + row) * self.width + x) * 3
                    self.fb[dst_off:dst_off + blit_w * 3] = rgb[src_off:src_off + blit_w * 3]
                self.rects += 1
                self.cur_rect = None
            self.frames += 1
            hdr = ("P6\n%d %d\n255\n" % (self.width, self.height)).encode("ascii")
            return None, hdr + bytes(self.fb)

        if ptype == srdp.T_PING and len(payload) >= 4:
            cookie = srdp.PING.unpack_from(payload, 0)[0]
            pong = srdp.packet(
                srdp.T_PONG,
                srdp.PONG.pack(cookie, self.frames, 0, 3000),
                session=self.session, seq=seq
            )
            return pong, None

        return None, None


class SimOS:
    """Simulated Microsoft Surface 2 (Tegra 4 / ARMv7) kernel + Wi-Fi + shell state."""

    def __init__(self):
        self.boot_ts = time.time()
        self.board = "Surface 2 (2013)"
        self.soc = "Tegra 4 (T114)"
        self.fw_present = (ROOT / ".firmware" / "88w8797.bin").exists()
        self.wlan_ready = True
        self.wlan_connected = False
        self.wlan_ssid = ""
        self.wlan_rssi = 0
        self.wlan_ip = "0.0.0.0"
        self.usb0_up = False
        self.usb0_ip = "0.0.0.0"
        self.backlight = 85
        self.dual_boot = "srtos"
        self.disp_running = False
        self.aps = scan_host_wifi()
        self.menu_sel = 0
        self.view = "boot"  # boot, menu, dashboard, wifi, sink, diag, shell
        self.dmesg = [
            "[0.000] UEFI ARMNT: Surface 2 (Tegra 4 T114), GOP 1920x1080 BGRX -> ExitBootServices OK",
            "[0.042] arm: VBAR=0x82001000, EL1/SVC, Generic Timer CNTPCT @ 12 MHz",
            "[0.088] pmm: 2048 MiB @ 0x80000000, heap 16384 KiB ready",
            "[0.140] gpio: Tegra 256-pin masked bank driver ready",
            "[0.165] pmic: TI TPS65913 (Palmas) @ I2C-4 0x58 + TPS65090 @ 0x48 OK",
            "[0.195] thermal: NCT1008 @ I2C-2 0x4C board=34 C cpu_die=41 C",
            "[0.240] sdmmc4: eMMC ready (29820 MiB), RCA 0x0001",
            "[0.275] ehci: Tegra USB1 host ready (RNDIS/CDC-ECM + HID)",
            "[0.310] net: stack ready (ARP/IPv4/ICMP/UDP + lo0 127.0.0.1)",
            "[0.360] wlan: Marvell 88W8797 (02DF:9129 on sdmmc1) %s -> wlan0 UP" % (
                "firmware 88w8797.bin (521 KiB) active" if self.fw_present
                else "ready (emulated FW / run fetch_wifi_firmware.py)"
            ),
        ]

    def uptime_s(self):
        return int(time.time() - self.boot_ts)

    def wifi_scan(self):
        self.aps = scan_host_wifi()
        return self.aps

    def wifi_connect(self, ssid, password=""):
        target = next((a for a in self.aps if a["ssid"] == ssid), None)
        if not target and ssid:
            target = {"ssid": ssid, "sec": "WPA2-PSK" if password else "OPEN",
                      "rssi": -52, "ch": 6, "bssid": "02:53:52:54:11:04"}
        if not target:
            return False, "SSID required"
        if target["sec"] != "OPEN" and len(password) < 1:
            return False, "Passphrase required for WPA2-PSK network"
        self.wlan_connected = True
        self.wlan_ssid = target["ssid"]
        self.wlan_rssi = target["rssi"]
        self.wlan_ip = get_host_ipv4()
        self.dmesg.append("[%.3f] wlan0: associated '%s' (ch %d, %d dBm) ip=%s" % (
            time.time() - self.boot_ts, self.wlan_ssid, target["ch"],
            self.wlan_rssi, self.wlan_ip))
        return True, "Connected to %s -> DHCP IP %s" % (self.wlan_ssid, self.wlan_ip)

    def wifi_disconnect(self):
        self.wlan_connected = False
        self.wlan_ssid = ""
        self.wlan_ip = "0.0.0.0"
        return "wlan0 disconnected"

    def exec_cmd(self, raw):
        parts = raw.strip().split()
        if not parts:
            return ""
        cmd, args = parts[0].lower(), parts[1:]

        if cmd == "help":
            return (
                "commands: help, sysinfo, wifi [status|scan|connect <ssid> [pass]|disconnect],\n"
                "          net, ping <ip>, disp [start|stop|idle], i2c scan, temp,\n"
                "          backlight <5..100>, buttons, selftest, dmesg, menu, boot [srtos|windows], clear"
            )
        if cmd == "sysinfo":
            return (
                "SurfaceRT_OS 1.2.0 \"Tegra Wi-Fi + Sink\"\n"
                "Board   : %s | %s | 4 x Cortex-A15 (ARMv7)\n"
                "Display : 1920x1080 simplefb + PWM0 Backlight %d%%\n"
                "PMIC    : TI TPS65913 Palmas (0x58) + TPS65090 (0x48)\n"
                "Thermal : board 34 C, cpu_die 41 C | uptime %d s\n"
                "Wi-Fi   : Marvell 88W8797 (02DF:9129 on sdmmc1) %s %s" % (
                    self.board, self.soc, self.backlight, self.uptime_s(),
                    "connected -> " + self.wlan_ssid + " (" + self.wlan_ip + ")"
                    if self.wlan_connected else "ready (disconnected)",
                    "[FW blob cached]" if self.fw_present else "[no .firmware/88w8797.bin]")
            )
        if cmd == "wifi":
            sub = args[0].lower() if args else "status"
            if sub == "scan":
                aps = self.wifi_scan()
                lines = ["wifi: %d network(s) found:" % len(aps)]
                for a in aps:
                    lines.append("  %-24s ch=%-2d rssi=%4d dBm  %s" % (
                        a["ssid"], a["ch"], a["rssi"], a["sec"]))
                return "\n".join(lines)
            if sub == "connect" and len(args) >= 2:
                ok, msg = self.wifi_connect(args[1], args[2] if len(args) > 2 else "")
                return msg
            if sub == "disconnect":
                return self.wifi_disconnect()
            return "wlan0: chip=Marvell 88W8797 (02DF:9129) fw=%s conn=%s ip=%s" % (
                "active" if self.wlan_ready else "down",
                self.wlan_ssid if self.wlan_connected else "no",
                self.wlan_ip)
        if cmd == "net":
            return (
                "lo0    UP   127.0.0.1/8\n"
                "wlan0  %s  ip=%s  mac=02:53:52:54:11:04  ssid=%s\n"
                "usb0   %s  (RNDIS/CDC-ECM USB Tethering)" % (
                    "UP " if self.wlan_ready else "DN ", self.wlan_ip,
                    self.wlan_ssid or "-",
                    "UP " if self.usb0_up else "IDLE")
            )
        if cmd == "ping" and args:
            ip = args[0]
            if ip == "127.0.0.1" or self.wlan_connected:
                return "PING %s: 3 packets transmitted, 3 received, avg=1.4 ms" % ip
            return "PING %s: request timed out (connect wifi or use 127.0.0.1)" % ip
        if cmd == "i2c":
            return (
                "I2C-0: 0x48 (Cover HID)\n"
                "I2C-1: 0x4b (Touch HID)\n"
                "I2C-2: 0x4c (NCT1008 Thermal)\n"
                "I2C-3: (no ACKs)\n"
                "I2C-4: 0x48 (TPS65090) 0x58 (TPS65913 Palmas)"
            )
        if cmd == "temp":
            return "thermal: board=34 C, cpu_die=41 C (NCT1008 @ I2C-2 0x4C)"
        if cmd == "backlight":
            if args:
                val = max(5, min(100, int(args[0])))
                self.backlight = val
            return "backlight: %d%%" % self.backlight
        if cmd == "buttons":
            return "buttons: VolUp(0x8A)=1 VolDown(0x89)=1 Win(0x45)=0 Hall(0x8C)=1 Power(0xA8)=1"
        if cmd == "selftest":
            return (
                "selftest: running checks...\n"
                "  [OK] heap allocator (16384 KiB)\n"
                "  [OK] timer CNTPCT + scheduler tick\n"
                "  [OK] loopback ICMP ping 127.0.0.1 (0 ms)\n"
                "  [OK] SRDP RLE + Marvell mwifiex + RNDIS codecs\n"
                "selftest: PASSED (0 failure(s))"
            )
        if cmd == "dmesg":
            return "\n".join(self.dmesg[-12:])
        if cmd == "boot":
            if args and args[0].lower() in ("srtos", "windows"):
                self.dual_boot = args[0].lower()
            return "next boot -> %s" % self.dual_boot
        if cmd == "menu":
            self.view = "menu"
            return "opened Control Center menu"
        if cmd == "disp":
            sub = args[0].lower() if args else "status"
            if sub in ("start", "idle"):
                self.disp_running = True
                self.view = "sink"
                return "disp: SRDP/1 sink listening on UDP 47777/47778 (ip %s)" % (
                    self.wlan_ip if self.wlan_connected else "127.0.0.1")
            if sub == "stop":
                self.disp_running = False
                self.view = "menu"
                return "disp: stopped"
            return "disp: running=%s port=47777/47778" % self.disp_running
        return "unknown command '%s' (try 'help')" % cmd


def run_smoke_test():
    """Headless automated test for emulator codecs, SRDP receiver, and shell."""
    os_sim = SimOS()
    assert "SurfaceRT_OS" in os_sim.exec_cmd("sysinfo")
    assert "0x58" in os_sim.exec_cmd("i2c scan")
    assert "PASSED" in os_sim.exec_cmd("selftest")
    aps = os_sim.wifi_scan()
    assert len(aps) >= 1
    ok, _ = os_sim.wifi_connect("TestNet", "secret123")
    assert ok and os_sim.wlan_connected

    rx = SrdpReceiver(32, 16)
    ack, _ = rx.feed(srdp.hello(32, 16, session=42))
    assert ack and srdp.parse_hello_ack(ack)["width"] == 32
    rx.feed(srdp.frame_begin(1, 1, 42))
    raw = bytes([0x10, 0x20, 0xF0, 0xFF]) * (8 * 4)
    rx.feed(srdp.rect_begin(0, 0, 0, 8, 4, srdp.ENC_RAW, 1, len(raw), 42))
    rx.feed(srdp.rect_data(0, 0, 0, raw, 42))
    _r, ppm = rx.feed(srdp.frame_end(1, 1, 0, 42))
    assert ppm and ppm.startswith(b"P6\n32 16\n255\n")
    print("srtos_emu smoke-test PASSED (shell + Wi-Fi + SRDP/1 receiver OK)")
    return 0


def run_gui():
    import tkinter as tk
    from tkinter import simpledialog, ttk

    sim = SimOS()
    srdp_rx = SrdpReceiver(320, 180)
    pending_ppm = [None]
    stop_flag = [False]
    sender_proc = [None]

    root = tk.Tk()
    root.title("SurfaceRT_OS Live Simulator - Microsoft Surface 2 (Tegra 4 / Wi-Fi / SRDP)")
    root.geometry("1220x700")
    root.configure(bg="#090e17")

    style = ttk.Style()
    style.theme_use("clam")
    style.configure("TFrame", background="#090e17")
    style.configure("TLabel", background="#090e17", foreground="#d8e8f8", font=("Segoe UI", 10))
    style.configure("TButton", font=("Segoe UI", 9, "bold"), padding=5)

    # Top bar
    top = ttk.Frame(root)
    top.pack(fill="x", padx=12, pady=(8, 4))
    ttk.Label(top, text="Surface 2 (Tegra 4) Interactive Simulator",
              font=("Segoe UI", 13, "bold"), foreground="#60e0ff").pack(side="left")

    status_var = tk.StringVar(value="Booting Surface 2...")
    ttk.Label(top, textvariable=status_var, foreground="#80f0b0").pack(side="right")

    main = ttk.Frame(root)
    main.pack(fill="both", expand=True, padx=10, pady=6)

    # Left: Surface 2 Tablet Bezel
    bezel = tk.Frame(main, bg="#181c24", bd=3, relief="ridge", padx=18, pady=16)
    bezel.pack(side="left", fill="both", expand=True, padx=(0, 8))

    SCR_W, SCR_H = 740, 416
    screen = tk.Canvas(bezel, width=SCR_W, height=SCR_H, bg="#080d14",
                       highlightthickness=2, highlightbackground="#2b4263")
    screen.pack(pady=(6, 10))
    photo_ref = [None]

    # Tablet physical buttons row
    hw_bar = tk.Frame(bezel, bg="#181c24")
    hw_bar.pack(fill="x", pady=2)

    # Toolbar row below buttons
    tool_bar = ttk.Frame(bezel)
    tool_bar.pack(fill="x", pady=(8, 0))

    # Right: Serial Shell console
    right = tk.Frame(main, bg="#0d1420", width=400, bd=1, relief="solid")
    right.pack(side="right", fill="y")
    right.pack_propagate(False)

    tk.Label(right, text="UART-A Serial Shell (115200 8N1)", bg="#132238",
             fg="#60e0ff", font=("Segoe UI", 10, "bold"), pady=6).pack(fill="x")
    term = tk.Text(right, bg="#060a10", fg="#c6e2ff", insertbackground="#60e0ff",
                   font=("Consolas", 9), relief="flat", wrap="word", padx=8, pady=8)
    term.pack(fill="both", expand=True)

    entry_row = tk.Frame(right, bg="#101a28", pady=6, padx=6)
    entry_row.pack(fill="x")
    tk.Label(entry_row, text="srtos>", bg="#101a28", fg="#60e0ff",
             font=("Consolas", 10, "bold")).pack(side="left")
    cmd_var = tk.StringVar()
    cmd_entry = tk.Entry(entry_row, textvariable=cmd_var, bg="#080d14",
                         fg="#ffffff", insertbackground="#ffffff",
                         font=("Consolas", 10), relief="flat")
    cmd_entry.pack(side="left", fill="x", expand=True, padx=6)

    def term_print(text):
        term.insert("end", text + "\n")
        term.see("end")

    for line in sim.dmesg:
        term_print(line)
    term_print("\nType 'help', 'wifi scan', or use Control Center on the left!\n")

    MENU_LABELS = [
        "1. System & Hardware Dashboard",
        "2. Wi-Fi & Network Manager (wlan0 / usb0)",
        "3. Wireless Display Sink (SRDP/1 UDP)",
        "4. Hardware & Network Diagnostics",
        "5. Backlight Brightness",
        "6. Toggle Dual-Boot Target",
        "7. Launch Shell Console View",
        "8. Reboot / Power Off",
    ]

    def draw_screen():
        screen.delete("all")
        # Dim background slightly according to backlight setting
        b = sim.backlight
        bg_hex = "#%02x%02x%02x" % (int(11 * b / 100), int(18 * b / 100), int(28 * b / 100))
        screen.configure(bg=bg_hex)

        status_var.set("Wi-Fi: %s | Backlight: %d%% | Boot: %s" % (
            "%s (%s)" % (sim.wlan_ssid, sim.wlan_ip) if sim.wlan_connected else "Not connected",
            sim.backlight, sim.dual_boot))

        if sim.view == "boot":
            screen.create_rectangle(0, 0, SCR_W, 56, fill="#102036", outline="")
            screen.create_text(24, 28, anchor="w", text="SurfaceRT_OS 1.2.0 Booting...",
                               fill="#60e0ff", font=("Segoe UI", 16, "bold"))
            for idx, ln in enumerate(sim.dmesg):
                screen.create_text(24, 82 + idx * 24, anchor="w", text=ln,
                                   fill="#9ee6b8" if "OK" in ln or "UP" in ln else "#c8dcf0",
                                   font=("Consolas", 10))
            return

        # Header
        screen.create_rectangle(0, 0, SCR_W, 54, fill="#122238", outline="")
        screen.create_rectangle(0, 54, SCR_W, 57, fill="#3498db", outline="")
        screen.create_text(20, 20, anchor="w", text="SurfaceRT_OS Control Center",
                           fill="#60e0ff", font=("Segoe UI", 14, "bold"))
        wifi_badge = ("Wi-Fi: " + sim.wlan_ssid) if sim.wlan_connected else "Wi-Fi: Ready"
        screen.create_text(SCR_W - 18, 22, anchor="e",
                           text="%s | %s" % (sim.soc, wifi_badge),
                           fill="#80f0b0" if sim.wlan_connected else "#ffd270",
                           font=("Segoe UI", 10, "bold"))

        if sim.view == "menu":
            for i, lbl in enumerate(MENU_LABELS):
                y0 = 72 + i * 39
                sel = (i == sim.menu_sel)
                extra = ""
                if i == 1:
                    extra = " [%s]" % (sim.wlan_ssid if sim.wlan_connected else "tap/Enter")
                elif i == 4:
                    extra = " [%d%%]" % sim.backlight
                elif i == 5:
                    extra = " [%s]" % sim.dual_boot
                screen.create_rectangle(24, y0, SCR_W - 24, y0 + 33,
                                        fill="#1a3b5c" if sel else "#101a26",
                                        outline="#58b8ff" if sel else "#24384e", width=2 if sel else 1)
                screen.create_text(40, y0 + 16, anchor="w", text=lbl + extra,
                                   fill="#ffffff" if sel else "#b0c4d8",
                                   font=("Segoe UI", 11, "bold" if sel else "normal"))
            screen.create_text(SCR_W // 2, SCR_H - 14,
                               text="Vol+/Vol- = Move | Win Key = Select | Click any row directly!",
                               fill="#8ab0c8", font=("Segoe UI", 9))

        elif sim.view == "dashboard":
            lines = [
                ("Board / SoC", "%s - %s (4 x Cortex-A15)" % (sim.board, sim.soc)),
                ("Memory / Heap", "2048 MiB @ 0x80000000  |  Heap 16 MiB"),
                ("Display / PWM0", "1920x1080 simplefb  |  Backlight %d%%" % sim.backlight),
                ("PMIC / Charger", "TI TPS65913 Palmas (0x58) + TPS65090 (0x48)"),
                ("Thermal", "Board 34 C | CPU Die 41 C (NCT1008 @ 0x4C)"),
                ("Wi-Fi (SDMMC1)", "Marvell 88W8797 (02DF:9129)  |  %s" % (
                    "%s (%s)" % (sim.wlan_ssid, sim.wlan_ip) if sim.wlan_connected else "Ready (use Menu #2)")),
                ("Backup USB Net", "RNDIS / CDC-ECM (EHCI +0x100 Host Mode)"),
            ]
            for idx, (k, v) in enumerate(lines):
                y = 84 + idx * 38
                screen.create_text(32, y, anchor="w", text=k + ":", fill="#7ec4ff", font=("Segoe UI", 11, "bold"))
                screen.create_text(210, y, anchor="w", text=v, fill="#eaf4ff", font=("Segoe UI", 11))
            screen.create_text(SCR_W // 2, SCR_H - 16, text="Click screen or press Win Key / Esc to go back",
                               fill="#8ab0c8", font=("Segoe UI", 9))

        elif sim.view == "wifi":
            conn_txt = "CONNECTED to %s (%s)" % (sim.wlan_ssid, sim.wlan_ip) if sim.wlan_connected \
                else "DISCONNECTED - Click an AP below to connect!"
            screen.create_text(24, 76, anchor="w", text="wlan0 Status: " + conn_txt,
                               fill="#70f5a0" if sim.wlan_connected else "#ffc860",
                               font=("Segoe UI", 11, "bold"))
            screen.create_text(24, 102, anchor="w",
                               text="Nearby Networks (Live PC Wi-Fi Scan):",
                               fill="#b8d0e8", font=("Segoe UI", 10))
            for idx, ap in enumerate(sim.aps[:6]):
                y0 = 118 + idx * 42
                screen.create_rectangle(24, y0, SCR_W - 24, y0 + 36,
                                        fill="#112236", outline="#2e5480",
                                        tags=("ap_%d" % idx,))
                screen.create_text(40, y0 + 18, anchor="w",
                                   text="%-24s   ch %2d   %4d dBm   [%s]" % (
                                       ap["ssid"][:24], ap["ch"], ap["rssi"], ap["sec"]),
                                   fill="#ffffff", font=("Consolas", 10),
                                   tags=("ap_%d" % idx,))
            screen.create_text(SCR_W // 2, SCR_H - 16,
                               text="Click any Wi-Fi row to connect | Press Esc / Back for Menu",
                               fill="#8ab0c8", font=("Segoe UI", 9))

        elif sim.view == "sink":
            if pending_ppm[0] is not None:
                img = tk.PhotoImage(data=pending_ppm[0])
                if srdp_rx.width <= 370 and srdp_rx.height <= 210:
                    img = img.zoom(2, 2)
                photo_ref[0] = img
                # Center scaled image nicely on canvas
                screen.create_image(SCR_W // 2, (SCR_H + 56) // 2, image=photo_ref[0])
                screen.create_text(24, SCR_H - 14, anchor="w",
                                   text="SRDP/1 LIVE STREAM | frames=%d rects=%d rx=%d KiB" % (
                                       srdp_rx.frames, srdp_rx.rects, srdp_rx.bytes_in // 1024),
                                   fill="#60f0a0", font=("Consolas", 9, "bold"))
            else:
                ip = sim.wlan_ip if sim.wlan_connected else "127.0.0.1"
                screen.create_text(SCR_W // 2, 150, text="SRDP/1 Wireless Display Sink READY",
                                   fill="#60e0ff", font=("Segoe UI", 16, "bold"))
                screen.create_text(SCR_W // 2, 195, text="Listening on UDP 47777 (ctrl) / 47778 (video) | IP: %s" % ip,
                                   fill="#d8e8f8", font=("Consolas", 11))
                screen.create_text(SCR_W // 2, 240,
                                   text="Click 'Stream Live Video (sender.py)' below to watch real UDP frames!",
                                   fill="#ffd070", font=("Segoe UI", 11, "bold"))

        elif sim.view == "diag":
            rep = sim.exec_cmd("selftest") + "\n\n" + sim.exec_cmd("i2c scan")
            screen.create_text(28, 76, anchor="nw", text=rep, fill="#a8f0c8", font=("Consolas", 10))

    def connect_ap(ap):
        pw = ""
        if ap["sec"] != "OPEN":
            pw = simpledialog.askstring(
                "Wi-Fi Passphrase",
                "Enter password for '%s' (%s):" % (ap["ssid"], ap["sec"]),
                parent=root, show="*")
            if pw is None:
                return
        ok, msg = sim.wifi_connect(ap["ssid"], pw)
        term_print("wifi: " + msg)
        draw_screen()

    def on_canvas_click(ev):
        if sim.view == "menu":
            idx = (ev.y - 72) // 39
            if 0 <= idx < len(MENU_LABELS):
                sim.menu_sel = idx
                activate_menu()
                return
        elif sim.view == "wifi":
            idx = (ev.y - 118) // 42
            if 0 <= idx < min(6, len(sim.aps)):
                connect_ap(sim.aps[idx])
                return
        elif sim.view in ("dashboard", "diag"):
            sim.view = "menu"
            draw_screen()

    screen.bind("<Button-1>", on_canvas_click)

    def activate_menu():
        s = sim.menu_sel
        if s == 0:
            sim.view = "dashboard"
        elif s == 1:
            sim.wifi_scan()
            sim.view = "wifi"
        elif s == 2:
            sim.disp_running = True
            sim.view = "sink"
        elif s == 3:
            sim.view = "diag"
        elif s == 4:
            sim.backlight = 20 if sim.backlight >= 100 else sim.backlight + 20
        elif s == 5:
            sim.dual_boot = "windows" if sim.dual_boot == "srtos" else "srtos"
        elif s == 6:
            cmd_entry.focus_set()
        elif s == 7:
            sim.view = "boot"
            draw_screen()
            root.after(900, lambda: (setattr(sim, "view", "menu"), draw_screen()))
            return
        draw_screen()

    def btn_vol_up():
        if sim.view == "menu":
            sim.menu_sel = (sim.menu_sel - 1) % len(MENU_LABELS)
        else:
            sim.view = "menu"
        draw_screen()

    def btn_vol_dn():
        if sim.view == "menu":
            sim.menu_sel = (sim.menu_sel + 1) % len(MENU_LABELS)
        else:
            sim.view = "menu"
        draw_screen()

    def btn_win():
        if sim.view == "menu":
            activate_menu()
        else:
            sim.view = "menu"
            draw_screen()

    tk.Button(hw_bar, text="Vol + (Up)", width=13, bg="#25364d", fg="#fff",
              command=btn_vol_up).pack(side="left", padx=4)
    tk.Button(hw_bar, text="Vol - (Down)", width=13, bg="#25364d", fg="#fff",
              command=btn_vol_dn).pack(side="left", padx=4)
    tk.Button(hw_bar, text="Windows Key (Select)", width=20, bg="#1d5b9e", fg="#fff",
              font=("Segoe UI", 9, "bold"), command=btn_win).pack(side="left", padx=8)
    tk.Button(hw_bar, text="Scan Wi-Fi Now", width=15, bg="#1d6e50", fg="#fff",
              command=lambda: (sim.wifi_scan(), setattr(sim, "view", "wifi"), draw_screen())).pack(side="right", padx=4)

    def stream_demo():
        sim.view = "sink"
        sim.disp_running = True
        draw_screen()
        if sender_proc[0] and sender_proc[0].poll() is None:
            return
        sender_py = str(ROOT / "host" / "srdisplay" / "sender.py")
        sender_proc[0] = subprocess.Popen(
            [sys.executable, sender_py, "--host", "127.0.0.1", "--source", "test",
             "--width", "320", "--height", "180", "--frames", "120"],
            stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL
        )
        term_print("disp: started SRDP/1 test stream -> 127.0.0.1:47777/47778")

    ttk.Button(tool_bar, text="Stream Live Video (sender.py)", command=stream_demo).pack(side="left", padx=4)
    ttk.Button(tool_bar, text="Main Menu", command=lambda: (setattr(sim, "view", "menu"), draw_screen())).pack(side="left", padx=4)
    ttk.Button(tool_bar, text="USB Creator", command=lambda: subprocess.Popen(
        [sys.executable, str(ROOT / "tools" / "usb" / "srtos_usb_creator.py")])).pack(side="right", padx=4)

    def on_shell_submit(_ev=None):
        raw = cmd_var.get().strip()
        cmd_var.set("")
        if not raw:
            return
        term_print("srtos> " + raw)
        if raw.lower() == "clear":
            term.delete("1.0", "end")
            return
        out = sim.exec_cmd(raw)
        if out:
            term_print(out)
        draw_screen()

    cmd_entry.bind("<Return>", on_shell_submit)
    root.bind("<Escape>", lambda _e: (setattr(sim, "view", "menu"), draw_screen()))

    # Background SRDP/1 UDP listener on 47777 / 47778
    def udp_worker():
        ctrl = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        vid = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        try:
            ctrl.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
            vid.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
            ctrl.bind(("0.0.0.0", srdp.CTRL_PORT))
            vid.bind(("0.0.0.0", srdp.VIDEO_PORT))
            ctrl.settimeout(0.05)
            vid.settimeout(0.05)
        except OSError:
            return

        while not stop_flag[0]:
            for s in (ctrl, vid):
                try:
                    data, addr = s.recvfrom(2048)
                except socket.timeout:
                    continue
                except OSError:
                    break
                reply, ppm = srdp_rx.feed(data)
                if reply:
                    ctrl.sendto(reply, addr)
                if ppm:
                    pending_ppm[0] = ppm

    t = threading.Thread(target=udp_worker, daemon=True)
    t.start()

    def poll_frames():
        if pending_ppm[0] is not None and sim.view == "sink":
            draw_screen()
        root.after(33, poll_frames)

    def on_close():
        stop_flag[0] = True
        if sender_proc[0] and sender_proc[0].poll() is None:
            sender_proc[0].terminate()
        root.destroy()

    root.protocol("WM_DELETE_WINDOW", on_close)
    draw_screen()
    root.after(900, lambda: (setattr(sim, "view", "menu"), draw_screen()))
    root.after(40, poll_frames)
    root.mainloop()
    return 0


def main():
    ap = argparse.ArgumentParser(description="SurfaceRT_OS Interactive Simulator")
    ap.add_argument("--smoke-test", action="store_true",
                    help="run headless verification of shell, Wi-Fi, and SRDP")
    args = ap.parse_args()
    if args.smoke_test:
        return run_smoke_test()
    return run_gui()


if __name__ == "__main__":
    sys.exit(main())
