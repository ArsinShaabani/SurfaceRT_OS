using System;
using System.IO;

namespace Surface2Hub
{
    /// <summary>
    /// Full Sega Genesis / Mega Drive (.md, .gen, .smd, .bin) 16-bit Emulator Core:
    ///   - Motorola 68000 (M68K) 16/32-bit CPU (all 16 opcode groups, all 12 EA modes, Level 4/6 IRQs)
    ///   - Sega 315-5313 VDP (H40 320x224 & H32 256x224, Plane A/B, Window, H/V Scroll, 80 Sprites, 64x 9-bit CRAM, DMA/Fill/Copy)
    ///   - Auto .SMD Copier De-interleaver + SSF2 Banking + Battery SRAM
    ///   - 3-Button / 6-Button Joypad I/O + SN76489 PSG Audio Synthesizer
    /// </summary>
    public class GenesisCore : IRetroCore
    {
        public string SystemName { get { return "Sega Genesis / Mega Drive"; } }
        public string CoreDetails
        {
            get
            {
                return string.Format("M68K + 315-5313 VDP • {0}KB{1}",
                    _rom.Length / 1024, _wasSmd ? " (SMD)" : "");
            }
        }
        public int Width { get { return 320; } }
        public int Height { get { return 224; } }
        public uint[] Framebuffer { get { return _fb; } }

        private readonly uint[] _fb = new uint[320 * 224];
        private readonly byte[] _linePrio = new byte[320]; // 0=backdrop, 1=low BG, 2=high BG, 3=sprite drawn

        private byte[] _rom = new byte[65536];
        private int _romMask = 0xFFFF;
        private bool _wasSmd = false;
        private readonly byte[] _ram = new byte[65536];    // 64KB Main 68K RAM ($E00000-$FFFFFF)
        private readonly byte[] _z80Ram = new byte[8192];  // 8KB Z80 RAM ($A00000-$A01FFF)
        private readonly byte[] _sram = new byte[65536];   // 64KB Cartridge Battery SRAM
        private bool _sramEnabled = false;
        private readonly int[] _ssfBank = { 0, 1, 2, 3, 4, 5, 6, 7 };

        // M68K CPU Registers
        private readonly uint[] _d = new uint[8];
        private readonly uint[] _a = new uint[8];
        private uint _usp, _ssp, _pc;
        private ushort _sr;
        private bool _stopped;

        // SR flag bits
        private const ushort SR_C = 0x0001;
        private const ushort SR_V = 0x0002;
        private const ushort SR_Z = 0x0004;
        private const ushort SR_N = 0x0008;
        private const ushort SR_X = 0x0010;
        private const ushort SR_S = 0x2000;

        // I/O & Z80 bus
        private byte _ioData1 = 0x7F, _ioCtrl1 = 0x00;
        private byte _ioData2 = 0x7F, _ioCtrl2 = 0x00;
        private bool _z80BusReq = false;
        private bool _z80Reset = true;
        private int _joyMask = 0;
        private int _joyThCounter = 0;
        private int _joyThTimeout = 0;

        // VDP 315-5313 State
        private readonly byte[] _vram = new byte[65536];
        private readonly ushort[] _cram = new ushort[64];
        private readonly uint[] _cramRgb = new uint[64];
        private readonly ushort[] _vsram = new ushort[40];
        private readonly byte[] _vdpReg = new byte[24];
        private byte _vdpCode = 0;
        private ushort _vdpAddr = 0;
        private bool _vdpPending = false;
        private ushort _vdpFirstWord = 0;
        private bool _vdpDmaFillPending = false;
        private ushort _vdpStatus = 0x3400; // FIFO empty
        private int _vdpLine = 0;
        private int _hIntCounter = 0;
        private bool _hIntPending = false;
        private bool _vIntPending = false;
        private int _lineCycles = 0;

        // SN76489 PSG Sound
        private readonly int[] _psgTone = { 1, 1, 1, 1 };
        private readonly int[] _psgVol = { 15, 15, 15, 15 };
        private int _psgLatchCh = 0;
        private bool _psgLatchVol = false;
        private readonly double[] _psgPhase = new double[3];
        private uint _psgLfsr = 0x8000;

        // 3-bit Genesis color level -> 8-bit RGB
        private static readonly byte[] CramLut = { 0, 36, 73, 109, 146, 182, 219, 255 };

        public static byte[] DeinterleaveSmdIfNeeded(byte[] raw, out bool wasSmd)
        {
            wasSmd = false;
            if (raw == null || raw.Length < 16384) return raw;
            bool smdMagic = (raw.Length % 16384 == 512) &&
                            ((raw[8] == 0xAA && raw[9] == 0xBB) ||
                             !(raw[0x100] == 'S' && raw[0x101] == 'E' && raw[0x102] == 'G' && raw[0x103] == 'A'));
            if (!smdMagic) return raw;

            wasSmd = true;
            int dataLen = raw.Length - 512;
            int blocks = dataLen / 16384;
            byte[] dst = new byte[blocks * 16384];
            for (int b = 0; b < blocks; b++)
            {
                int srcOff = 512 + b * 16384;
                int dstOff = b * 16384;
                for (int i = 0; i < 8192; i++)
                {
                    dst[dstOff + i * 2 + 1] = raw[srcOff + i];
                    dst[dstOff + i * 2] = raw[srcOff + 8192 + i];
                }
            }
            return dst;
        }

        public bool LoadRom(byte[] rom, string name)
        {
            if (rom == null || rom.Length < 512) return false;
            byte[] clean = DeinterleaveSmdIfNeeded(rom, out _wasSmd);
            // Pad to next power-of-two (min 64KB) or exact multiple of 64KB
            int sz = clean.Length;
            int padded = ((sz + 65535) / 65536) * 65536;
            if (padded < 65536) padded = 65536;
            _rom = new byte[padded];
            Buffer.BlockCopy(clean, 0, _rom, 0, sz);
            _romMask = padded - 1;
            Reset();
            return true;
        }

        public void Reset()
        {
            Array.Clear(_ram, 0, _ram.Length);
            Array.Clear(_z80Ram, 0, _z80Ram.Length);
            Array.Clear(_vram, 0, _vram.Length);
            Array.Clear(_cram, 0, _cram.Length);
            Array.Clear(_cramRgb, 0, _cramRgb.Length);
            Array.Clear(_vsram, 0, _vsram.Length);
            Array.Clear(_vdpReg, 0, _vdpReg.Length);
            Array.Clear(_d, 0, 8);
            Array.Clear(_a, 0, 8);
            for (int i = 0; i < 8; i++) _ssfBank[i] = i;
            for (int i = 0; i < 64; i++) _cramRgb[i] = 0xFF000000u;

            _sramEnabled = false;
            _ioData1 = 0x7F; _ioCtrl1 = 0x00;
            _ioData2 = 0x7F; _ioCtrl2 = 0x00;
            _z80BusReq = false; _z80Reset = true;
            _vdpCode = 0; _vdpAddr = 0; _vdpPending = false; _vdpDmaFillPending = false;
            _vdpStatus = 0x3400;
            _vdpLine = 0; _hIntCounter = 0; _hIntPending = false; _vIntPending = false;
            _stopped = false;
            for (int i = 0; i < 4; i++) { _psgTone[i] = 1; _psgVol[i] = 15; }

            // 68000 reset vectors from ROM $000000 (SSP) and $000004 (PC)
            _sr = 0x2700; // Supervisor mode, IRQ mask = 7
            _usp = 0;
            _ssp = Read32(0x000000);
            _a[7] = _ssp;
            _pc = Read32(0x000004);
        }

        public byte[] GetBatteryRam() { return (byte[])_sram.Clone(); }
        public void LoadBatteryRam(byte[] ram)
        {
            if (ram != null && ram.Length > 0)
                Buffer.BlockCopy(ram, 0, _sram, 0, Math.Min(ram.Length, _sram.Length));
        }

        // ==================== MEMORY BUS ====================

        private byte ReadRom8(uint addr)
        {
            if (_sramEnabled && addr >= 0x200000 && addr < 0x400000)
                return _sram[(addr >> 1) & 0xFFFF];
            if (_rom.Length > 0x400000)
            {
                int slot = (int)((addr >> 19) & 7);
                uint mapped = ((uint)_ssfBank[slot] << 19) | (addr & 0x7FFFF);
                return mapped < (uint)_rom.Length ? _rom[mapped] : (byte)0xFF;
            }
            if (addr < (uint)_rom.Length) return _rom[addr];
            return _rom[addr & (uint)_romMask];
        }

        private byte Read8(uint addr)
        {
            addr &= 0x00FFFFFF;
            if (addr < 0x400000) return ReadRom8(addr);
            if (addr >= 0xE00000) return _ram[addr & 0xFFFF];

            if (addr >= 0xA00000 && addr < 0xA10000)
            {
                uint za = addr & 0xFFFF;
                if (za < 0x4000) return _z80Ram[za & 0x1FFF];
                if (za >= 0x4000 && za <= 0x4003) return 0x00; // YM2612 always ready
                return 0xFF;
            }

            if (addr >= 0xA10000 && addr < 0xA10020)
                return ReadIo(addr & 0x1F);

            if (addr == 0xA11100) return _z80BusReq && !_z80Reset ? (byte)0x00 : (byte)0x01;
            if (addr == 0xA11101) return 0x00;

            if (addr >= 0xC00000 && addr < 0xE00000)
            {
                uint va = addr & 0x1F;
                if (va == 0 || va == 2) return (byte)(VdpReadData() >> 8);
                if (va == 1 || va == 3) return (byte)(VdpReadData() & 0xFF);
                if (va == 4 || va == 6) return (byte)(VdpReadStatus() >> 8);
                if (va == 5 || va == 7) return (byte)(VdpReadStatus() & 0xFF);
                if (va == 8 || va == 10 || va == 12 || va == 14) return (byte)(VdpReadHv() >> 8);
                if (va == 9 || va == 11 || va == 13 || va == 15) return (byte)(VdpReadHv() & 0xFF);
            }
            return 0xFF;
        }

