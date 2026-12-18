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
import struct
import sys
import time
import zipfile
from pathlib import Path

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, str(Path(__file__).resolve().parent.parent / "tools"))

import fat32
import gpt
import mkbcd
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


def build_demo_nes_rom():
    """Build a genuine, playable iNES 1.0 (NROM-128) demo cartridge for /ROMS/DEMO.NES.

    Features real 6502 machine code: loads a vibrant NES palette, draws a brick
    arena + starfield into nametable $2000, animates an orbiting gem sprite,
    reads controller $4016 in the 60 Hz NMI handler so the player moves a
    spaceship sprite with the D-Pad and triggers palette/SFX on A/B.
    """
    header = bytearray(16)
    header[0:4] = b"NES\x1a"
    header[4] = 1  # 1 x 16 KiB PRG-ROM
    header[5] = 1  # 1 x 8 KiB CHR-ROM
    header[6] = 0  # Mapper 0 (NROM), horizontal mirroring

    prg = bytearray(16384)

    def put(addr, data):
        off = addr - 0xC000
        prg[off:off + len(data)] = data

    # Palette (32 bytes) at $C300
    pal = bytes([
        # Background palettes (4 x 4)
        0x0F, 0x2C, 0x11, 0x30,  # 0: black, cyan, royal blue, white
        0x0F, 0x28, 0x16, 0x30,  # 1: black, gold, brick red, white
        0x0F, 0x2A, 0x1A, 0x30,  # 2: black, emerald, forest, white
        0x0F, 0x24, 0x14, 0x30,  # 3: black, magenta, purple, white
        # Sprite palettes (4 x 4)
        0x0F, 0x2C, 0x30, 0x28,  # 0: cyan, white, gold (hero ship)
        0x0F, 0x28, 0x38, 0x16,  # 1: gold, bright yellow, red (gem)
        0x0F, 0x2A, 0x3A, 0x30,  # 2: emerald, mint, white
        0x0F, 0x16, 0x26, 0x30,  # 3: red, coral, white
    ])
    put(0xC300, pal)

    # Tiny 6502 assembler helper for $C000 (RESET) and $C100 (NMI)
    reset_code = bytearray()

    def emit(*bs):
        reset_code.extend(bs)

    # $C000: RESET
    emit(0x78, 0xD8)              # SEI; CLD
    emit(0xA2, 0xFF, 0x9A)        # LDX #$FF; TXS
    emit(0xA9, 0x00)              # LDA #$00
    emit(0x8D, 0x00, 0x20)        # STA $2000 (PPUCTRL = 0)
    emit(0x8D, 0x01, 0x20)        # STA $2001 (PPUMASK = 0)
    emit(0xAD, 0x02, 0x20)        # LDA $2002 (reset PPU latch)

    # Load 32-byte palette to PPU $3F00
    emit(0xA9, 0x3F, 0x8D, 0x06, 0x20)  # LDA #$3F; STA $2006
    emit(0xA9, 0x00, 0x8D, 0x06, 0x20)  # LDA #$00; STA $2006
    emit(0xA2, 0x00)                    # LDX #$00
    pal_loop = 0xC000 + len(reset_code)
    emit(0xBD, 0x00, 0xC3)              # LDA $C300,X
    emit(0x8D, 0x07, 0x20)              # STA $2007
    emit(0xE8, 0xE0, 0x20)              # INX; CPX #$20
    emit(0xD0, (pal_loop - (0xC000 + len(reset_code) + 2)) & 0xFF)  # BNE pal_loop

    # Fill Nametable $2000 (30 rows x 32 cols): border = tile 1, stars = tile 2
    emit(0xA9, 0x20, 0x8D, 0x06, 0x20)  # PPUADDR = $2000
    emit(0xA9, 0x00, 0x8D, 0x06, 0x20)
    emit(0xA9, 0x00, 0x85, 0x00)        # $00 = row (0..29)
    row_loop = 0xC000 + len(reset_code)
    emit(0xA2, 0x00)                    # X = col (0..31)
    col_loop = 0xC000 + len(reset_code)
    # Check border: row == 0 or row == 29 or col == 0 or col == 31
    # Interior block is 12 bytes (4+2+2+4), is_border is 4 bytes, is_star is 2 bytes
    emit(0xA5, 0x00)                    # LDA row
    emit(0xF0, 24)                      # BEQ is_border (+24)
    emit(0xC9, 0x1D)                    # CMP #29
    emit(0xF0, 20)                      # BEQ is_border (+20)
    emit(0xE0, 0x00)                    # CPX #0
    emit(0xF0, 16)                      # BEQ is_border (+16)
    emit(0xE0, 0x1F)                    # CPX #31
    emit(0xF0, 12)                      # BEQ is_border (+12)
    # Interior (12 bytes): star if ((row + col) & 7) == 0 else empty
    emit(0x8A, 0x18, 0x65, 0x00)        # TXA; CLC; ADC row (4B)
    emit(0x29, 0x07)                    # AND #$07 (2B)
    emit(0xF0, 8)                       # BEQ is_star (+8: skip 4B empty + 4B border) (2B)
    emit(0xA9, 0x00, 0xF0, 6)           # LDA #0; BEQ write_tile (+6: skip 4B border + 2B star) (4B)
    # is_border (4 bytes):
    emit(0xA9, 0x01, 0xD0, 2)           # LDA #1; BNE write_tile (+2: skip 2B star)
    # is_star (2 bytes):
    emit(0xA9, 0x02)                    # LDA #2
    # write_tile:
    emit(0x8D, 0x07, 0x20)              # STA $2007
    emit(0xE8, 0xE0, 0x20)              # INX; CPX #32
    emit(0xD0, (col_loop - (0xC000 + len(reset_code) + 2)) & 0xFF)
    emit(0xE6, 0x00)                    # INC row
    emit(0xA5, 0x00, 0xC9, 0x1E)        # LDA row; CMP #30
    emit(0xD0, (row_loop - (0xC000 + len(reset_code) + 2)) & 0xFF)

    # Clear 64 attribute bytes ($23C0..$23FF) to 0
    emit(0xA2, 0x40, 0xA9, 0x00)        # LDX #64; LDA #0
    attr_loop = 0xC000 + len(reset_code)
    emit(0x8D, 0x07, 0x20, 0xCA)        # STA $2007; DEX
    emit(0xD0, (attr_loop - (0xC000 + len(reset_code) + 2)) & 0xFF)

    # Clear OAM shadow $0200..$02FF to $FF (offscreen)
    emit(0xA2, 0x00, 0xA9, 0xFF)
    oam_clr = 0xC000 + len(reset_code)
    emit(0x9D, 0x00, 0x02, 0xE8)        # STA $0200,X; INX
    emit(0xD0, (oam_clr - (0xC000 + len(reset_code) + 2)) & 0xFF)

    # Sprite 0 (Hero Ship): Y=112, Tile=3, Attr=0, X=120
    emit(0xA9, 112, 0x8D, 0x00, 0x02)
    emit(0xA9, 3,   0x8D, 0x01, 0x02)
    emit(0xA9, 0,   0x8D, 0x02, 0x02)
    emit(0xA9, 120, 0x8D, 0x03, 0x02)

    # Sprite 1 (Bouncing Gem): Y=64, Tile=4, Attr=1, X=180; vel in $12(dx=1), $13(dy=1)
    emit(0xA9, 64,  0x8D, 0x04, 0x02)
    emit(0xA9, 4,   0x8D, 0x05, 0x02)
    emit(0xA9, 1,   0x8D, 0x06, 0x02)
    emit(0xA9, 180, 0x8D, 0x07, 0x02)
    emit(0xA9, 1,   0x85, 0x12)         # gem dx = +1
    emit(0xA9, 1,   0x85, 0x13)         # gem dy = +1

    # Reset scroll ($2005 = 0, 0) and enable PPU + NMI
    emit(0xA9, 0x00, 0x8D, 0x05, 0x20, 0x8D, 0x05, 0x20)
    emit(0xA9, 0x80, 0x8D, 0x00, 0x20)  # PPUCTRL: NMI on
    emit(0xA9, 0x1E, 0x8D, 0x01, 0x20)  # PPUMASK: show BG + sprites

    # Infinite idle loop
    idle_addr = 0xC000 + len(reset_code)
    emit(0x4C, idle_addr & 0xFF, (idle_addr >> 8) & 0xFF)
    put(0xC000, reset_code)

    # $C100: NMI (runs at 60 Hz)
    nmi = bytearray()

    def nemit(*bs):
        nmi.extend(bs)

    # OAM DMA from $0200
    nemit(0xA9, 0x00, 0x8D, 0x03, 0x20)  # OAMADDR = 0
    nemit(0xA9, 0x02, 0x8D, 0x14, 0x40)  # OAMDMA = $02

    # Read Controller 1 ($4016) -> $10 (bit7=A, 6=B, 5=Sel, 4=Start, 3=Up, 2=Dn, 1=Lt, 0=Rt)
    nemit(0xA9, 0x01, 0x8D, 0x16, 0x40)  # strobe high
    nemit(0xA9, 0x00, 0x8D, 0x16, 0x40)  # strobe low
    nemit(0x85, 0x10)                    # $10 = 0
    nemit(0xA2, 0x08)                    # X = 8
    pad_loop = 0xC100 + len(nmi)
    nemit(0xAD, 0x16, 0x40)              # LDA $4016
    nemit(0x4A)                          # LSR A (bit0 -> C)
    nemit(0x26, 0x10)                    # ROL $10
    nemit(0xCA)                          # DEX
    nemit(0xD0, (pad_loop - (0xC100 + len(nmi) + 2)) & 0xFF)

    # Move Hero Sprite ($0200=Y, $0203=X) by 2px per frame
    # Right (bit 0)
    nemit(0xA5, 0x10, 0x29, 0x01, 0xF0, 0x0B)  # AND #$01; BEQ skip (+11)
    nemit(0xAD, 0x03, 0x02, 0xC9, 236, 0xB0, 0x04)  # CMP #236; BCS skip
    nemit(0xEE, 0x03, 0x02)              # INC X
    nemit(0xEE, 0x03, 0x02)              # INC X -> wait: 3+2+2+3+3 = 13 bytes!
    # Let's keep exact branch offsets via small helper:
    nmi.clear()
    nemit(0xA9, 0x00, 0x8D, 0x03, 0x20)
    nemit(0xA9, 0x02, 0x8D, 0x14, 0x40)
    nemit(0xA9, 0x01, 0x8D, 0x16, 0x40)
    nemit(0xA9, 0x00, 0x8D, 0x16, 0x40)
    nemit(0x85, 0x10, 0xA2, 0x08)
    pad_loop = 0xC100 + len(nmi)
    nemit(0xAD, 0x16, 0x40, 0x4A, 0x26, 0x10, 0xCA)
    nemit(0xD0, (pad_loop - (0xC100 + len(nmi) + 2)) & 0xFF)

    def emit_if_bit(mask, body_bytes):
        nemit(0xA5, 0x10, 0x29, mask, 0xF0, len(body_bytes) & 0xFF)
        nmi.extend(body_bytes)

    # Right (bit 0): if X < 236 -> X += 2
    emit_if_bit(0x01, bytes([
        0xAD, 0x03, 0x02, 0xC9, 236, 0xB0, 0x06,
        0xEE, 0x03, 0x02, 0xEE, 0x03, 0x02,
    ]))
    # Left (bit 1): if X > 12 -> X -= 2
    emit_if_bit(0x02, bytes([
        0xAD, 0x03, 0x02, 0xC9, 12, 0x90, 0x06,
        0xCE, 0x03, 0x02, 0xCE, 0x03, 0x02,
    ]))
    # Down (bit 2): if Y < 216 -> Y += 2
    emit_if_bit(0x04, bytes([
        0xAD, 0x00, 0x02, 0xC9, 216, 0xB0, 0x06,
        0xEE, 0x00, 0x02, 0xEE, 0x00, 0x02,
    ]))
    # Up (bit 3): if Y > 12 -> Y -= 2
    emit_if_bit(0x08, bytes([
        0xAD, 0x00, 0x02, 0xC9, 12, 0x90, 0x06,
        0xCE, 0x00, 0x02, 0xCE, 0x00, 0x02,
    ]))
    # A (bit 7): cycle hero palette attr & trigger APU pulse note
    emit_if_bit(0x80, bytes([
        0xAD, 0x02, 0x02, 0x18, 0x69, 0x01, 0x29, 0x03, 0x8D, 0x02, 0x02,
        0xA9, 0x8F, 0x8D, 0x00, 0x40,
        0xA9, 0xA0, 0x8D, 0x02, 0x40,
        0xA9, 0x08, 0x8D, 0x03, 0x40,
    ]))

    # Animate Gem Sprite ($0204=Y, $0207=X) with bounce
    # X += dx ($12)
    nemit(0xAD, 0x07, 0x02, 0x18, 0x65, 0x12, 0x8D, 0x07, 0x02)
    nemit(0xC9, 232, 0x90, 0x04, 0xA9, 0xFF, 0x85, 0x12)  # if X >= 232: dx = -1
    nemit(0xC9, 16,  0xB0, 0x04, 0xA9, 0x01, 0x85, 0x12)  # if X < 16:   dx = +1
    # Y += dy ($13)
    nemit(0xAD, 0x04, 0x02, 0x18, 0x65, 0x13, 0x8D, 0x04, 0x02)
    nemit(0xC9, 212, 0x90, 0x04, 0xA9, 0xFF, 0x85, 0x13)  # if Y >= 212: dy = -1
    nemit(0xC9, 16,  0xB0, 0x04, 0xA9, 0x01, 0x85, 0x13)  # if Y < 16:   dy = +1

    nemit(0x40)  # RTI
    put(0xC100, nmi)

    # 6502 Interrupt Vectors at $FFFA-$FFFF
    put(0xFFFA, bytes([0x00, 0xC1, 0x00, 0xC0, 0x00, 0xC1]))

    # CHR-ROM (8 KiB): 2-bitplane 8x8 tiles
    chr_rom = bytearray(8192)

    def put_tile(idx, rows_2bit):
        base = idx * 16
        for r in range(8):
            p0 = 0
            p1 = 0
            row = rows_2bit[r]
            for c in range(8):
                v = row[c]
                if v & 1:
                    p0 |= (0x80 >> c)
                if v & 2:
                    p1 |= (0x80 >> c)
            chr_rom[base + r] = p0
            chr_rom[base + 8 + r] = p1

    # Tile 1: Brick block
    put_tile(1, [
        [3, 3, 3, 3, 3, 3, 3, 1],
        [3, 2, 2, 2, 2, 2, 2, 1],
        [3, 2, 2, 2, 2, 2, 2, 1],
        [1, 1, 1, 1, 1, 1, 1, 1],
        [2, 2, 2, 1, 3, 2, 2, 2],
        [2, 2, 2, 1, 3, 2, 2, 2],
        [2, 2, 2, 1, 3, 2, 2, 2],
        [1, 1, 1, 1, 1, 1, 1, 1],
    ])
    # Tile 2: Starfield twinkle
    put_tile(2, [
        [0, 0, 0, 0, 0, 0, 0, 0],
        [0, 0, 0, 0, 0, 0, 0, 0],
        [0, 0, 0, 1, 0, 0, 0, 0],
        [0, 0, 1, 3, 1, 0, 0, 0],
        [0, 0, 0, 1, 0, 0, 0, 0],
        [0, 0, 0, 0, 0, 0, 0, 0],
        [0, 0, 0, 0, 0, 0, 0, 0],
        [0, 0, 0, 0, 0, 0, 0, 0],
    ])
    # Tile 3: Hero Starship sprite
    put_tile(3, [
        [0, 0, 0, 2, 2, 0, 0, 0],
        [0, 0, 2, 3, 3, 2, 0, 0],
        [0, 1, 2, 3, 3, 2, 1, 0],
        [1, 1, 2, 2, 2, 2, 1, 1],
        [1, 2, 2, 1, 1, 2, 2, 1],
        [1, 1, 1, 1, 1, 1, 1, 1],
        [0, 3, 0, 1, 1, 0, 3, 0],
        [0, 0, 0, 3, 3, 0, 0, 0],
    ])
    # Tile 4: Collectible Gem sprite
    put_tile(4, [
        [0, 0, 0, 2, 2, 0, 0, 0],
        [0, 0, 2, 3, 2, 2, 0, 0],
        [0, 2, 3, 1, 1, 2, 2, 0],
        [2, 2, 1, 1, 1, 1, 2, 2],
        [2, 1, 1, 1, 1, 1, 1, 2],
        [0, 2, 1, 1, 1, 1, 2, 0],
        [0, 0, 2, 1, 1, 2, 0, 0],
        [0, 0, 0, 2, 2, 0, 0, 0],
    ])

    return bytes(header) + bytes(prg) + bytes(chr_rom)