        private ushort Read16(uint addr)
        {
            addr &= 0x00FFFFFF;
            if (addr < 0x400000 && !_sramEnabled && _rom.Length <= 0x400000)
            {
                uint a0 = addr < (uint)_rom.Length ? addr : (addr & (uint)_romMask);
                uint a1 = (addr + 1) < (uint)_rom.Length ? (addr + 1) : ((addr + 1) & (uint)_romMask);
                return (ushort)((_rom[a0] << 8) | _rom[a1]);
            }
            if (addr >= 0xE00000)
            {
                uint o = addr & 0xFFFF;
                return (ushort)((_ram[o] << 8) | _ram[(o + 1) & 0xFFFF]);
            }
            if (addr >= 0xC00000 && addr < 0xE00000)
            {
                uint va = addr & 0x1E;
                if (va == 0 || va == 2) return VdpReadData();
                if (va == 4 || va == 6) return VdpReadStatus();
                if (va >= 8 && va <= 14) return VdpReadHv();
            }
            if (addr == 0xA11100) return (_z80BusReq && !_z80Reset) ? (ushort)0x0000 : (ushort)0x0100;
            return (ushort)((Read8(addr) << 8) | Read8(addr + 1));
        }

        private uint Read32(uint addr)
        {
            return ((uint)Read16(addr) << 16) | Read16(addr + 2);
        }

        private void Write8(uint addr, byte val)
        {
            addr &= 0x00FFFFFF;
            if (addr >= 0xE00000) { _ram[addr & 0xFFFF] = val; return; }
            if (addr >= 0x200000 && addr < 0x400000 && _sramEnabled)
            {
                _sram[(addr >> 1) & 0xFFFF] = val;
                return;
            }
            if (addr >= 0xA00000 && addr < 0xA10000)
            {
                uint za = addr & 0xFFFF;
                if (za < 0x4000) _z80Ram[za & 0x1FFF] = val;
                else if (za == 0x7F11) WritePsg(val);
                return;
            }
            if (addr >= 0xA10000 && addr < 0xA10020) { WriteIo(addr & 0x1F, val); return; }
            if (addr == 0xA11100) { _z80BusReq = (val & 1) != 0; return; }
            if (addr == 0xA11200) { _z80Reset = (val & 1) == 0; return; }
            if (addr == 0xA130F1) { _sramEnabled = (val & 1) != 0; return; }
            if (addr >= 0xA130F3 && addr <= 0xA130FF && (addr & 1) == 1)
            {
                int slot = (int)((addr - 0xA130F1) >> 1);
                if (slot >= 1 && slot <= 7) _ssfBank[slot] = val & 0x3F;
                return;
            }
            if (addr >= 0xC00000 && addr < 0xE00000)
            {
                uint va = addr & 0x1F;
                if (va == 0x11 || va == 0x13 || va == 0x15 || va == 0x17) { WritePsg(val); return; }
                ushort w = (ushort)((val << 8) | val);
                if (va < 4) VdpWriteData(w);
                else if (va < 8) VdpWriteCtrl(w);
            }
        }

        private void Write16(uint addr, ushort val)
        {
            addr &= 0x00FFFFFF;
            if (addr >= 0xE00000)
            {
                uint o = addr & 0xFFFF;
                _ram[o] = (byte)(val >> 8);
                _ram[(o + 1) & 0xFFFF] = (byte)(val & 0xFF);
                return;
            }
            if (addr >= 0xC00000 && addr < 0xE00000)
            {
                uint va = addr & 0x1E;
                if (va == 0 || va == 2) { VdpWriteData(val); return; }
                if (va == 4 || va == 6) { VdpWriteCtrl(val); return; }
                if (va == 0x10 || va == 0x12) { WritePsg((byte)(val & 0xFF)); return; }
                return;
            }
            if (addr == 0xA11100) { _z80BusReq = (val & 0x0100) != 0; return; }
            if (addr == 0xA11200) { _z80Reset = (val & 0x0100) == 0; return; }
            Write8(addr, (byte)(val >> 8));
            Write8(addr + 1, (byte)(val & 0xFF));
        }

        private void Write32(uint addr, uint val)
        {
            Write16(addr, (ushort)(val >> 16));
            Write16(addr + 2, (ushort)(val & 0xFFFF));
        }

        // ==================== JOYPAD I/O ====================

        private byte ReadIo(uint reg)
        {
            switch (reg & 0x1E)
            {
                case 0x00: return 0xA0; // Version: Overseas (USA), NTSC 60Hz, no expansion
                case 0x02: return ReadPad1();
                case 0x04: return 0x7F; // Pad 2 idle
                case 0x06: return 0x7F;
                case 0x08: return _ioCtrl1;
                case 0x0A: return _ioCtrl2;
                default: return 0x00;
            }
        }

        private void WriteIo(uint reg, byte val)
        {
            switch (reg & 0x1E)
            {
                case 0x02:
                    bool prevTh = (_ioData1 & 0x40) != 0;
                    bool nextTh = (val & 0x40) != 0;
                    if (!prevTh && nextTh) { _joyThCounter++; _joyThTimeout = 25; }
                    _ioData1 = val;
                    break;
                case 0x04: _ioData2 = val; break;
                case 0x08: _ioCtrl1 = val; break;
                case 0x0A: _ioCtrl2 = val; break;
            }
        }

        private byte ReadPad1()
        {
            // Active-low Sega Genesis 3-button / 6-button protocol
            bool th = (_ioData1 & 0x40) != 0 || (_ioCtrl1 & 0x40) == 0;
            byte b = (byte)(th ? 0x7F : 0x3F);

            bool up = (_joyMask & UsbGamepad.BTN_UP) != 0;
            bool dn = (_joyMask & UsbGamepad.BTN_DOWN) != 0;
            bool lt = (_joyMask & UsbGamepad.BTN_LEFT) != 0;
            bool rt = (_joyMask & UsbGamepad.BTN_RIGHT) != 0;
            bool btnA = (_joyMask & UsbGamepad.BTN_A) != 0;       // Genesis B (Jump/Fire)
            bool btnB = (_joyMask & UsbGamepad.BTN_B) != 0;       // Genesis A (Action)
            bool btnC = (_joyMask & UsbGamepad.BTN_SELECT) != 0;  // Genesis C
            bool start = (_joyMask & UsbGamepad.BTN_START) != 0;

            if (th)
            {
                // TH = 1: bit0=Up, bit1=Down, bit2=Left, bit3=Right, bit4=B, bit5=C
                if (up) b &= unchecked((byte)~0x01);
                if (dn) b &= unchecked((byte)~0x02);
                if (lt) b &= unchecked((byte)~0x04);
                if (rt) b &= unchecked((byte)~0x08);
                if (btnA) b &= unchecked((byte)~0x10);
                if (btnC) b &= unchecked((byte)~0x20);
            }
            else
            {
                // TH = 0: bit0=Up, bit1=Down, bit2=0, bit3=0, bit4=A, bit5=Start
                b &= unchecked((byte)~0x0C);
                if (up) b &= unchecked((byte)~0x01);
                if (dn) b &= unchecked((byte)~0x02);
                if (btnB) b &= unchecked((byte)~0x10);
                if (start) b &= unchecked((byte)~0x20);
            }
            return (byte)((b & ~_ioCtrl1) | (_ioData1 & _ioCtrl1));
        }

        // ==================== SEGA 315-5313 VDP ====================

        private void UpdateCramColor(int idx, ushort raw)
        {
            _cram[idx] = raw;
            int r = (raw >> 1) & 7;
            int g = (raw >> 5) & 7;
            int b = (raw >> 9) & 7;
            _cramRgb[idx] = 0xFF000000u | ((uint)CramLut[r] << 16) | ((uint)CramLut[g] << 8) | CramLut[b];
        }

        private ushort VdpReadStatus()
        {
            _vdpPending = false;
            ushort st = _vdpStatus;
            st |= 0x3400; // FIFO empty (bit 9)
            if (_vdpLine >= 224 || (_vdpReg[1] & 0x40) == 0) st |= 0x0008; // VBLANK
            if (_lineCycles >= 380) st |= 0x0004; // HBLANK
            if (_vIntPending) st |= 0x0080;
            _vdpStatus &= 0xFF1F; // clear sprite overflow/collision after read
            return st;
        }

        private ushort VdpReadHv()
        {
            int v = _vdpLine > 234 ? (_vdpLine - 6) : _vdpLine;
            int h = (_lineCycles * 210 / 488) & 0xFF;
            return (ushort)(((v & 0xFF) << 8) | (h & 0xFF));
        }

        private ushort VdpReadData()
        {
            _vdpPending = false;
            ushort res = 0;
            int target = _vdpCode & 0x0F;
            if (target == 0) // VRAM read
            {
                int a = _vdpAddr & 0xFFFE;
                res = (ushort)((_vram[a] << 8) | _vram[a + 1]);
            }
            else if (target == 8) // CRAM read
            {
                res = _cram[(_vdpAddr >> 1) & 63];
            }
            else if (target == 4) // VSRAM read
            {
                int idx = (_vdpAddr >> 1) & 63;
                res = idx < 40 ? _vsram[idx] : (ushort)0;
            }
            _vdpAddr = (ushort)(_vdpAddr + _vdpReg[15]);
            return res;
        }

        private void VdpWriteData(ushort val)
        {
            _vdpPending = false;
            int target = _vdpCode & 0x0F;
            if (target == 1) // VRAM write
            {
                if ((_vdpAddr & 1) != 0)
                    val = (ushort)((val >> 8) | (val << 8));
                int a = _vdpAddr & 0xFFFE;
                _vram[a] = (byte)(val >> 8);
                _vram[a + 1] = (byte)(val & 0xFF);
            }
            else if (target == 3) // CRAM write
            {
                UpdateCramColor((_vdpAddr >> 1) & 63, val);
            }
            else if (target == 5) // VSRAM write
            {
                int idx = (_vdpAddr >> 1) & 63;
                if (idx < 40) _vsram[idx] = (ushort)(val & 0x03FF);
            }

            if (_vdpDmaFillPending)
            {
                _vdpDmaFillPending = false;
                RunDmaFill((byte)(val >> 8));
                return;
            }

            _vdpAddr = (ushort)(_vdpAddr + _vdpReg[15]);
        }

        private void VdpWriteCtrl(ushort val)
        {
            if (!_vdpPending)
            {
                if ((val & 0xC000) == 0x8000)
                {
                    int reg = (val >> 8) & 0x1F;
                    if (reg < 24) _vdpReg[reg] = (byte)(val & 0xFF);
                    _vdpCode = 0;
                    return;
                }
                _vdpFirstWord = val;
                _vdpAddr = (ushort)((_vdpAddr & 0xC000) | (val & 0x3FFF));
                _vdpCode = (byte)((_vdpCode & 0x3C) | ((val >> 14) & 3));
                _vdpPending = true;
            }
            else
            {
                _vdpPending = false;
                _vdpAddr = (ushort)((_vdpAddr & 0x3FFF) | ((val & 3) << 14));
                _vdpCode = (byte)((_vdpCode & 3) | ((val >> 2) & 0x3C));

                if ((_vdpCode & 0x20) != 0 && (_vdpReg[1] & 0x10) != 0)
                    StartDma();
            }
        }

        private void StartDma()
        {
            int mode = (_vdpReg[23] >> 6) & 3;
            int len = _vdpReg[19] | (_vdpReg[20] << 8);
            if (len == 0) len = 0x10000;
            int inc = _vdpReg[15];

            if (mode == 2)
            {
                // VRAM Fill triggers on next VDP data write
                _vdpDmaFillPending = true;
                return;
            }
            if (mode == 3)
            {
                // VRAM Copy
                ushort src = (ushort)(_vdpReg[21] | (_vdpReg[22] << 8));
                for (int i = 0; i < len; i++)
                {
                    _vram[_vdpAddr ^ 1] = _vram[src ^ 1];
                    src++;
                    _vdpAddr = (ushort)(_vdpAddr + inc);
                }
                _vdpReg[19] = 0; _vdpReg[20] = 0;
                return;
            }

            // 68K -> VDP Memory DMA (mode 0 or 1)
            uint srcBase = ((uint)(_vdpReg[23] & 0x7F) << 17);
            uint srcLow = (uint)((_vdpReg[22] << 9) | (_vdpReg[21] << 1));
            int target = _vdpCode & 0x0F;

            for (int i = 0; i < len; i++)
            {
                ushort w = Read16(srcBase | (srcLow & 0x1FFFF));
                srcLow = (srcLow + 2) & 0x1FFFF;
                if (target == 1)
                {
                    if ((_vdpAddr & 1) != 0) w = (ushort)((w >> 8) | (w << 8));
                    int a = _vdpAddr & 0xFFFE;
                    _vram[a] = (byte)(w >> 8);
                    _vram[a + 1] = (byte)(w & 0xFF);
                }
                else if (target == 3)
                {
                    UpdateCramColor((_vdpAddr >> 1) & 63, w);
                }
                else if (target == 5)
                {
                    int idx = (_vdpAddr >> 1) & 63;
                    if (idx < 40) _vsram[idx] = (ushort)(w & 0x03FF);
                }
                _vdpAddr = (ushort)(_vdpAddr + inc);
            }
            _vdpReg[19] = 0; _vdpReg[20] = 0;
            _vdpReg[21] = (byte)((srcLow >> 1) & 0xFF);
            _vdpReg[22] = (byte)((srcLow >> 9) & 0xFF);
        }

        private void RunDmaFill(byte fillByte)
        {
            int len = _vdpReg[19] | (_vdpReg[20] << 8);
            if (len == 0) len = 0x10000;
            int inc = _vdpReg[15];
            for (int i = 0; i < len; i++)
            {
                _vdpAddr = (ushort)(_vdpAddr + inc);
                _vram[_vdpAddr ^ 1] = fillByte;
            }
            _vdpReg[19] = 0; _vdpReg[20] = 0;
        }

        private void RenderScanline(int y)
        {
            int rowOff = y * 320;
            uint backdrop = _cramRgb[_vdpReg[7] & 63];
            if ((_vdpReg[1] & 0x40) == 0)
            {
                for (int x = 0; x < 320; x++) _fb[rowOff + x] = backdrop;
                return;
            }

            bool h40 = (_vdpReg[12] & 1) != 0;
            int scrW = h40 ? 320 : 256;
            int xPad = h40 ? 0 : 32;

            for (int x = 0; x < 320; x++) { _fb[rowOff + x] = backdrop; _linePrio[x] = 0; }

            // Plane sizes from Reg 16
            int pwCode = _vdpReg[16] & 3;
            int phCode = (_vdpReg[16] >> 4) & 3;
            int planeW = pwCode == 0 ? 32 : (pwCode == 1 ? 64 : 128);
            int planeH = phCode == 0 ? 32 : (phCode == 1 ? 64 : 128);
            int planeWMask = planeW - 1;
            int planeHMask = planeH - 1;

            int planeABase = (_vdpReg[2] & 0x38) << 10;
            int planeBBase = (_vdpReg[4] & 0x07) << 13;
            int winBase = h40 ? ((_vdpReg[3] & 0x3C) << 10) : ((_vdpReg[3] & 0x3E) << 10);
            int hscrollBase = (_vdpReg[13] & 0x3F) << 10;
            int hMode = _vdpReg[11] & 3;
            bool vColMode = (_vdpReg[11] & 4) != 0;

            int hOff = hMode == 0 ? 0 : (hMode == 2 ? ((y & ~7) << 2) : (y << 2));
            int hScrollA = ((_vram[(hscrollBase + hOff) & 0xFFFF] << 8) | _vram[(hscrollBase + hOff + 1) & 0xFFFF]) & 0x3FF;
            int hScrollB = ((_vram[(hscrollBase + hOff + 2) & 0xFFFF] << 8) | _vram[(hscrollBase + hOff + 3) & 0xFFFF]) & 0x3FF;

            // Window bounds
            int winHPos = (_vdpReg[17] & 0x1F) * 16;
            bool winRight = (_vdpReg[17] & 0x80) != 0;
            int winVPos = (_vdpReg[18] & 0x1F) * 8;
            bool winDown = (_vdpReg[18] & 0x80) != 0;
            bool fullWinRow = winDown ? (y >= winVPos) : (y < winVPos);

            // Render Plane B then Plane A (or Window)
            RenderPlane(rowOff, xPad, scrW, y, planeBBase, planeW, planeWMask, planeHMask, hScrollB, vColMode, 1, false, 0, false, 0);
            RenderPlane(rowOff, xPad, scrW, y, planeABase, planeW, planeWMask, planeHMask, hScrollA, vColMode, 0, fullWinRow, winBase, winRight, winHPos);

            // Render Sprites
            RenderSprites(rowOff, xPad, scrW, y, h40);
        }

        private void RenderPlane(int rowOff, int xPad, int scrW, int y, int mapBase,
            int planeW, int wMask, int hMask, int hScroll, bool vColMode, int vsramSlot,
            bool fullWinRow, int winBase, bool winRight, int winHPos)
        {
            int winCols = scrW == 320 ? 64 : 32;
            int pxMaskW = ((wMask + 1) << 3) - 1;
            int pxMaskH = ((hMask + 1) << 3) - 1;
            int x = 0;
            while (x < scrW)
            {
                bool useWin = (vsramSlot == 0) && (fullWinRow || (winRight ? (x >= winHPos) : (x < winHPos)));
                int sx, sy, addr, run;
                if (useWin)
                {
                    sx = x;
                    sy = y;
                    addr = (winBase + (((sy >> 3) * winCols + (sx >> 3)) << 1)) & 0xFFFF;
                    run = 8 - (sx & 7);
                    if (!fullWinRow && !winRight && x + run > winHPos) run = winHPos - x;
                }
                else
                {
                    int col = x >> 4;
                    int vScroll = vColMode ? _vsram[((col << 1) + vsramSlot) & 39] : _vsram[vsramSlot];
                    sx = (x - hScroll) & pxMaskW;
                    sy = (y + vScroll) & pxMaskH;
                    addr = (mapBase + ((((sy >> 3) & hMask) * planeW + ((sx >> 3) & wMask)) << 1)) & 0xFFFF;
                    run = 8 - (sx & 7);
                    if (vColMode)
                    {
                        int colRem = 16 - (x & 15);
                        if (run > colRem) run = colRem;
                    }
                    if (vsramSlot == 0 && !fullWinRow && winRight && x < winHPos && x + run > winHPos)
                        run = winHPos - x;
                }
                if (x + run > scrW) run = scrW - x;

                ushort entry = (ushort)((_vram[addr] << 8) | _vram[(addr + 1) & 0xFFFF]);
                byte wantPrio = (byte)((entry & 0x8000) != 0 ? 2 : 1);
                int tile = entry & 0x7FF;
                int pal = ((entry >> 13) & 3) << 4;
                bool hflip = (entry & 0x0800) != 0;
                int ty = (entry & 0x1000) != 0 ? (7 - (sy & 7)) : (sy & 7);
                int tileRowAddr = ((tile << 5) + (ty << 2)) & 0xFFFF;
                int subX = sx & 7;

                for (int k = 0; k < run; k++)
                {
                    int dx = xPad + x + k;
                    if (_linePrio[dx] > wantPrio) continue;
                    int tx = hflip ? (7 - (subX + k)) : (subX + k);
                    byte b = _vram[(tileRowAddr + (tx >> 1)) & 0xFFFF];
                    int pix = (tx & 1) == 0 ? (b >> 4) : (b & 0xF);
                    if (pix != 0)
                    {
                        _fb[rowOff + dx] = _cramRgb[pal | pix];
                        _linePrio[dx] = wantPrio;
                    }
                }
                x += run;
            }
        }