def build_demo_gb_rom():
    """Build a genuine 32 KiB playable Game Boy DMG cartridge for /ROMS/DEMO.GB.

    Real LR35902 machine code: loads brick & hero tiles into VRAM $8000,
    draws a framed Game Boy arena in BG map $9800, enables VBlank IRQ, and
    reads Joypad $FF00 every frame to move the hero sprite smoothly!
    """
    rom = bytearray(32768)

    # Entry point $0100: NOP; JP $0150
    rom[0x0100:0x0104] = bytes([0x00, 0xC3, 0x50, 0x01])
    # Authentic Nintendo header logo bytes ($0104..$0133)
    logo = bytes([
        0xCE, 0xED, 0x66, 0x66, 0xCC, 0x0D, 0x00, 0x0B,
        0x03, 0x73, 0x00, 0x83, 0x00, 0x0C, 0x00, 0x0D,
        0x00, 0x08, 0x11, 0x1F, 0x88, 0x89, 0x00, 0x0E,
        0xDC, 0xCC, 0x6E, 0xE6, 0xDD, 0xDD, 0xD9, 0x99,
        0xBB, 0xBB, 0x67, 0x63, 0x6E, 0x0E, 0xEC, 0xCC,
        0xDD, 0xDC, 0x99, 0x9F, 0xBB, 0xB9, 0x33, 0x3E,
    ])
    rom[0x0104:0x0134] = logo
    rom[0x0134:0x0143] = b"SURFACE GB DEMO".ljust(15, b"\x00")
    # Header checksum at $014D
    csum = 0
    for b in rom[0x0134:0x014D]:
        csum = (csum - b - 1) & 0xFF
    rom[0x014D] = csum

    # Tile data at $0300 (3 tiles x 16 bytes = 48 bytes)
    def gb_tile(rows):
        out = bytearray(16)
        for r in range(8):
            lo = 0
            hi = 0
            for c in range(8):
                v = rows[r][c]
                if v & 1:
                    lo |= (0x80 >> c)
                if v & 2:
                    hi |= (0x80 >> c)
            out[r * 2] = lo
            out[r * 2 + 1] = hi
        return bytes(out)

    t0 = gb_tile([[0] * 8 for _ in range(8)])
    t1 = gb_tile([
        [3, 3, 3, 3, 3, 3, 3, 2],
        [3, 1, 1, 1, 1, 1, 1, 2],
        [3, 1, 2, 2, 2, 2, 1, 2],
        [2, 2, 2, 2, 2, 2, 2, 2],
        [1, 1, 2, 3, 1, 1, 1, 2],
        [1, 1, 2, 3, 1, 1, 1, 2],
        [1, 1, 2, 3, 1, 1, 1, 2],
        [2, 2, 2, 2, 2, 2, 2, 2],
    ])
    t2 = gb_tile([
        [0, 0, 3, 3, 3, 3, 0, 0],
        [0, 3, 2, 2, 2, 2, 3, 0],
        [3, 2, 3, 1, 1, 3, 2, 3],
        [3, 2, 1, 1, 1, 1, 2, 3],
        [3, 2, 1, 3, 3, 1, 2, 3],
        [3, 2, 2, 2, 2, 2, 2, 3],
        [0, 3, 1, 3, 3, 1, 3, 0],
        [0, 0, 3, 0, 0, 3, 0, 0],
    ])
    rom[0x0300:0x0330] = t0 + t1 + t2

    # VBlank ISR at $0040: JP $0200
    rom[0x0040:0x0043] = bytes([0xC3, 0x00, 0x02])

    # Main init at $0150
    c = bytearray()
    c += bytes([0xF3])                    # DI
    c += bytes([0x31, 0xFE, 0xFF])        # LD SP, $FFFE
    # Copy 48 bytes of tiles from $0300 to VRAM $8000
    c += bytes([0x21, 0x00, 0x03])        # LD HL, $0300
    c += bytes([0x11, 0x00, 0x80])        # LD DE, $8000
    c += bytes([0x06, 48])                # LD B, 48
    loop1 = 0x0150 + len(c)
    c += bytes([0x2A, 0x12, 0x13, 0x05])  # LD A,(HL+); LD (DE),A; INC DE; DEC B
    c += bytes([0x20, (loop1 - (0x0150 + len(c) + 2)) & 0xFF])

    # Clear BG map $9800 (32x18 = 576 bytes) to 0, then draw border row 0 & 17 = tile 1
    c += bytes([0x21, 0x00, 0x98])        # LD HL, $9800
    c += bytes([0x01, 0x40, 0x02])        # LD BC, 576
    loop2 = 0x0150 + len(c)
    c += bytes([0x3E, 0x00, 0x22, 0x0B])  # LD A,0; LD (HL+),A; DEC BC
    c += bytes([0x78, 0xB1])              # LD A,B; OR C
    c += bytes([0x20, (loop2 - (0x0150 + len(c) + 2)) & 0xFF])

    # Top border (20 tiles at $9800)
    c += bytes([0x21, 0x00, 0x98, 0x06, 20, 0x3E, 0x01])
    lt = 0x0150 + len(c)
    c += bytes([0x22, 0x05, 0x20, (lt - (0x0150 + len(c) + 4)) & 0xFF])
    # Bottom border (20 tiles at $9800 + 17*32 = $9A20)
    c += bytes([0x21, 0x20, 0x9A, 0x06, 20, 0x3E, 0x01])
    lb = 0x0150 + len(c)
    c += bytes([0x22, 0x05, 0x20, (lb - (0x0150 + len(c) + 4)) & 0xFF])

    # Init Hero Sprite 0 in OAM $FE00: Y=80, X=84, Tile=2, Attr=0
    c += bytes([0x3E, 80, 0xEA, 0x00, 0xFE])
    c += bytes([0x3E, 84, 0xEA, 0x01, 0xFE])
    c += bytes([0x3E, 2,  0xEA, 0x02, 0xFE])
    c += bytes([0x3E, 0,  0xEA, 0x03, 0xFE])

    # Set Palettes & LCDC ($93 = LCD on, BG on, Sprites on, unsigned tiles $8000)
    c += bytes([0x3E, 0xE4, 0xE0, 0x47])  # BGP = 11 10 01 00
    c += bytes([0x3E, 0xE4, 0xE0, 0x48])  # OBP0 = 11 10 01 00
    c += bytes([0x3E, 0x93, 0xE0, 0x40])  # LCDC = $93
    c += bytes([0x3E, 0x01, 0xE0, 0xFF])  # IE = VBlank
    c += bytes([0xFB])                    # EI
    idle = 0x0150 + len(c)
    c += bytes([0x76, 0xC3, idle & 0xFF, (idle >> 8) & 0xFF])  # HALT; JP idle
    rom[0x0150:0x0150 + len(c)] = c

    # VBlank Handler at $0200: read Joypad D-pad ($FF00 with bit4=0) & move sprite 0
    v = bytearray()
    v += bytes([0x3E, 0x20, 0xE0, 0x00])  # select D-pad (P14=0, P15=1)
    v += bytes([0xF0, 0x00, 0x47])        # LD A,($FF00); LD B,A (active-low: b0=R,b1=L,b2=U,b3=D)
    # Right (bit 0 == 0): inc X ($FE01)
    v += bytes([0xCB, 0x40, 0x20, 0x07])  # BIT 0,B; JR NZ,+7
    v += bytes([0xFA, 0x01, 0xFE, 0x3C, 0xEA, 0x01, 0xFE])
    # Left (bit 1 == 0): dec X ($FE01)
    v += bytes([0xCB, 0x48, 0x20, 0x07])  # BIT 1,B; JR NZ,+7
    v += bytes([0xFA, 0x01, 0xFE, 0x3D, 0xEA, 0x01, 0xFE])
    # Up (bit 2 == 0): dec Y ($FE00)
    v += bytes([0xCB, 0x50, 0x20, 0x07])  # BIT 2,B; JR NZ,+7
    v += bytes([0xFA, 0x00, 0xFE, 0x3D, 0xEA, 0x00, 0xFE])
    # Down (bit 3 == 0): inc Y ($FE00)
    v += bytes([0xCB, 0x58, 0x20, 0x07])  # BIT 3,B; JR NZ,+7
    v += bytes([0xFA, 0x00, 0xFE, 0x3C, 0xEA, 0x00, 0xFE])
    v += bytes([0xD9])                    # RETI
    rom[0x0200:0x0200 + len(v)] = v
    return bytes(rom)