        private void RenderSprites(int rowOff, int xPad, int scrW, int y, bool h40)
        {
            int satBase = h40 ? ((_vdpReg[5] & 0x7E) << 9) : ((_vdpReg[5] & 0x7F) << 9);
            int maxSprites = h40 ? 80 : 64;
            int idx = 0;
            int drawnOnLine = 0;
            bool seenNonZeroX = false;

            for (int count = 0; count < maxSprites; count++)
            {
                int a = (satBase + (idx << 3)) & 0xFFFF;
                int sy = (((_vram[a] << 8) | _vram[a + 1]) & 0x3FF) - 128;
                byte sizeByte = _vram[a + 2];
                int nextLink = _vram[a + 3] & 0x7F;
                int wTiles = ((sizeByte >> 2) & 3) + 1;
                int hTiles = (sizeByte & 3) + 1;
                int hPx = hTiles * 8;

                if (y >= sy && y < sy + hPx)
                {
                    int sx = (((_vram[a + 6] << 8) | _vram[a + 7]) & 0x3FF) - 128;
                    if (sx == -128)
                    {
                        if (seenNonZeroX) break; // Genesis sprite mask
                    }
                    else
                    {
                        seenNonZeroX = true;
                        ushort attr = (ushort)((_vram[a + 4] << 8) | _vram[a + 5]);
                        int prio = (attr >> 15) & 1;
                        int pal = ((attr >> 13) & 3) << 4;
                        bool vflip = (attr & 0x1000) != 0;
                        bool hflip = (attr & 0x0800) != 0;
                        int baseTile = attr & 0x7FF;
                        int wPx = wTiles * 8;
                        int ly = vflip ? (hPx - 1 - (y - sy)) : (y - sy);
                        int tyTile = ly >> 3;
                        int tySub = ly & 7;

                        for (int lx = 0; lx < wPx; lx++)
                        {
                            int px = sx + lx;
                            if (px < 0 || px >= scrW) continue;
                            int dx = xPad + px;
                            if ((_linePrio[dx] & 4) != 0) continue; // Earlier sprite already owns pixel
                            if (prio == 0 && (_linePrio[dx] & 3) == 2) continue; // High BG beats low sprite

                            int slx = hflip ? (wPx - 1 - lx) : lx;
                            int txTile = slx >> 3;
                            int txSub = slx & 7;
                            int tileIdx = (baseTile + txTile * hTiles + tyTile) & 0x7FF;
                            byte tb = _vram[((tileIdx << 5) + (tySub << 2) + (txSub >> 1)) & 0xFFFF];
                            int c = (txSub & 1) == 0 ? (tb >> 4) : (tb & 0xF);
                            if (c != 0)
                            {
                                _fb[rowOff + dx] = _cramRgb[pal | c];
                                _linePrio[dx] |= 4;
                            }
                        }
                        if (++drawnOnLine >= 20) break;
                    }
                }

                if (nextLink == 0 || nextLink >= maxSprites) break;
                idx = nextLink;
            }
        }

        // ==================== SN76489 PSG AUDIO ====================

        private void WritePsg(byte val)
        {
            if ((val & 0x80) != 0)
            {
                _psgLatchCh = (val >> 5) & 3;
                _psgLatchVol = (val & 0x10) != 0;
                if (_psgLatchVol) _psgVol[_psgLatchCh] = val & 0x0F;
                else if (_psgLatchCh < 3) _psgTone[_psgLatchCh] = (_psgTone[_psgLatchCh] & 0x3F0) | (val & 0x0F);
                else { _psgTone[3] = val & 7; _psgLfsr = 0x8000; }
            }
            else
            {
                if (_psgLatchVol) _psgVol[_psgLatchCh] = val & 0x0F;
                else if (_psgLatchCh < 3) _psgTone[_psgLatchCh] = (_psgTone[_psgLatchCh] & 0x0F) | ((val & 0x3F) << 4);
                else { _psgTone[3] = val & 7; _psgLfsr = 0x8000; }
            }
        }

        private void RenderAudio(short[] buf, int count)
        {
            if (buf == null || count <= 0) return;
            for (int i = 0; i < count; i++)
            {
                double s = 0;
                for (int ch = 0; ch < 3; ch++)
                {
                    if (_psgVol[ch] < 15 && _psgTone[ch] > 1)
                    {
                        double freq = 3579545.0 / (32.0 * _psgTone[ch]);
                        if (freq > 8000) freq = 8000;
                        _psgPhase[ch] += freq / 22050.0;
                        if (_psgPhase[ch] >= 1.0) _psgPhase[ch] -= 1.0;
                        double amp = (15 - _psgVol[ch]) / 15.0;
                        s += (_psgPhase[ch] < 0.5 ? 1.0 : -1.0) * amp * 0.22;
                    }
                }
                if (_psgVol[3] < 15)
                {
                    if ((i & 3) == 0) { uint bit = (_psgLfsr ^ (_psgLfsr >> 3)) & 1; _psgLfsr = (_psgLfsr >> 1) | (bit << 15); }
                    s += ((_psgLfsr & 1) != 0 ? 1.0 : -1.0) * ((15 - _psgVol[3]) / 15.0) * 0.16;
                }
                int iv = (int)(s * 24000.0);
                if (iv > 32767) iv = 32767; else if (iv < -32768) iv = -32768;
                buf[i] = (short)iv;
            }
        }

        // ==================== MOTOROLA 68000 CPU ====================

        private ushort Fetch16() { ushort v = Read16(_pc); _pc += 2; return v; }
        private uint Fetch32() { uint v = Read32(_pc); _pc += 4; return v; }

        private void SetSr(ushort newSr)
        {
            bool oldS = (_sr & SR_S) != 0;
            bool newS = (newSr & SR_S) != 0;
            if (oldS != newS)
            {
                if (oldS) { _ssp = _a[7]; _a[7] = _usp; }
                else { _usp = _a[7]; _a[7] = _ssp; }
            }
            _sr = (ushort)(newSr & 0xA71F);
        }

        private void Push16(ushort v) { _a[7] -= 2; Write16(_a[7], v); }
        private void Push32(uint v) { _a[7] -= 4; Write32(_a[7], v); }
        private ushort Pop16() { ushort v = Read16(_a[7]); _a[7] += 2; return v; }
        private uint Pop32() { uint v = Read32(_a[7]); _a[7] += 4; return v; }

        private void TriggerException(int vector, int newIpl)
        {
            _stopped = false;
            ushort oldSr = _sr;
            if ((_sr & SR_S) == 0) { _usp = _a[7]; _a[7] = _ssp; _sr |= SR_S; }
            if (newIpl >= 0) _sr = (ushort)((_sr & ~0x0700) | ((newIpl & 7) << 8));
            Push32(_pc);
            Push16(oldSr);
            _pc = Read32((uint)(vector * 4));
        }

        private bool CheckInterrupts()
        {
            int level = 0;
            if (_vIntPending) level = 6;
            else if (_hIntPending) level = 4;
            if (level == 0) return false;
            int mask = (_sr >> 8) & 7;
            if (level > mask)
            {
                if (level == 6) _vIntPending = false;
                else if (level == 4) _hIntPending = false;
                TriggerException(24 + level, level);
                return true;
            }
            return false;
        }

        private void SetNz(uint val, int sz)
        {
            uint m = sz == 0 ? 0xFFu : (sz == 1 ? 0xFFFFu : 0xFFFFFFFFu);
            uint sign = sz == 0 ? 0x80u : (sz == 1 ? 0x8000u : 0x80000000u);
            val &= m;
            _sr = (ushort)((_sr & ~(SR_N | SR_Z | SR_V | SR_C)) |
                (val == 0 ? SR_Z : 0) | ((val & sign) != 0 ? SR_N : 0));
        }

        private bool Cond(int cc)
        {
            bool c = (_sr & SR_C) != 0;
            bool v = (_sr & SR_V) != 0;
            bool z = (_sr & SR_Z) != 0;
            bool n = (_sr & SR_N) != 0;
            switch (cc & 15)
            {
                case 0: return true;              // T
                case 1: return false;             // F
                case 2: return !c && !z;          // HI
                case 3: return c || z;            // LS
                case 4: return !c;                // CC
                case 5: return c;                 // CS
                case 6: return !z;                // NE
                case 7: return z;                 // EQ
                case 8: return !v;                // VC
                case 9: return v;                 // VS
                case 10: return !n;               // PL
                case 11: return n;                // MI
                case 12: return n == v;           // GE
                case 13: return n != v;           // LT
                case 14: return !z && (n == v);   // GT
                case 15: return z || (n != v);    // LE
                default: return false;
            }
        }

        private uint ReadMem(uint addr, int sz)
        {
            if (sz == 0) return Read8(addr);
            if (sz == 1) return Read16(addr);
            return Read32(addr);
        }

        private void WriteMem(uint addr, uint val, int sz)
        {
            if (sz == 0) Write8(addr, (byte)val);
            else if (sz == 1) Write16(addr, (ushort)val);
            else Write32(addr, val);
        }

        private uint StepSize(int reg, int sz)
        {
            if (sz == 0) return reg == 7 ? 2u : 1u;
            return sz == 1 ? 2u : 4u;
        }

        private uint CalcIndexEa(uint baseAddr)
        {
            ushort ext = Fetch16();
            int disp = (sbyte)(ext & 0xFF);
            int xr = (ext >> 12) & 7;
            uint xv = (ext & 0x8000) != 0 ? _a[xr] : _d[xr];
            if ((ext & 0x0800) == 0) xv = (uint)(short)(xv & 0xFFFF);
            return (uint)(baseAddr + disp + xv);
        }

        private uint CalcEaAddr(int mode, int reg, int sz)
        {
            switch (mode)
            {
                case 2: return _a[reg];
                case 3: { uint a = _a[reg]; _a[reg] += StepSize(reg, sz); return a; }
                case 4: { _a[reg] -= StepSize(reg, sz); return _a[reg]; }
                case 5: return (uint)(_a[reg] + (short)Fetch16());
                case 6: return CalcIndexEa(_a[reg]);
                case 7:
                    switch (reg)
                    {
                        case 0: return (uint)(short)Fetch16();
                        case 1: return Fetch32();
                        case 2: { uint pc = _pc; return (uint)(pc + (short)Fetch16()); }
                        case 3: { uint pc = _pc; return CalcIndexEa(pc); }
                    }
                    break;
            }
            return 0;
        }

        private uint ReadEa(int mode, int reg, int sz)
        {
            if (mode == 0)
            {
                if (sz == 0) return _d[reg] & 0xFF;
                if (sz == 1) return _d[reg] & 0xFFFF;
                return _d[reg];
            }
            if (mode == 1)
            {
                if (sz == 1) return _a[reg] & 0xFFFF;
                return _a[reg];
            }
            if (mode == 7 && reg == 4)
            {
                if (sz == 0) return Fetch16() & 0xFFu;
                if (sz == 1) return Fetch16();
                return Fetch32();
            }
            return ReadMem(CalcEaAddr(mode, reg, sz), sz);
        }

        private void WriteEa(int mode, int reg, int sz, uint val)
        {
            if (mode == 0)
            {
                if (sz == 0) _d[reg] = (_d[reg] & 0xFFFFFF00u) | (val & 0xFFu);
                else if (sz == 1) _d[reg] = (_d[reg] & 0xFFFF0000u) | (val & 0xFFFFu);
                else _d[reg] = val;
                return;
            }
            if (mode == 1)
            {
                if (sz == 1) _a[reg] = (uint)(short)(val & 0xFFFF);
                else _a[reg] = val;
                return;
            }
            WriteMem(CalcEaAddr(mode, reg, sz), val, sz);
        }

        private uint AluAdd(uint dst, uint src, int sz, bool extend)
        {
            uint m = sz == 0 ? 0xFFu : (sz == 1 ? 0xFFFFu : 0xFFFFFFFFu);
            uint sign = sz == 0 ? 0x80u : (sz == 1 ? 0x8000u : 0x80000000u);
            dst &= m; src &= m;
            ulong cIn = (extend && (_sr & SR_X) != 0) ? 1UL : 0UL;
            ulong r = (ulong)dst + (ulong)src + cIn;
            uint res = (uint)r & m;
            bool carry = r > m;
            bool ovf = ((~(dst ^ src) & (dst ^ res)) & sign) != 0;
            ushort fl = (ushort)((carry ? (SR_C | SR_X) : 0) | (ovf ? SR_V : 0) | ((res & sign) != 0 ? SR_N : 0));
            if (extend)
            {
                if (res == 0) fl |= (ushort)(_sr & SR_Z);
            }
            else if (res == 0) fl |= SR_Z;
            _sr = (ushort)((_sr & 0xFFE0) | fl);
            return res;
        }

        private uint AluSub(uint dst, uint src, int sz, bool extend, bool cmpOnly)
        {
            uint m = sz == 0 ? 0xFFu : (sz == 1 ? 0xFFFFu : 0xFFFFFFFFu);
            uint sign = sz == 0 ? 0x80u : (sz == 1 ? 0x8000u : 0x80000000u);
            dst &= m; src &= m;
            ulong bIn = (extend && (_sr & SR_X) != 0) ? 1UL : 0UL;
            ulong r = (ulong)dst - (ulong)src - bIn;
            uint res = (uint)r & m;
            bool borrow = (ulong)dst < ((ulong)src + bIn);
            bool ovf = (((dst ^ src) & (dst ^ res)) & sign) != 0;
            ushort fl = (ushort)((borrow ? SR_C : 0) | (ovf ? SR_V : 0) | ((res & sign) != 0 ? SR_N : 0));
            if (!cmpOnly)
            {
                if (borrow) fl |= SR_X;
            }
            else
            {
                fl |= (ushort)(_sr & SR_X);
            }
            if (extend)
            {
                if (res == 0) fl |= (ushort)(_sr & SR_Z);
            }
            else if (res == 0) fl |= SR_Z;
            _sr = (ushort)((_sr & 0xFFE0) | fl);
            return res;
        }

        private uint BcdAdd(uint dst, uint src)
        {
            int x = (_sr & SR_X) != 0 ? 1 : 0;
            int lo = (int)(dst & 0xF) + (int)(src & 0xF) + x;
            int hi = (int)((dst >> 4) & 0xF) + (int)((src >> 4) & 0xF);
            if (lo > 9) { lo -= 10; hi++; }
            bool c = false;
            if (hi > 9) { hi -= 10; c = true; }
            uint res = (uint)(((hi & 0xF) << 4) | (lo & 0xF));
            _sr = (ushort)((_sr & ~(SR_C | SR_X)) | (c ? (SR_C | SR_X) : 0));
            if (res != 0) _sr &= unchecked((ushort)~SR_Z);
            return res;
        }

        private uint BcdSub(uint dst, uint src)
        {
            int x = (_sr & SR_X) != 0 ? 1 : 0;
            int lo = (int)(dst & 0xF) - (int)(src & 0xF) - x;
            int hi = (int)((dst >> 4) & 0xF) - (int)((src >> 4) & 0xF);
            if (lo < 0) { lo += 10; hi--; }
            bool c = false;
            if (hi < 0) { hi += 10; c = true; }
            uint res = (uint)(((hi & 0xF) << 4) | (lo & 0xF));
            _sr = (ushort)((_sr & ~(SR_C | SR_X)) | (c ? (SR_C | SR_X) : 0));
            if (res != 0) _sr &= unchecked((ushort)~SR_Z);
            return res;
        }

        private int StepCpu()
        {
            if (CheckInterrupts()) return 44;
            if (_stopped) return 4;

            ushort op = Fetch16();
            int grp = op >> 12;

            switch (grp)
            {
                case 0x0: return ExecGroup0(op);
                case 0x1: return ExecMove(op, 0);
                case 0x2: return ExecMove(op, 2);
                case 0x3: return ExecMove(op, 1);
                case 0x4: return ExecGroup4(op);
                case 0x5: return ExecGroup5(op);
                case 0x6: return ExecGroup6(op);
                case 0x7: // MOVEQ
                    {
                        int reg = (op >> 9) & 7;
                        uint v = (uint)(sbyte)(op & 0xFF);
                        _d[reg] = v;
                        SetNz(v, 2);
                        return 4;
                    }
                case 0x8: return ExecGroup8(op);
                case 0x9: return ExecAddSub(op, true);
                case 0xB: return ExecGroupB(op);
                case 0xC: return ExecGroupC(op);
                case 0xD: return ExecAddSub(op, false);
                case 0xE: return ExecGroupE(op);
                default: return 4;
            }
        }

        private int ExecMove(ushort op, int sz)
        {
            int srcMode = (op >> 3) & 7;
            int srcReg = op & 7;
            int dstReg = (op >> 9) & 7;
            int dstMode = (op >> 6) & 7;
            uint v = ReadEa(srcMode, srcReg, sz);
            if (dstMode == 1) // MOVEA (no flags!)
            {
                _a[dstReg] = sz == 1 ? (uint)(short)(v & 0xFFFF) : v;
                return 8;
            }
            WriteEa(dstMode, dstReg, sz, v);
            SetNz(v, sz);
            return 8;
        }