def optimal_fat32_cluster_bytes(size_bytes):
    """Pick the largest legal power-of-two FAT32 cluster size (>= 65525 clusters)
    so UEFI Fat.efi scans a compact FAT table instead of thousands of 512B sectors."""
    for cb in (4096, 2048, 1024, 512):
        # Leave headroom for reserved sectors + 2 FAT copies
        if (size_bytes // cb) >= 67500:
            return cb
    return 512


def build_usb_files_zip(zip_path, loader, kernel, modules, platform=DEFAULT_PLATFORM,
                        firmware_dir=None, wifi_ssid="", wifi_pass="",
                        bootapp=None, fastboot_bcd=None):
    """Build a tiny (~1.5 MiB) ready-to-extract FAT32 USB ZIP (just like BMR and
    Tegra Jailbreak USB — zero raw GPT .img mismatch!). Format any USB drive as
    FAT32 in Windows and extract this ZIP straight to the USB root."""
    soc = PLATFORMS[platform]
    fw_dir = Path(firmware_dir) if firmware_dir else (ROOT / ".firmware")
    ssid = wifi_ssid.strip()
    pw = wifi_pass
    if not ssid and (fw_dir / "wifi.cfg").exists():
        for line in (fw_dir / "wifi.cfg").read_text(encoding="utf-8", errors="ignore").splitlines():
            if line.startswith("ssid="):
                ssid = line[5:].strip()
            elif line.startswith("pass="):
                pw = line[5:].strip()

    with zipfile.ZipFile(zip_path, "w", compression=zipfile.ZIP_DEFLATED) as zf:
        zf.writestr("EFI/BOOT/BOOTARM.EFI", loader)
        zf.writestr("EFI/SRTOS/BOOTARM.EFI", loader)
        if bootapp:
            zf.writestr("EFI/SRTOS/BOOTAPP.EFI", bootapp)
        zf.writestr("EFI/Microsoft/Boot/bootmgfw.efi", loader)
        zf.writestr("bootmgr.efi", loader)
        zf.writestr("SRTOS/KERNEL.ELF", kernel)
        if fastboot_bcd:
            zf.writestr("SRTOS/FASTBOOT.BCD", fastboot_bcd)
        zf.writestr("SRTOS/BOOT.CFG", boot_cfg(platform).encode("utf-8"))
        zf.writestr("SRTOS/PLATFORM", ("%s\n%s\n%s\n%s\n" % (
            platform, soc["board"], soc["soc"], soc["cpu"])).encode("utf-8"))
        zf.writestr("SRTOS/DEFAULT", b"srtos".ljust(16, b"\x00"))
        zf.writestr("SRTOS/VERSION", ("SurfaceRT_OS 4.3.0 (True 3s BootApp FastBoot + Wi-Fi + MCLK Audio)\n"
                                      "built %s\n" % time.strftime("%Y-%m-%d %H:%M:%S")).encode("utf-8"))
        if ssid:
            zf.writestr("SRTOS/WIFI.CFG", ("ssid=%s\npass=%s\n" % (ssid, pw)).encode("utf-8"))
        zf.writestr("ROMS/README.TXT", (
            "SurfaceRT_OS /ROMS Game Cartridge Directory\r\n"
            "Drop .NES, .GB, .GBC, .CH8, .ROM, .SMD, .MD files here!\r\n"
        ).encode("utf-8"))
        zf.writestr("ROMS/DEMO.NES", build_demo_nes_rom())
        zf.writestr("ROMS/DEMO.GB", build_demo_gb_rom())
        zf.writestr("ROMS/SAVES/README.TXT", b"Instant Save States directory\r\n")
        for name, data in modules.items():
            zf.writestr("SERVICES/%s" % name, data)
        if fw_dir.is_dir():
            for fname in ("sd8897.bin", "88w8797.bin"):
                p = fw_dir / fname
                if p.is_file() and p.stat().st_size >= 1024:
                    zf.writestr("FIRMWARE/%s" % fname.upper(), p.read_bytes())
        for helper in ("SurfaceRT_OS-BootMaker.cmd", "make-bcd-fastboot.cmd"):
            hp = ROOT / "tools" / "usb" / helper
            if hp.is_file():
                zf.writestr(helper, hp.read_bytes())
    return zip_path


def build_esp(build_dir, size, loader, kernel, modules, platform=DEFAULT_PLATFORM,
              firmware_dir=None, wifi_ssid="", wifi_pass=""):
    fs = fat32.Fat32Builder(size, cluster_bytes=optimal_fat32_cluster_bytes(size),
                            label="SRTOSESP")
    fs.mkdir("/EFI/BOOT")
    fs.add_file("/EFI/BOOT/BOOTARM.EFI", loader)
    fs.mkdir("/EFI/SRTOS")
    fs.add_file("/EFI/SRTOS/BOOTARM.EFI", loader)
    fs.mkdir("/EFI/MICROSOFT/BOOT")
    fs.add_file("/EFI/MICROSOFT/BOOT/BOOTMGFW.EFI", loader)
    fs.add_file("/BOOTMGR.EFI", loader)
    fs.mkdir("/SRTOS")
    fs.add_file("/SRTOS/KERNEL.ELF", kernel)
    fs.add_file("/SRTOS/BOOT.CFG", boot_cfg(platform).encode())
    soc = PLATFORMS[platform]
    fs.add_file("/SRTOS/PLATFORM",
                ("%s\n%s\n%s\n%s\n" %
                 (platform, soc["board"], soc["soc"], soc["cpu"])).encode())
    fs.add_file("/SRTOS/DEFAULT", b"srtos".ljust(16, b"\x00"))
    fs.add_file("/SRTOS/VERSION", ("SurfaceRT_OS 4.3.0 (True 3s BootApp FastBoot + Wi-Fi + MCLK Audio)\n"
                                   "built %s\n" % time.strftime("%Y-%m-%d %H:%M:%S")
                                   ).encode())

    # Always create /ROMS & /ROMS/SAVES for user game cartridges (.nes, .gb, .gbc, .rom, .ch8, .smd, .md)
    fs.mkdir("/ROMS")
    fs.mkdir("/ROMS/SAVES")
    fs.add_file("/ROMS/README.TXT", (
        "SurfaceRT_OS v4.0 /ROMS Game Cartridge Directory\r\n"
        "================================================\r\n"
        "Copy retro game ROMs here (or beam wirelessly with rom_drop.py!)\r\n"
        "\r\n"
        "Supported formats:\r\n"
        "  - .NES       : Nintendo NES (6502 + PPU, Mapper 0/2/3 + Save/Load + 2X)\r\n"
        "  - .GB / .GBC : Nintendo Game Boy (LR35902 + 160x144 LCD + 3 Palettes)\r\n"
        "  - .CH8       : CHIP-8 classic arcade ROMs\r\n"
        "  - .SMD / .MD : Sega Genesis / Mega Drive cartridge inspector\r\n"
        "\r\n"
        "Open 'RetroEmu' on the Home Screen (or tap any ROM in WinSuite)\r\n"
        "to play in Portrait Gamepad or Fullscreen mode with Touch/USB Pad.\r\n"
    ).encode("utf-8"))
    fs.add_file("/ROMS/DEMO.NES", build_demo_nes_rom())
    fs.add_file("/ROMS/DEMO.GB", build_demo_gb_rom())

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
                 "restore-windows-boot.cmd", "SurfaceRT_OS-BootMaker.cmd",
                 "bootmaker.ps1", "make-bcd-fastboot.cmd",
                 "make-bcd-fastboot.ps1", "verify_stick.py",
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
    ap.add_argument("--esp-size", type=int, default=70 * MIB)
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
    bootapp_path = os.path.join(args.build_dir, "boot", "BOOTAPP.EFI")
    kernel_path = os.path.join(args.build_dir, "kernel", "KERNEL.ELF")
    if not os.path.exists(loader_path) or not os.path.exists(kernel_path):
        print("mkimage: build output missing; run make first", file=sys.stderr)
        return 1

    with open(loader_path, "rb") as f:
        loader = f.read()
    bootapp = None
    if os.path.exists(bootapp_path):
        with open(bootapp_path, "rb") as f:
            bootapp = f.read()
    fastboot_bcd = mkbcd.build_fastboot_bcd()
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

    install_fs = fat32.Fat32Builder(install_sectors * SECTOR,
                                    cluster_bytes=optimal_fat32_cluster_bytes(install_sectors * SECTOR),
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
        "FASTBOOT.BCD": fastboot_bcd,
    }
    if bootapp:
        outputs["BOOTAPP.EFI"] = bootapp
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

    zip_out = os.path.join(args.out, "SurfaceRT_OS-USB-FILES.zip")
    build_usb_files_zip(zip_out, loader, kernel, modules, args.platform,
                        firmware_dir=args.firmware_dir,
                        wifi_ssid=args.wifi_ssid, wifi_pass=args.wifi_pass,
                        bootapp=bootapp, fastboot_bcd=fastboot_bcd)
    print("  %-18s %10d bytes" % ("USB-FILES.zip", os.path.getsize(zip_out)))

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