        private int ExecGroup0(ushort op)
        {
            int mode = (op >> 3) & 7;
            int reg = op & 7;

            // MOVEP
            if ((op & 0x0138) == 0x0108)
            {
                int dr = (op >> 9) & 7;
                int ar = op & 7;
                uint addr = (uint)(_a[ar] + (short)Fetch16());
                int om = (op >> 6) & 7;
                if (om == 4) // word mem->reg
                {
                    uint w = ((uint)Read8(addr) << 8) | Read8(addr + 2);
                    _d[dr] = (_d[dr] & 0xFFFF0000u) | w;
                }
                else if (om == 5) // long mem->reg
                {
                    _d[dr] = ((uint)Read8(addr) << 24) | ((uint)Read8(addr + 2) << 16) |
                             ((uint)Read8(addr + 4) << 8) | Read8(addr + 6);
                }
                else if (om == 6) // word reg->mem
                {
                    Write8(addr, (byte)(_d[dr] >> 8));
                    Write8(addr + 2, (byte)(_d[dr] & 0xFF));
                }
                else if (om == 7) // long reg->mem
                {
                    Write8(addr, (byte)(_d[dr] >> 24));
                    Write8(addr + 2, (byte)(_d[dr] >> 16));
                    Write8(addr + 4, (byte)(_d[dr] >> 8));
                    Write8(addr + 6, (byte)(_d[dr] & 0xFF));
                }
                return 16;
            }

            // Dynamic / Static Bit ops (BTST/BCHG/BCLR/BSET)
            bool dynBit = (op & 0x0100) != 0;
            bool statBit = (op & 0x0F00) == 0x0800;
            if (dynBit || statBit)
            {
                int bitOp = (op >> 6) & 3;
                int bit = dynBit ? (int)_d[(op >> 9) & 7] : (Fetch16() & 0xFF);
                if (mode == 0)
                {
                    bit &= 31;
                    uint mask = 1u << bit;
                    if ((_d[reg] & mask) == 0) _sr |= SR_Z; else _sr &= unchecked((ushort)~SR_Z);
                    if (bitOp == 1) _d[reg] ^= mask;
                    else if (bitOp == 2) _d[reg] &= ~mask;
                    else if (bitOp == 3) _d[reg] |= mask;
                }
                else
                {
                    bit &= 7;
                    uint mask = 1u << bit;
                    uint addr = CalcEaAddr(mode, reg, 0);
                    byte v = Read8(addr);
                    if ((v & mask) == 0) _sr |= SR_Z; else _sr &= unchecked((ushort)~SR_Z);
                    if (bitOp == 1) Write8(addr, (byte)(v ^ mask));
                    else if (bitOp == 2) Write8(addr, (byte)(v & ~mask));
                    else if (bitOp == 3) Write8(addr, (byte)(v | mask));
                }
                return 10;
            }

            // Immediate ALU ops (ORI, ANDI, SUBI, ADDI, EORI, CMPI)
            int sub = (op >> 9) & 7;
            int sz = (op >> 6) & 3;
            if (sz > 2) return 4;
            uint imm = sz == 0 ? (Fetch16() & 0xFFu) : (sz == 1 ? Fetch16() : Fetch32());

            // To CCR / To SR
            if (mode == 7 && reg == 4)
            {
                if (sub == 0) SetSr((ushort)((uint)_sr | (sz == 0 ? (imm & 0x1Fu) : imm)));
                else if (sub == 1) SetSr((ushort)(sz == 0 ? (((uint)_sr & 0xFFE0u) | ((uint)_sr & imm & 0x1Fu)) : ((uint)_sr & imm)));
                else if (sub == 5) SetSr((ushort)((uint)_sr ^ (sz == 0 ? (imm & 0x1Fu) : imm)));
                return 16;
            }

            uint addrEa = mode >= 2 ? CalcEaAddr(mode, reg, sz) : 0;
            uint dst = mode == 0 ? ReadEa(0, reg, sz) : ReadMem(addrEa, sz);
            uint res = dst;
            switch (sub)
            {
                case 0: res = dst | imm; SetNz(res, sz); break;
                case 1: res = dst & imm; SetNz(res, sz); break;
                case 2: res = AluSub(dst, imm, sz, false, false); break;
                case 3: res = AluAdd(dst, imm, sz, false); break;
                case 5: res = dst ^ imm; SetNz(res, sz); break;
                case 6: AluSub(dst, imm, sz, false, true); return 12;
            }
            if (mode == 0) WriteEa(0, reg, sz, res);
            else WriteMem(addrEa, res, sz);
            return 12;
        }

        private int ExecGroup4(ushort op)
        {
            int mode = (op >> 3) & 7;
            int reg = op & 7;

            // LEA
            if ((op & 0x01C0) == 0x01C0)
            {
                _a[(op >> 9) & 7] = CalcEaAddr(mode, reg, 2);
                return 8;
            }
            // CHK
            if ((op & 0x01C0) == 0x0180)
            {
                short bound = (short)ReadEa(mode, reg, 1);
                short dv = (short)(_d[(op >> 9) & 7] & 0xFFFF);
                if (dv < 0 || dv > bound) TriggerException(6, -1);
                return 10;
            }

            switch (op)
            {
                case 0x4E70: return 132; // RESET
                case 0x4E71: return 4;   // NOP
                case 0x4E72: SetSr(Fetch16()); _stopped = true; return 4; // STOP
                case 0x4E73: { ushort nsr = Pop16(); _pc = Pop32(); SetSr(nsr); return 20; } // RTE
                case 0x4E75: _pc = Pop32(); return 16; // RTS
                case 0x4E76: if ((_sr & SR_V) != 0) TriggerException(7, -1); return 4; // TRAPV
                case 0x4E77: { ushort ccr = Pop16(); _pc = Pop32(); _sr = (ushort)((_sr & 0xFFE0) | (ccr & 0x1F)); return 20; } // RTR
            }

            if ((op & 0xFFF0) == 0x4E40) { TriggerException(32 + (op & 15), -1); return 34; } // TRAP
            if ((op & 0xFFF8) == 0x4E50) { Push32(_a[reg]); _a[reg] = _a[7]; _a[7] = (uint)(_a[7] + (short)Fetch16()); return 16; } // LINK
            if ((op & 0xFFF8) == 0x4E58) { _a[7] = _a[reg]; _a[reg] = Pop32(); return 12; } // UNLK
            if ((op & 0xFFF0) == 0x4E60) // MOVE USP
            {
                if ((op & 8) != 0) _a[reg] = _usp; else _usp = _a[reg];
                return 4;
            }
            if ((op & 0xFFC0) == 0x4E80) { uint t = CalcEaAddr(mode, reg, 2); Push32(_pc); _pc = t; return 18; } // JSR
            if ((op & 0xFFC0) == 0x4EC0) { _pc = CalcEaAddr(mode, reg, 2); return 10; } // JMP

            // EXT.W / EXT.L (must be checked BEFORE MOVEM because mode == 0 overlaps 0x4880/0x48C0!)
            if ((op & 0xFFB8) == 0x4880)
            {
                if ((op & 0x0040) == 0)
                {
                    uint v = (uint)(short)(sbyte)(_d[reg] & 0xFF);
                    _d[reg] = (_d[reg] & 0xFFFF0000u) | (v & 0xFFFFu);
                    SetNz(v, 1);
                }
                else
                {
                    uint v = (uint)(short)(_d[reg] & 0xFFFF);
                    _d[reg] = v;
                    SetNz(v, 2);
                }
                return 4;
            }

            // MOVEM (mode >= 2)
            if ((op & 0xFB80) == 0x4880 && mode >= 2)
            {
                bool memToReg = (op & 0x0400) != 0;
                int sz = (op & 0x0040) != 0 ? 2 : 1;
                ushort mask = Fetch16();
                if (!memToReg)
                {
                    if (mode == 4) // Predecrement: bit0=A7 .. bit15=D0
                    {
                        uint addr = _a[reg];
                        for (int i = 0; i < 16; i++)
                        {
                            if ((mask & (1 << i)) != 0)
                            {
                                addr -= (uint)(sz == 2 ? 4 : 2);
                                int rIdx = 15 - i;
                                uint val = rIdx < 8 ? _d[rIdx] : _a[rIdx - 8];
                                WriteMem(addr, val, sz);
                            }
                        }
                        _a[reg] = addr;
                    }
                    else
                    {
                        uint addr = CalcEaAddr(mode, reg, sz);
                        for (int i = 0; i < 16; i++)
                        {
                            if ((mask & (1 << i)) != 0)
                            {
                                uint val = i < 8 ? _d[i] : _a[i - 8];
                                WriteMem(addr, val, sz);
                                addr += (uint)(sz == 2 ? 4 : 2);
                            }
                        }
                    }
                }
                else
                {
                    uint addr = (mode == 3) ? _a[reg] : CalcEaAddr(mode, reg, sz);
                    for (int i = 0; i < 16; i++)
                    {
                        if ((mask & (1 << i)) != 0)
                        {
                            uint val = ReadMem(addr, sz);
                            if (sz == 1) val = (uint)(short)(val & 0xFFFF);
                            if (i < 8) _d[i] = val; else _a[i - 8] = val;
                            addr += (uint)(sz == 2 ? 4 : 2);
                        }
                    }
                    if (mode == 3) _a[reg] = addr;
                }
                return 16;
            }

            // SWAP / PEA / EXT / NBCD / MOVE SR-CCR / TAS / NEGX / CLR / NEG / NOT / TST
            if ((op & 0xFFF8) == 0x4840) // SWAP
            {
                _d[reg] = (_d[reg] >> 16) | (_d[reg] << 16);
                SetNz(_d[reg], 2);
                return 4;
            }
            if ((op & 0xFFC0) == 0x4840) // PEA
            {
                Push32(CalcEaAddr(mode, reg, 2));
                return 12;
            }
            if ((op & 0xFFB8) == 0x4880) // EXT.W / EXT.L
            {
                if ((op & 0x0040) == 0)
                {
                    uint v = (uint)(short)(sbyte)(_d[reg] & 0xFF);
                    _d[reg] = (_d[reg] & 0xFFFF0000u) | (v & 0xFFFFu);
                    SetNz(v, 1);
                }
                else
                {
                    uint v = (uint)(short)(_d[reg] & 0xFFFF);
                    _d[reg] = v;
                    SetNz(v, 2);
                }
                return 4;
            }
            if ((op & 0xFFC0) == 0x4800) // NBCD
            {
                uint addr = mode >= 2 ? CalcEaAddr(mode, reg, 0) : 0;
                uint v = mode == 0 ? (_d[reg] & 0xFF) : Read8(addr);
                uint res = BcdSub(0, v);
                if (mode == 0) WriteEa(0, reg, 0, res); else Write8(addr, (byte)res);
                return 8;
            }
            if ((op & 0xFFC0) == 0x40C0) { WriteEa(mode, reg, 1, _sr); return 6; } // MOVE from SR
            if ((op & 0xFFC0) == 0x44C0) { ushort v = (ushort)ReadEa(mode, reg, 1); _sr = (ushort)((_sr & 0xFFE0) | (v & 0x1F)); return 12; } // MOVE to CCR
            if ((op & 0xFFC0) == 0x46C0) { SetSr((ushort)ReadEa(mode, reg, 1)); return 12; } // MOVE to SR
            if ((op & 0xFFC0) == 0x4AC0) // TAS
            {
                uint v = ReadEa(mode, reg, 0);
                SetNz(v, 0);
                // Note: Genesis hardware bug prevents TAS writeback to RAM in many games; only write if Dn
                if (mode == 0) WriteEa(0, reg, 0, v | 0x80u);
                return 10;
            }
            if ((op & 0xFF00) == 0x4A00) // TST
            {
                int sz = (op >> 6) & 3;
                SetNz(ReadEa(mode, reg, sz), sz);
                return 4;
            }

            int subOp = (op >> 8) & 7;
            int opSz = (op >> 6) & 3;
            if (opSz <= 2)
            {
                uint addr = mode >= 2 ? CalcEaAddr(mode, reg, opSz) : 0;
                uint dst = mode == 0 ? ReadEa(0, reg, opSz) : ReadMem(addr, opSz);
                uint res = dst;
                if (subOp == 0) res = AluSub(0, dst, opSz, true, false);       // NEGX
                else if (subOp == 2) { res = 0; SetNz(0, opSz); }              // CLR
                else if (subOp == 4) res = AluSub(0, dst, opSz, false, false); // NEG
                else if (subOp == 6) { res = ~dst; SetNz(res, opSz); }         // NOT
                if (mode == 0) WriteEa(0, reg, opSz, res); else WriteMem(addr, res, opSz);
                return 8;
            }
            return 4;
        }

        private int ExecGroup5(ushort op)
        {
            int mode = (op >> 3) & 7;
            int reg = op & 7;
            int sz = (op >> 6) & 3;

            if (sz == 3)
            {
                int cc = (op >> 8) & 15;
                if (mode == 1) // DBcc
                {
                    short disp = (short)Fetch16();
                    if (!Cond(cc))
                    {
                        ushort cnt = (ushort)((_d[reg] & 0xFFFF) - 1);
                        _d[reg] = (_d[reg] & 0xFFFF0000u) | cnt;
                        if (cnt != 0xFFFF) { _pc = (uint)(_pc - 2 + disp); return 10; }
                    }
                    return 12;
                }
                else // Scc
                {
                    WriteEa(mode, reg, 0, Cond(cc) ? 0xFFu : 0x00u);
                    return 6;
                }
            }

            uint data = (uint)((op >> 9) & 7);
            if (data == 0) data = 8;
            bool isSub = (op & 0x0100) != 0;

            if (mode == 1) // ADDQ/SUBQ to An: always 32-bit, no flags
            {
                _a[reg] = isSub ? (_a[reg] - data) : (_a[reg] + data);
                return 8;
            }

            uint addr = mode >= 2 ? CalcEaAddr(mode, reg, sz) : 0;
            uint dst = mode == 0 ? ReadEa(0, reg, sz) : ReadMem(addr, sz);
            uint res = isSub ? AluSub(dst, data, sz, false, false) : AluAdd(dst, data, sz, false);
            if (mode == 0) WriteEa(0, reg, sz, res); else WriteMem(addr, res, sz);
            return 8;
        }

        private int ExecGroup6(ushort op)
        {
            int cc = (op >> 8) & 15;
            uint basePc = _pc;
            int disp = (sbyte)(op & 0xFF);
            if (disp == 0) disp = (short)Fetch16();
            else if (disp == -1) disp = (int)Fetch32();

            if (cc == 0) { _pc = (uint)(basePc + disp); return 10; } // BRA
            if (cc == 1) { Push32(_pc); _pc = (uint)(basePc + disp); return 18; } // BSR
            if (Cond(cc)) { _pc = (uint)(basePc + disp); return 10; }
            return 8;
        }

        private int ExecGroup8(ushort op)
        {
            int dr = (op >> 9) & 7;
            int mode = (op >> 3) & 7;
            int reg = op & 7;
            int om = (op >> 6) & 7;

            if (om == 3 || om == 7) // DIVU / DIVS
            {
                uint src = ReadEa(mode, reg, 1) & 0xFFFF;
                if (src == 0) { TriggerException(5, -1); return 38; }
                if (om == 3)
                {
                    uint q = _d[dr] / src;
                    uint r = _d[dr] % src;
                    if (q > 0xFFFF) _sr = (ushort)((_sr & ~SR_C) | SR_V);
                    else { _d[dr] = (r << 16) | (q & 0xFFFF); SetNz(q, 1); }
                }
                else
                {
                    int dv = (int)_d[dr];
                    int sv = (short)src;
                    if (dv == int.MinValue && sv == -1) _sr = (ushort)((_sr & ~SR_C) | SR_V);
                    else
                    {
                        int q = dv / sv;
                        int r = dv % sv;
                        if (q < -32768 || q > 32767) _sr = (ushort)((_sr & ~SR_C) | SR_V);
                        else { _d[dr] = (((uint)r & 0xFFFF) << 16) | ((uint)q & 0xFFFF); SetNz((uint)q, 1); }
                    }
                }
                return 80;
            }

            if ((op & 0x01F0) == 0x0100) // SBCD
            {
                if ((op & 8) == 0)
                {
                    uint r = BcdSub(_d[dr] & 0xFF, _d[reg] & 0xFF);
                    WriteEa(0, dr, 0, r);
                }
                else
                {
                    _a[reg] -= (reg == 7 ? 2u : 1u);
                    _a[dr] -= (dr == 7 ? 2u : 1u);
                    Write8(_a[dr], (byte)BcdSub(Read8(_a[dr]), Read8(_a[reg])));
                }
                return 8;
            }

            int sz = om & 3;
            if ((om & 4) == 0) // OR <ea>, Dn
            {
                uint r = ReadEa(0, dr, sz) | ReadEa(mode, reg, sz);
                WriteEa(0, dr, sz, r);
                SetNz(r, sz);
            }
            else // OR Dn, <ea>
            {
                uint addr = CalcEaAddr(mode, reg, sz);
                uint r = ReadMem(addr, sz) | ReadEa(0, dr, sz);
                WriteMem(addr, r, sz);
                SetNz(r, sz);
            }
            return 8;
        }

        private int ExecAddSub(ushort op, bool isSub)
        {
            int dr = (op >> 9) & 7;
            int mode = (op >> 3) & 7;
            int reg = op & 7;
            int om = (op >> 6) & 7;

            if (om == 3 || om == 7) // ADDA / SUBA
            {
                uint v = om == 3 ? (uint)(short)ReadEa(mode, reg, 1) : ReadEa(mode, reg, 2);
                _a[dr] = isSub ? (_a[dr] - v) : (_a[dr] + v);
                return 8;
            }
            if ((om & 4) != 0 && (mode == 0 || mode == 1)) // ADDX / SUBX
            {
                int sz = om & 3;
                if (mode == 0)
                {
                    uint r = isSub ? AluSub(ReadEa(0, dr, sz), ReadEa(0, reg, sz), sz, true, false)
                                   : AluAdd(ReadEa(0, dr, sz), ReadEa(0, reg, sz), sz, true);
                    WriteEa(0, dr, sz, r);
                }
                else
                {
                    _a[reg] -= StepSize(reg, sz);
                    _a[dr] -= StepSize(dr, sz);
                    uint s = ReadMem(_a[reg], sz), d = ReadMem(_a[dr], sz);
                    uint r = isSub ? AluSub(d, s, sz, true, false) : AluAdd(d, s, sz, true);
                    WriteMem(_a[dr], r, sz);
                }
                return 8;
            }

            int asz = om & 3;
            if ((om & 4) == 0) // <ea> -> Dn
            {
                uint s = ReadEa(mode, reg, asz);
                uint d = ReadEa(0, dr, asz);
                uint r = isSub ? AluSub(d, s, asz, false, false) : AluAdd(d, s, asz, false);
                WriteEa(0, dr, asz, r);
            }
            else // Dn -> <ea>
            {
                uint addr = CalcEaAddr(mode, reg, asz);
                uint s = ReadEa(0, dr, asz);
                uint d = ReadMem(addr, asz);
                uint r = isSub ? AluSub(d, s, asz, false, false) : AluAdd(d, s, asz, false);
                WriteMem(addr, r, asz);
            }
            return 8;
        }

        private int ExecGroupB(ushort op)
        {
            int dr = (op >> 9) & 7;
            int mode = (op >> 3) & 7;
            int reg = op & 7;
            int om = (op >> 6) & 7;

            if (om == 3 || om == 7) // CMPA
            {
                uint v = om == 3 ? (uint)(short)ReadEa(mode, reg, 1) : ReadEa(mode, reg, 2);
                AluSub(_a[dr], v, 2, false, true);
                return 6;
            }
            if ((om & 4) == 0) // CMP <ea>, Dn
            {
                int sz = om & 3;
                AluSub(ReadEa(0, dr, sz), ReadEa(mode, reg, sz), sz, false, true);
                return 6;
            }
            int esz = om & 3;
            if (mode == 1) // CMPM (Ay)+, (Ax)+
            {
                uint s = ReadMem(_a[reg], esz); _a[reg] += StepSize(reg, esz);
                uint d = ReadMem(_a[dr], esz); _a[dr] += StepSize(dr, esz);
                AluSub(d, s, esz, false, true);
                return 12;
            }
            // EOR Dn, <ea>
            uint addr = mode >= 2 ? CalcEaAddr(mode, reg, esz) : 0;
            uint dst = mode == 0 ? ReadEa(0, reg, esz) : ReadMem(addr, esz);
            uint res = dst ^ ReadEa(0, dr, esz);
            if (mode == 0) WriteEa(0, reg, esz, res); else WriteMem(addr, res, esz);
            SetNz(res, esz);
            return 8;
        }

        private int ExecGroupC(ushort op)
        {
            int dr = (op >> 9) & 7;
            int mode = (op >> 3) & 7;
            int reg = op & 7;
            int om = (op >> 6) & 7;

            if (om == 3 || om == 7) // MULU / MULS
            {
                ushort src = (ushort)ReadEa(mode, reg, 1);
                uint res = om == 3 ? ((_d[dr] & 0xFFFF) * src) : (uint)((short)(_d[dr] & 0xFFFF) * (short)src);
                _d[dr] = res;
                SetNz(res, 2);
                return 54;
            }
            if ((op & 0x01F0) == 0x0100) // ABCD
            {
                if ((op & 8) == 0) WriteEa(0, dr, 0, BcdAdd(_d[dr] & 0xFF, _d[reg] & 0xFF));
                else
                {
                    _a[reg] -= (reg == 7 ? 2u : 1u);
                    _a[dr] -= (dr == 7 ? 2u : 1u);
                    Write8(_a[dr], (byte)BcdAdd(Read8(_a[dr]), Read8(_a[reg])));
                }
                return 8;
            }
            if ((op & 0x0130) == 0x0100 && (om == 5 || om == 6)) // EXG
            {
                int exm = (op >> 3) & 0x1F;
                if (exm == 0x08) { uint t = _d[dr]; _d[dr] = _d[reg]; _d[reg] = t; }
                else if (exm == 0x09) { uint t = _a[dr]; _a[dr] = _a[reg]; _a[reg] = t; }
                else if (exm == 0x11) { uint t = _d[dr]; _d[dr] = _a[reg]; _a[reg] = t; }
                return 6;
            }

            int sz = om & 3;
            if ((om & 4) == 0)
            {
                uint r = ReadEa(0, dr, sz) & ReadEa(mode, reg, sz);
                WriteEa(0, dr, sz, r);
                SetNz(r, sz);
            }
            else
            {
                uint addr = CalcEaAddr(mode, reg, sz);
                uint r = ReadMem(addr, sz) & ReadEa(0, dr, sz);
                WriteMem(addr, r, sz);
                SetNz(r, sz);
            }
            return 8;
        }

        private int ExecGroupE(ushort op)
        {
            int sz = (op >> 6) & 3;
            bool left = (op & 0x0100) != 0;

            if (sz == 3) // Memory shift by 1 (word)
            {
                int type = (op >> 9) & 3;
                int mode = (op >> 3) & 7;
                int reg = op & 7;
                uint addr = CalcEaAddr(mode, reg, 1);
                ushort v = Read16(addr);
                ushort r = (ushort)DoShift(v, 1, 1, type, left);
                Write16(addr, r);
                return 8;
            }

            int typeR = (op >> 3) & 3;
            int cnt = (op & 0x0020) != 0 ? (int)(_d[(op >> 9) & 7] & 63) : ((op >> 9) & 7);
            if ((op & 0x0020) == 0 && cnt == 0) cnt = 8;
            int dreg = op & 7;
            uint val = ReadEa(0, dreg, sz);
            uint res = DoShift(val, cnt, sz, typeR, left);
            WriteEa(0, dreg, sz, res);
            return 6 + cnt * 2;
        }

        private uint DoShift(uint val, int cnt, int sz, int type, bool left)
        {
            int bits = sz == 0 ? 8 : (sz == 1 ? 16 : 32);
            uint mask = bits == 32 ? 0xFFFFFFFFu : ((1u << bits) - 1u);
            uint msb = 1u << (bits - 1);
            val &= mask;

            if (cnt == 0)
            {
                _sr = (ushort)((_sr & ~(SR_N | SR_Z | SR_V | SR_C)) |
                    (val == 0 ? SR_Z : 0) | ((val & msb) != 0 ? SR_N : 0));
                if (type == 2 && (_sr & SR_X) != 0) _sr |= SR_C;
                return val;
            }

            bool c = false, v = false;
            bool x = (_sr & SR_X) != 0;

            for (int i = 0; i < cnt; i++)
            {
                if (type == 0) // ASL / ASR
                {
                    if (left)
                    {
                        bool oldM = (val & msb) != 0;
                        c = oldM; x = c;
                        val = (val << 1) & mask;
                        if (oldM != ((val & msb) != 0)) v = true;
                    }
                    else
                    {
                        c = (val & 1) != 0; x = c;
                        val = (val >> 1) | (val & msb);
                    }
                }
                else if (type == 1) // LSL / LSR
                {
                    if (left) { c = (val & msb) != 0; x = c; val = (val << 1) & mask; }
                    else { c = (val & 1) != 0; x = c; val >>= 1; }
                }
                else if (type == 2) // ROXL / ROXR
                {
                    if (left) { c = (val & msb) != 0; val = ((val << 1) | (x ? 1u : 0u)) & mask; x = c; }
                    else { c = (val & 1) != 0; val = (val >> 1) | (x ? msb : 0u); x = c; }
                }
                else // ROL / ROR (X untouched)
                {
                    if (left) { c = (val & msb) != 0; val = ((val << 1) | (c ? 1u : 0u)) & mask; }
                    else { c = (val & 1) != 0; val = (val >> 1) | (c ? msb : 0u); }
                }
            }

            ushort fl = (ushort)((val == 0 ? SR_Z : 0) | ((val & msb) != 0 ? SR_N : 0) | (c ? SR_C : 0) | (v ? SR_V : 0));
            if (type != 3) { if (x) fl |= SR_X; _sr = (ushort)((_sr & 0xFFE0) | fl); }
            else _sr = (ushort)((_sr & 0xFFF0) | fl);
            return val;
        }

        // ==================== FRAME EXECUTION ====================

        public void StepFrame(int joyMask, short[] audioOut, int audioSamples)
        {
            _joyMask = joyMask;
            if (_joyThTimeout > 0) { if (--_joyThTimeout == 0) _joyThCounter = 0; }

            _hIntCounter = _vdpReg[10];
            for (int line = 0; line < 262; line++)
            {
                _vdpLine = line;
                if (line < 224)
                {
                    RenderScanline(line);
                    if (--_hIntCounter < 0)
                    {
                        _hIntCounter = _vdpReg[10];
                        if ((_vdpReg[0] & 0x10) != 0) _hIntPending = true;
                    }
                }
                else if (line == 224)
                {
                    _vdpStatus |= 0x0080;
                    if ((_vdpReg[1] & 0x20) != 0) _vIntPending = true;
                    _hIntCounter = _vdpReg[10];
                }
                else
                {
                    _hIntCounter = _vdpReg[10];
                }

                // ~488 68K cycles per scanline (7.67 MHz / 60 Hz / 262 lines)
                _lineCycles = 0;
                while (_lineCycles < 488)
                    _lineCycles += StepCpu();
            }

            RenderAudio(audioOut, audioSamples);
        }

        // ==================== SAVE / LOAD STATE ====================

        public byte[] SaveState()
        {
            using (MemoryStream ms = new MemoryStream())
            using (BinaryWriter bw = new BinaryWriter(ms))
            {
                bw.Write(0x314E4547); // GEN1
                for (int i = 0; i < 8; i++) bw.Write(_d[i]);
                for (int i = 0; i < 8; i++) bw.Write(_a[i]);
                bw.Write(_usp); bw.Write(_ssp); bw.Write(_pc); bw.Write(_sr); bw.Write(_stopped);
                bw.Write(_sramEnabled);
                for (int i = 0; i < 8; i++) bw.Write(_ssfBank[i]);
                bw.Write(_vdpReg); bw.Write(_vdpCode); bw.Write(_vdpAddr); bw.Write(_vdpPending);
                bw.Write(_vdpStatus); bw.Write(_hIntCounter); bw.Write(_hIntPending); bw.Write(_vIntPending);
                bw.Write(_ram); bw.Write(_z80Ram); bw.Write(_sram); bw.Write(_vram);
                for (int i = 0; i < 64; i++) bw.Write(_cram[i]);
                for (int i = 0; i < 40; i++) bw.Write(_vsram[i]);
                return ms.ToArray();
            }
        }

        public bool LoadState(byte[] data)
        {
            if (data == null || data.Length < 256) return false;
            try
            {
                using (MemoryStream ms = new MemoryStream(data))
                using (BinaryReader br = new BinaryReader(ms))
                {
                    if (br.ReadInt32() != 0x314E4547) return false;
                    for (int i = 0; i < 8; i++) _d[i] = br.ReadUInt32();
                    for (int i = 0; i < 8; i++) _a[i] = br.ReadUInt32();
                    _usp = br.ReadUInt32(); _ssp = br.ReadUInt32(); _pc = br.ReadUInt32(); _sr = br.ReadUInt16(); _stopped = br.ReadBoolean();
                    _sramEnabled = br.ReadBoolean();
                    for (int i = 0; i < 8; i++) _ssfBank[i] = br.ReadInt32();
                    Buffer.BlockCopy(br.ReadBytes(24), 0, _vdpReg, 0, 24);
                    _vdpCode = br.ReadByte(); _vdpAddr = br.ReadUInt16(); _vdpPending = br.ReadBoolean();
                    _vdpStatus = br.ReadUInt16(); _hIntCounter = br.ReadInt32(); _hIntPending = br.ReadBoolean(); _vIntPending = br.ReadBoolean();
                    Buffer.BlockCopy(br.ReadBytes(65536), 0, _ram, 0, 65536);
                    Buffer.BlockCopy(br.ReadBytes(8192), 0, _z80Ram, 0, 8192);
                    Buffer.BlockCopy(br.ReadBytes(65536), 0, _sram, 0, 65536);
                    Buffer.BlockCopy(br.ReadBytes(65536), 0, _vram, 0, 65536);
                    for (int i = 0; i < 64; i++) UpdateCramColor(i, br.ReadUInt16());
                    for (int i = 0; i < 40; i++) _vsram[i] = br.ReadUInt16();
                    return true;
                }
            }
            catch { return false; }
        }
    }
}
