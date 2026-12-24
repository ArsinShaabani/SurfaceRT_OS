using System;
using System.IO;

namespace Surface2Hub
{
    public interface IRetroCore
    {
        string SystemName { get; }
        string CoreDetails { get; }
        int Width { get; }
        int Height { get; }
        uint[] Framebuffer { get; } // ARGB32
        bool LoadRom(byte[] rom, string name);
        void Reset();
        void StepFrame(int joyMask, short[] audioOut, int audioSamples);
        byte[] SaveState();
        bool LoadState(byte[] data);
        byte[] GetBatteryRam();
        void LoadBatteryRam(byte[] ram);
    }

    // =========================================================================
    // 1. COMMERCIAL-GRADE NINTENDO NES CORE
    //    MOS 6502 + Scanline-Accurate 2C02 PPU (Loopy t/v + Real Sprite-0 Hit)
    //    + 2A03 APU (Pulse1/Pulse2/Tri/Noise)
    //    + Mappers: 0 (NROM), 1 (MMC1), 2 (UxROM), 3 (CNROM),
    //               4 (MMC3 + Scanline IRQ), 7 (AxROM), 11 (ColorDreams), 66 (GxROM)
    // =========================================================================
    public class NesCore : IRetroCore
    {
        public string SystemName { get { return "Nintendo NES"; } }
        public string CoreDetails
        {
            get
            {
                return string.Format("NES Mapper {0} ({1}) • PRG {2}KB • CHR {3}KB",
                    _mapper, MapperName(_mapper), _prg.Length / 1024, _chrRam ? 8 : _chr.Length / 1024);
            }
        }
        public int Width { get { return 256; } }
        public int Height { get { return 240; } }
        public uint[] Framebuffer { get { return _fb; } }

        private static readonly uint[] Palette = new uint[64]
        {
            0xFF666666,0xFF002A88,0xFF1412A7,0xFF3B00A4,0xFF5C007E,0xFF6E0040,0xFF6C0600,0xFF561D00,
            0xFF333500,0xFF0B4800,0xFF005200,0xFF004F08,0xFF00404D,0xFF000000,0xFF000000,0xFF000000,
            0xFFADADAD,0xFF155FD9,0xFF4240FF,0xFF7527FE,0xFFA01ACC,0xFFB71E7B,0xFFB53120,0xFF994E00,
            0xFF6B6D00,0xFF388700,0xFF0C9300,0xFF008F32,0xFF007C8D,0xFF000000,0xFF000000,0xFF000000,
            0xFFFFFEFF,0xFF64B0FF,0xFF9290FF,0xFFC676FF,0xFFF36AFF,0xFFFE6ECC,0xFFFE8170,0xFFEA9E22,
            0xFFBCBE00,0xFF88D800,0xFF5CE430,0xFF45E082,0xFF48CDDE,0xFF4F4F4F,0xFF000000,0xFF000000,
            0xFFFFFEFF,0xFFC0DFFF,0xFFD3D2FF,0xFFE8C8FF,0xFFFBC2FF,0xFFFEC4EA,0xFFFECCC5,0xFFF7D8A5,
            0xFFE4E594,0xFFCFEF96,0xFFBDF4AB,0xFFB3F3CC,0xFFB5EBF2,0xFFB8B8B8,0xFF000000,0xFF000000
        };

        private static readonly byte[] DutyTable = { 0x01, 0x03, 0x0F, 0xFC };

        private const byte FC = 0x01, FZ = 0x02, FI = 0x04, FD = 0x08, FB = 0x10, FU = 0x20, FV = 0x40, FN = 0x80;

        private readonly uint[] _fb = new uint[256 * 240];
        private readonly byte[] _bgOpaque = new byte[256];
        private readonly byte[] _ram = new byte[2048];
        private readonly byte[] _vram = new byte[2048];
        private readonly byte[] _oam = new byte[256];
        private readonly byte[] _pal = new byte[32];
        private readonly byte[] _sram = new byte[8192];

        private byte[] _prg = new byte[16384];
        private byte[] _chr = new byte[8192];
        private bool _chrRam = false;
        private int _prgBanks = 1; // 16KB banks
        private int _prg8kCount = 2; // 8KB banks
        private int _chrBanks = 1; // 8KB banks
        private int _chr1kCount = 8; // 1KB banks
        private int _mapper = 0;
        private int _mirrorMode = 0; // 0=horiz, 1=vert, 2=single0, 3=single1
        private bool _hasBattery = false;

        // Mapper state (UxROM / CNROM / AxROM / GxROM / MMC1 / MMC3)
        private int _prgBank = 0;
        private int _chrBank = 0;
        private int _mmc1Shift = 0x10;
        private int _mmc1Ctrl = 0x0C;
        private int _mmc1Chr0 = 0, _mmc1Chr1 = 0, _mmc1Prg = 0;

        // MMC3 (Mapper 4) state
        private int _mmc3BankSel = 0;
        private readonly int[] _mmc3Regs = new int[8];
        private byte _mmc3IrqLatch = 0;
        private byte _mmc3IrqCounter = 0;
        private bool _mmc3IrqReload = false;
        private bool _mmc3IrqEnabled = false;
        private bool _irqPending = false;

        // CPU 6502
        private byte _a, _x, _y, _sp, _p;
        private ushort _pc;
        private int _extraCycles;

        // PPU 2C02 (Loopy t / v / fineX registers for authentic mid-frame scrolling!)
        private byte _ppuCtrl, _ppuMask, _ppuStatus, _oamAddr, _ppuBuf;
        private bool _wLatch;
        private ushort _vAddr, _tAddr;
        private byte _fineX;

        // Joypad
        private byte _joyState, _joyShift;
        private bool _joyStrobe;

        // 2A03 APU Synthesizer
        private readonly byte[] _apu = new byte[24];
        private double _p1Phase, _p2Phase, _triPhase;
        private uint _lfsr = 1;
        private int _p1Len, _p2Len, _triLen, _noiLen;

        public static string MapperName(int m)
        {
            switch (m)
            {
                case 0: return "NROM";
                case 1: return "MMC1";
                case 2: return "UxROM";
                case 3: return "CNROM";
                case 4: return "MMC3";
                case 7: return "AxROM";
                case 11: return "ColorDreams";
                case 66: return "GxROM";
                default: return "M" + m;
            }
        }

        public bool LoadRom(byte[] rom, string name)
        {
            if (rom == null || rom.Length < 16) return false;
            if (rom[0] != (byte)'N' || rom[1] != (byte)'E' || rom[2] != (byte)'S' || rom[3] != 0x1A)
                return false;

            _prgBanks = Math.Max(1, (int)rom[4]);
            _chrBanks = (int)rom[5];
            byte f6 = rom[6];
            byte f7 = rom[7];
            // Handle dirty iNES headers (e.g. "DiskDude!" in bytes 7..15)
            bool nes2 = (f7 & 0x0C) == 0x08;
            bool dirtyHdr = !nes2 && (rom[12] != 0 || rom[13] != 0 || rom[14] != 0 || rom[15] != 0);
            _mapper = dirtyHdr ? ((f6 >> 4) & 0x0F) : (((f6 >> 4) & 0x0F) | (f7 & 0xF0));
            _mirrorMode = (f6 & 1) != 0 ? 1 : 0;
            _hasBattery = (f6 & 2) != 0;
            int off = 16 + ((f6 & 4) != 0 ? 512 : 0);

            int prgLen = _prgBanks * 16384;
            _prg = new byte[prgLen];
            int availPrg = Math.Max(0, Math.Min(prgLen, rom.Length - off));
            if (availPrg > 0) Buffer.BlockCopy(rom, off, _prg, 0, availPrg);
            _prg8kCount = Math.Max(1, prgLen / 8192);
            off += prgLen;

            if (_chrBanks > 0)
            {
                _chrRam = false;
                int chrLen = _chrBanks * 8192;
                _chr = new byte[chrLen];
                int availChr = Math.Max(0, Math.Min(chrLen, rom.Length - off));
                if (availChr > 0) Buffer.BlockCopy(rom, off, _chr, 0, availChr);
                _chr1kCount = Math.Max(1, chrLen / 1024);
            }
            else
            {
                _chrRam = true;
                _chrBanks = 1;
                _chr = new byte[8192];
                _chr1kCount = 8;
            }

            Reset();
            return true;
        }

        public void Reset()
        {
            Array.Clear(_ram, 0, _ram.Length);
            Array.Clear(_vram, 0, _vram.Length);
            Array.Clear(_oam, 0, _oam.Length);
            Array.Clear(_pal, 0, _pal.Length);
            Array.Clear(_apu, 0, _apu.Length);
            Array.Clear(_mmc3Regs, 0, _mmc3Regs.Length);
            _prgBank = 0; _chrBank = 0;
            _mmc1Shift = 0x10; _mmc1Ctrl = 0x0C; _mmc1Chr0 = 0; _mmc1Chr1 = 0; _mmc1Prg = 0;
            _mmc3BankSel = 0; _mmc3IrqLatch = 0; _mmc3IrqCounter = 0;
            _mmc3IrqReload = false; _mmc3IrqEnabled = false; _irqPending = false;
            _ppuCtrl = 0; _ppuMask = 0; _ppuStatus = 0; _oamAddr = 0; _ppuBuf = 0;
            _wLatch = false; _vAddr = 0; _tAddr = 0; _fineX = 0;
            _p1Len = _p2Len = _triLen = _noiLen = 0;
            _a = _x = _y = 0;
            _sp = 0xFD;
            _p = FI | FU;
            _pc = Read16(0xFFFC);
            _extraCycles = 0;
        }

        public byte[] GetBatteryRam() { return _hasBattery ? (byte[])_sram.Clone() : null; }
        public void LoadBatteryRam(byte[] ram)
        {
            if (ram != null && ram.Length > 0)
                Buffer.BlockCopy(ram, 0, _sram, 0, Math.Min(ram.Length, _sram.Length));
        }

        private byte ReadPrg(ushort addr)
        {
            switch (_mapper)
            {
                case 4: // MMC3 (8KB switchable banks)
                    {
                        bool swap = (_mmc3BankSel & 0x40) != 0;
                        int slot = (addr - 0x8000) >> 13; // 0..3
                        int bank;
                        if (slot == 0) bank = swap ? (_prg8kCount - 2) : (_mmc3Regs[6] % _prg8kCount);
                        else if (slot == 1) bank = _mmc3Regs[7] % _prg8kCount;
                        else if (slot == 2) bank = swap ? (_mmc3Regs[6] % _prg8kCount) : (_prg8kCount - 2);
                        else bank = _prg8kCount - 1;
                        return _prg[bank * 8192 + (addr & 0x1FFF)];
                    }
                case 2: // UxROM
                    {
                        int bank = (addr < 0xC000) ? (_prgBank % _prgBanks) : (_prgBanks - 1);
                        return _prg[bank * 16384 + (addr & 0x3FFF)];
                    }
                case 1: // MMC1
                    {
                        int mode = (_mmc1Ctrl >> 2) & 3;
                        int bank;
                        if (mode == 0 || mode == 1)
                        {
                            int b32 = (_mmc1Prg & ~1) % _prgBanks;
                            bank = (addr < 0xC000) ? b32 : Math.Min(_prgBanks - 1, b32 + 1);
                        }
                        else if (mode == 2)
                            bank = (addr < 0xC000) ? 0 : (_mmc1Prg % _prgBanks);
                        else
                            bank = (addr < 0xC000) ? (_mmc1Prg % _prgBanks) : (_prgBanks - 1);
                        return _prg[bank * 16384 + (addr & 0x3FFF)];
                    }
                case 7: // AxROM (32KB banks)
                case 11: // Color Dreams (32KB banks)
                case 66: // GxROM (32KB banks)
                    {
                        int n32 = Math.Max(1, _prg.Length / 32768);
                        int b32 = _prgBank % n32;
                        return _prg[(b32 * 32768 + (addr - 0x8000)) % _prg.Length];
                    }
                default: // Mapper 0 (NROM) / 3 (CNROM)
                    if (_prgBanks == 1) return _prg[addr & 0x3FFF];
                    return _prg[(addr - 0x8000) % _prg.Length];
            }
        }

        private void WriteMapper(ushort addr, byte val)
        {
            switch (_mapper)
            {
                case 2: // UxROM
                    _prgBank = val & 0x0F;
                    break;
                case 3: // CNROM
                    _chrBank = val % Math.Max(1, _chrBanks);
                    break;
                case 7: // AxROM
                    _prgBank = val & 0x07;
                    _mirrorMode = (val & 0x10) != 0 ? 3 : 2;
                    break;
                case 11: // Color Dreams
                    _prgBank = val & 0x03;
                    _chrBank = (val >> 4) & 0x0F;
                    break;
                case 66: // GxROM
                    _prgBank = (val >> 4) & 0x03;
                    _chrBank = val & 0x03;
                    break;
                case 1: // MMC1
                    if ((val & 0x80) != 0) { _mmc1Shift = 0x10; _mmc1Ctrl |= 0x0C; return; }
                    bool done = (_mmc1Shift & 1) != 0;
                    _mmc1Shift = (_mmc1Shift >> 1) | ((val & 1) << 4);
                    if (done)
                    {
                        int reg = (addr >> 13) & 3;
                        int d = _mmc1Shift & 0x1F;
                        if (reg == 0)
                        {
                            _mmc1Ctrl = d;
                            int m = d & 3;
                            _mirrorMode = (m == 0) ? 2 : (m == 1) ? 3 : (m == 2) ? 1 : 0;
                        }
                        else if (reg == 1) _mmc1Chr0 = d;
                        else if (reg == 2) _mmc1Chr1 = d;
                        else _mmc1Prg = d & 0x0F;
                        _mmc1Shift = 0x10;
                    }
                    break;
                case 4: // MMC3
                    if (addr < 0xA000)
                    {
                        if ((addr & 1) == 0) _mmc3BankSel = val;
                        else _mmc3Regs[_mmc3BankSel & 7] = val;
                    }
                    else if (addr < 0xC000)
                    {
                        if ((addr & 1) == 0) _mirrorMode = (val & 1) != 0 ? 0 : 1; // 0=Vert, 1=Horiz in MMC3!
                    }
                    else if (addr < 0xE000)
                    {
                        if ((addr & 1) == 0) _mmc3IrqLatch = val;
                        else { _mmc3IrqCounter = 0; _mmc3IrqReload = true; }
                    }
                    else
                    {
                        if ((addr & 1) == 0) { _mmc3IrqEnabled = false; _irqPending = false; }
                        else _mmc3IrqEnabled = true;
                    }
                    break;
            }
        }

        private void ClockMmc3Irq()
        {
            if (_mapper != 4) return;
            if ((_ppuMask & 0x18) == 0) return;
            if (_mmc3IrqCounter == 0 || _mmc3IrqReload)
            {
                _mmc3IrqCounter = _mmc3IrqLatch;
                _mmc3IrqReload = false;
            }
            else
            {
                _mmc3IrqCounter--;
            }
            if (_mmc3IrqCounter == 0 && _mmc3IrqEnabled)
                _irqPending = true;
        }

        private int NtIndex(ushort addr)
        {
            int a = addr & 0x0FFF;
            if (_mirrorMode == 1) return (a & 0x03FF) | ((a & 0x0400) != 0 ? 0x400 : 0); // Vertical
            if (_mirrorMode == 2) return a & 0x03FF;                                     // Single 0
            if (_mirrorMode == 3) return 0x400 | (a & 0x03FF);                           // Single 1
            return (a & 0x03FF) | ((a & 0x0800) != 0 ? 0x400 : 0);                       // Horizontal
        }

        private byte PpuRead(ushort addr)
        {
            addr &= 0x3FFF;
            if (addr < 0x2000)
            {
                if (_chrRam) return _chr[addr];
                if (_mapper == 4) // MMC3 1KB/2KB CHR banking
                {
                    int a = ((_mmc3BankSel & 0x80) != 0) ? (addr ^ 0x1000) : addr;
                    int bank1k;
                    if (a < 0x0800) bank1k = (_mmc3Regs[0] & 0xFE) + ((a >> 10) & 1);
                    else if (a < 0x1000) bank1k = (_mmc3Regs[1] & 0xFE) + ((a >> 10) & 1);
                    else bank1k = _mmc3Regs[2 + ((a - 0x1000) >> 10)];
                    return _chr[((bank1k % _chr1kCount) * 1024) + (a & 0x03FF)];
                }
                if (_mapper == 1)
                {
                    if ((_mmc1Ctrl & 0x10) != 0)
                    {
                        int b = (addr < 0x1000) ? _mmc1Chr0 : _mmc1Chr1;
                        return _chr[((b * 4096) + (addr & 0x0FFF)) % _chr.Length];
                    }
                    int b8 = (_mmc1Chr0 >> 1) % Math.Max(1, _chrBanks);
                    return _chr[(b8 * 8192 + addr) % _chr.Length];
                }
                return _chr[(_chrBank * 8192 + addr) % _chr.Length];
            }
            if (addr < 0x3F00) return _vram[NtIndex(addr)];
            int pi = addr & 0x1F;
            if ((pi & 0x13) == 0x10) pi &= 0x0F;
            return _pal[pi];
        }

        private void PpuWrite(ushort addr, byte val)
        {
            addr &= 0x3FFF;
            if (addr < 0x2000) { if (_chrRam) _chr[addr] = val; return; }
            if (addr < 0x3F00) { _vram[NtIndex(addr)] = val; return; }
            int pi = addr & 0x1F;
            if ((pi & 0x13) == 0x10) pi &= 0x0F;
            _pal[pi] = (byte)(val & 0x3F);
        }

        private byte Read(ushort addr)
        {
            if (addr < 0x2000) return _ram[addr & 0x07FF];
            if (addr < 0x4000)
            {
                switch (addr & 7)
                {
                    case 2:
                        byte st = _ppuStatus;
                        _ppuStatus &= 0x7F;
                        _wLatch = false;
                        return st;
                    case 4: return _oam[_oamAddr];
                    case 7:
                        ushort va = (ushort)(_vAddr & 0x3FFF);
                        byte res;
                        if (va >= 0x3F00) { res = PpuRead(va); _ppuBuf = PpuRead((ushort)(va - 0x1000)); }
                        else { res = _ppuBuf; _ppuBuf = PpuRead(va); }
                        _vAddr = (ushort)((_vAddr + (((_ppuCtrl & 4) != 0) ? 32 : 1)) & 0x7FFF);
                        return res;
                    default: return 0;
                }
            }
            if (addr == 0x4015)
            {
                byte s = 0;
                if (_p1Len > 0) s |= 1;
                if (_p2Len > 0) s |= 2;
                if (_triLen > 0) s |= 4;
                if (_noiLen > 0) s |= 8;
                return s;
            }
            if (addr == 0x4016)
            {
                if (_joyStrobe) return (byte)((_joyState & 1) | 0x40);
                byte b = (byte)((_joyShift & 1) | 0x40);
                _joyShift = (byte)((_joyShift >> 1) | 0x80);
                return b;
            }
            if (addr == 0x4017) return 0x40;
            if (addr >= 0x6000 && addr < 0x8000) return _sram[addr - 0x6000];
            if (addr >= 0x8000) return ReadPrg(addr);
            return 0;
        }

        private void Write(ushort addr, byte val)
        {
            if (addr < 0x2000) { _ram[addr & 0x07FF] = val; return; }
            if (addr < 0x4000)
            {
                switch (addr & 7)
                {
                    case 0: // PPUCTRL
                        _ppuCtrl = val;
                        _tAddr = (ushort)((_tAddr & 0xF3FF) | ((val & 3) << 10));
                        break;
                    case 1: _ppuMask = val; break;
                    case 3: _oamAddr = val; break;
                    case 4: _oam[_oamAddr++] = val; break;
                    case 5: // PPUSCROLL (Loopy t + fineX)
                        if (!_wLatch)
                        {
                            _fineX = (byte)(val & 7);
                            _tAddr = (ushort)((_tAddr & 0xFFE0) | (val >> 3));
                            _wLatch = true;
                        }
                        else
                        {
                            _tAddr = (ushort)((_tAddr & 0x8C1F) | ((val & 7) << 12) | ((val & 0xF8) << 2));
                            _wLatch = false;
                        }
                        break;
                    case 6: // PPUADDR (Loopy t -> v)
                        if (!_wLatch)
                        {
                            _tAddr = (ushort)((_tAddr & 0x00FF) | ((val & 0x3F) << 8));
                            _wLatch = true;
                        }
                        else
                        {
                            _tAddr = (ushort)((_tAddr & 0xFF00) | val);
                            _vAddr = _tAddr;
                            _wLatch = false;
                        }
                        break;
                    case 7:
                        PpuWrite(_vAddr, val);
                        _vAddr = (ushort)((_vAddr + (((_ppuCtrl & 4) != 0) ? 32 : 1)) & 0x7FFF);
                        break;
                }
                return;
            }
            if (addr == 0x4014) // OAM DMA
            {
                ushort baseA = (ushort)(val << 8);
                for (int i = 0; i < 256; i++) _oam[(_oamAddr + i) & 0xFF] = Read((ushort)(baseA + i));
                _extraCycles += 513;
                return;
            }
            if (addr == 0x4016)
            {
                bool ns = (val & 1) != 0;
                if (_joyStrobe && !ns) _joyShift = _joyState;
                _joyStrobe = ns;
                return;
            }
            if (addr >= 0x4000 && addr <= 0x4017)
            {
                int r = addr - 0x4000;
                _apu[r] = val;
                if (r == 3) _p1Len = Math.Max(8, (val >> 3) * 2);
                else if (r == 7) _p2Len = Math.Max(8, (val >> 3) * 2);
                else if (r == 11) _triLen = Math.Max(8, (val >> 3) * 2);
                else if (r == 15) _noiLen = Math.Max(6, (val >> 3));
                else if (r == 0x15)
                {
                    if ((val & 1) == 0) _p1Len = 0;
                    if ((val & 2) == 0) _p2Len = 0;
                    if ((val & 4) == 0) _triLen = 0;
                    if ((val & 8) == 0) _noiLen = 0;
                }
                return;
            }
            if (addr >= 0x6000 && addr < 0x8000) { _sram[addr - 0x6000] = val; return; }
            if (addr >= 0x8000) WriteMapper(addr, val);
        }

        private ushort Read16(ushort a) { return (ushort)(Read(a) | (Read((ushort)(a + 1)) << 8)); }
        private void Push(byte v) { _ram[0x100 + _sp--] = v; }
        private byte Pull() { return _ram[0x100 + ++_sp]; }
        private void Push16(ushort v) { Push((byte)(v >> 8)); Push((byte)(v & 0xFF)); }
        private ushort Pull16() { byte lo = Pull(); byte hi = Pull(); return (ushort)(lo | (hi << 8)); }
        private void SetZN(byte v) { _p = (byte)((_p & ~(FZ | FN)) | (v == 0 ? FZ : 0) | (v & FN)); }

        private ushort AddrZP() { return Read(_pc++); }
        private ushort AddrZPX() { return (byte)(Read(_pc++) + _x); }
        private ushort AddrZPY() { return (byte)(Read(_pc++) + _y); }
        private ushort AddrAbs() { ushort a = Read16(_pc); _pc += 2; return a; }
        private ushort AddrAbsX() { ushort a = (ushort)(Read16(_pc) + _x); _pc += 2; return a; }
        private ushort AddrAbsY() { ushort a = (ushort)(Read16(_pc) + _y); _pc += 2; return a; }
        private ushort AddrIndX() { byte zp = (byte)(Read(_pc++) + _x); return (ushort)(_ram[zp] | (_ram[(byte)(zp + 1)] << 8)); }
        private ushort AddrIndY() { byte zp = Read(_pc++); ushort b = (ushort)(_ram[zp] | (_ram[(byte)(zp + 1)] << 8)); return (ushort)(b + _y); }

        private void Adc(byte v)
        {
            int sum = _a + v + ((_p & FC) != 0 ? 1 : 0);
            _p = (byte)((_p & ~(FC | FV)) | (sum > 0xFF ? FC : 0) | ((~(_a ^ v) & (_a ^ sum) & 0x80) != 0 ? FV : 0));
            _a = (byte)sum; SetZN(_a);
        }
        private void Sbc(byte v) { Adc((byte)~v); }
        private void Cmp(byte r, byte v)
        {
            _p = (byte)((_p & ~FC) | (r >= v ? FC : 0));
            SetZN((byte)(r - v));
        }
        private void Branch(bool cond)
        {
            sbyte off = (sbyte)Read(_pc++);
            if (cond) { _pc = (ushort)(_pc + off); _extraCycles += 1; }
        }

        private int StepCpu()
        {
            if (_irqPending && (_p & FI) == 0)
            {
                _irqPending = false;
                Push16(_pc);
                Push((byte)((_p & ~FB) | FU));
                _p |= FI;
                _pc = Read16(0xFFFE);
                return 7;
            }

            byte op = Read(_pc++);
            ushort a; byte v;
            switch (op)
            {
                case 0xA9: _a = Read(_pc++); SetZN(_a); return 2;
                case 0xA5: _a = Read(AddrZP()); SetZN(_a); return 3;
                case 0xB5: _a = Read(AddrZPX()); SetZN(_a); return 4;
                case 0xAD: _a = Read(AddrAbs()); SetZN(_a); return 4;
                case 0xBD: _a = Read(AddrAbsX()); SetZN(_a); return 4;
                case 0xB9: _a = Read(AddrAbsY()); SetZN(_a); return 4;
                case 0xA1: _a = Read(AddrIndX()); SetZN(_a); return 6;
                case 0xB1: _a = Read(AddrIndY()); SetZN(_a); return 5;

                case 0xA2: _x = Read(_pc++); SetZN(_x); return 2;
                case 0xA6: _x = Read(AddrZP()); SetZN(_x); return 3;
                case 0xB6: _x = Read(AddrZPY()); SetZN(_x); return 4;
                case 0xAE: _x = Read(AddrAbs()); SetZN(_x); return 4;
                case 0xBE: _x = Read(AddrAbsY()); SetZN(_x); return 4;

                case 0xA0: _y = Read(_pc++); SetZN(_y); return 2;
                case 0xA4: _y = Read(AddrZP()); SetZN(_y); return 3;
                case 0xB4: _y = Read(AddrZPX()); SetZN(_y); return 4;
                case 0xAC: _y = Read(AddrAbs()); SetZN(_y); return 4;
                case 0xBC: _y = Read(AddrAbsX()); SetZN(_y); return 4;

                case 0x85: Write(AddrZP(), _a); return 3;
                case 0x95: Write(AddrZPX(), _a); return 4;
                case 0x8D: Write(AddrAbs(), _a); return 4;
                case 0x9D: Write(AddrAbsX(), _a); return 5;
                case 0x99: Write(AddrAbsY(), _a); return 5;
                case 0x81: Write(AddrIndX(), _a); return 6;
                case 0x91: Write(AddrIndY(), _a); return 6;

                case 0x86: Write(AddrZP(), _x); return 3;
                case 0x96: Write(AddrZPY(), _x); return 4;
                case 0x8E: Write(AddrAbs(), _x); return 4;

                case 0x84: Write(AddrZP(), _y); return 3;
                case 0x94: Write(AddrZPX(), _y); return 4;
                case 0x8C: Write(AddrAbs(), _y); return 4;

                case 0xAA: _x = _a; SetZN(_x); return 2;
                case 0xA8: _y = _a; SetZN(_y); return 2;
                case 0xBA: _x = _sp; SetZN(_x); return 2;
                case 0x8A: _a = _x; SetZN(_a); return 2;
                case 0x9A: _sp = _x; return 2;
                case 0x98: _a = _y; SetZN(_a); return 2;

                case 0x48: Push(_a); return 3;
                case 0x08: Push((byte)(_p | FB | FU)); return 3;
                case 0x68: _a = Pull(); SetZN(_a); return 4;
                case 0x28: _p = (byte)((Pull() & ~FB) | FU); return 4;

                case 0x29: _a &= Read(_pc++); SetZN(_a); return 2;
                case 0x25: _a &= Read(AddrZP()); SetZN(_a); return 3;
                case 0x35: _a &= Read(AddrZPX()); SetZN(_a); return 4;
                case 0x2D: _a &= Read(AddrAbs()); SetZN(_a); return 4;
                case 0x3D: _a &= Read(AddrAbsX()); SetZN(_a); return 4;
                case 0x39: _a &= Read(AddrAbsY()); SetZN(_a); return 4;
                case 0x21: _a &= Read(AddrIndX()); SetZN(_a); return 6;
                case 0x31: _a &= Read(AddrIndY()); SetZN(_a); return 5;

                case 0x09: _a |= Read(_pc++); SetZN(_a); return 2;
                case 0x05: _a |= Read(AddrZP()); SetZN(_a); return 3;
                case 0x15: _a |= Read(AddrZPX()); SetZN(_a); return 4;
                case 0x0D: _a |= Read(AddrAbs()); SetZN(_a); return 4;
                case 0x1D: _a |= Read(AddrAbsX()); SetZN(_a); return 4;
                case 0x19: _a |= Read(AddrAbsY()); SetZN(_a); return 4;
                case 0x01: _a |= Read(AddrIndX()); SetZN(_a); return 6;
                case 0x11: _a |= Read(AddrIndY()); SetZN(_a); return 5;

                case 0x49: _a ^= Read(_pc++); SetZN(_a); return 2;
                case 0x45: _a ^= Read(AddrZP()); SetZN(_a); return 3;
                case 0x55: _a ^= Read(AddrZPX()); SetZN(_a); return 4;
                case 0x4D: _a ^= Read(AddrAbs()); SetZN(_a); return 4;
                case 0x5D: _a ^= Read(AddrAbsX()); SetZN(_a); return 4;
                case 0x59: _a ^= Read(AddrAbsY()); SetZN(_a); return 4;
                case 0x41: _a ^= Read(AddrIndX()); SetZN(_a); return 6;
                case 0x51: _a ^= Read(AddrIndY()); SetZN(_a); return 5;

                case 0x24: v = Read(AddrZP()); _p = (byte)((_p & ~(FZ | FV | FN)) | ((_a & v) == 0 ? FZ : 0) | (v & (FV | FN))); return 3;
                case 0x2C: v = Read(AddrAbs()); _p = (byte)((_p & ~(FZ | FV | FN)) | ((_a & v) == 0 ? FZ : 0) | (v & (FV | FN))); return 4;

                case 0x69: Adc(Read(_pc++)); return 2;
                case 0x65: Adc(Read(AddrZP())); return 3;
                case 0x75: Adc(Read(AddrZPX())); return 4;
                case 0x6D: Adc(Read(AddrAbs())); return 4;
                case 0x7D: Adc(Read(AddrAbsX())); return 4;
                case 0x79: Adc(Read(AddrAbsY())); return 4;
                case 0x61: Adc(Read(AddrIndX())); return 6;
                case 0x71: Adc(Read(AddrIndY())); return 5;

                case 0xE9: case 0xEB: Sbc(Read(_pc++)); return 2;
                case 0xE5: Sbc(Read(AddrZP())); return 3;
                case 0xF5: Sbc(Read(AddrZPX())); return 4;
                case 0xED: Sbc(Read(AddrAbs())); return 4;
                case 0xFD: Sbc(Read(AddrAbsX())); return 4;
                case 0xF9: Sbc(Read(AddrAbsY())); return 4;
                case 0xE1: Sbc(Read(AddrIndX())); return 6;
                case 0xF1: Sbc(Read(AddrIndY())); return 5;

                case 0xC9: Cmp(_a, Read(_pc++)); return 2;
                case 0xC5: Cmp(_a, Read(AddrZP())); return 3;
                case 0xD5: Cmp(_a, Read(AddrZPX())); return 4;
                case 0xCD: Cmp(_a, Read(AddrAbs())); return 4;
                case 0xDD: Cmp(_a, Read(AddrAbsX())); return 4;
                case 0xD9: Cmp(_a, Read(AddrAbsY())); return 4;
                case 0xC1: Cmp(_a, Read(AddrIndX())); return 6;
                case 0xD1: Cmp(_a, Read(AddrIndY())); return 5;

                case 0xE0: Cmp(_x, Read(_pc++)); return 2;
                case 0xE4: Cmp(_x, Read(AddrZP())); return 3;
                case 0xEC: Cmp(_x, Read(AddrAbs())); return 4;
                case 0xC0: Cmp(_y, Read(_pc++)); return 2;
                case 0xC4: Cmp(_y, Read(AddrZP())); return 3;
                case 0xCC: Cmp(_y, Read(AddrAbs())); return 4;

                case 0xE6: a = AddrZP(); v = (byte)(Read(a) + 1); Write(a, v); SetZN(v); return 5;
                case 0xF6: a = AddrZPX(); v = (byte)(Read(a) + 1); Write(a, v); SetZN(v); return 6;
                case 0xEE: a = AddrAbs(); v = (byte)(Read(a) + 1); Write(a, v); SetZN(v); return 6;
                case 0xFE: a = AddrAbsX(); v = (byte)(Read(a) + 1); Write(a, v); SetZN(v); return 7;
                case 0xE8: _x++; SetZN(_x); return 2;
                case 0xC8: _y++; SetZN(_y); return 2;

                case 0xC6: a = AddrZP(); v = (byte)(Read(a) - 1); Write(a, v); SetZN(v); return 5;
                case 0xD6: a = AddrZPX(); v = (byte)(Read(a) - 1); Write(a, v); SetZN(v); return 6;
                case 0xCE: a = AddrAbs(); v = (byte)(Read(a) - 1); Write(a, v); SetZN(v); return 6;
                case 0xDE: a = AddrAbsX(); v = (byte)(Read(a) - 1); Write(a, v); SetZN(v); return 7;
                case 0xCA: _x--; SetZN(_x); return 2;
                case 0x88: _y--; SetZN(_y); return 2;

                case 0x0A: _p = (byte)((_p & ~FC) | ((_a >> 7) & 1)); _a <<= 1; SetZN(_a); return 2;
                case 0x06: a = AddrZP(); v = Read(a); _p = (byte)((_p & ~FC) | ((v >> 7) & 1)); v <<= 1; Write(a, v); SetZN(v); return 5;
                case 0x16: a = AddrZPX(); v = Read(a); _p = (byte)((_p & ~FC) | ((v >> 7) & 1)); v <<= 1; Write(a, v); SetZN(v); return 6;
                case 0x0E: a = AddrAbs(); v = Read(a); _p = (byte)((_p & ~FC) | ((v >> 7) & 1)); v <<= 1; Write(a, v); SetZN(v); return 6;
                case 0x1E: a = AddrAbsX(); v = Read(a); _p = (byte)((_p & ~FC) | ((v >> 7) & 1)); v <<= 1; Write(a, v); SetZN(v); return 7;

                case 0x4A: _p = (byte)((_p & ~FC) | (_a & 1)); _a >>= 1; SetZN(_a); return 2;
                case 0x46: a = AddrZP(); v = Read(a); _p = (byte)((_p & ~FC) | (v & 1)); v >>= 1; Write(a, v); SetZN(v); return 5;
                case 0x56: a = AddrZPX(); v = Read(a); _p = (byte)((_p & ~FC) | (v & 1)); v >>= 1; Write(a, v); SetZN(v); return 6;
                case 0x4E: a = AddrAbs(); v = Read(a); _p = (byte)((_p & ~FC) | (v & 1)); v >>= 1; Write(a, v); SetZN(v); return 6;
                case 0x5E: a = AddrAbsX(); v = Read(a); _p = (byte)((_p & ~FC) | (v & 1)); v >>= 1; Write(a, v); SetZN(v); return 7;

                case 0x2A: { byte c = (byte)(_p & FC); _p = (byte)((_p & ~FC) | ((_a >> 7) & 1)); _a = (byte)((_a << 1) | c); SetZN(_a); return 2; }
                case 0x26: a = AddrZP(); v = Read(a); { byte c = (byte)(_p & FC); _p = (byte)((_p & ~FC) | ((v >> 7) & 1)); v = (byte)((v << 1) | c); } Write(a, v); SetZN(v); return 5;
                case 0x36: a = AddrZPX(); v = Read(a); { byte c = (byte)(_p & FC); _p = (byte)((_p & ~FC) | ((v >> 7) & 1)); v = (byte)((v << 1) | c); } Write(a, v); SetZN(v); return 6;
                case 0x2E: a = AddrAbs(); v = Read(a); { byte c = (byte)(_p & FC); _p = (byte)((_p & ~FC) | ((v >> 7) & 1)); v = (byte)((v << 1) | c); } Write(a, v); SetZN(v); return 6;
                case 0x3E: a = AddrAbsX(); v = Read(a); { byte c = (byte)(_p & FC); _p = (byte)((_p & ~FC) | ((v >> 7) & 1)); v = (byte)((v << 1) | c); } Write(a, v); SetZN(v); return 7;

                case 0x6A: { byte c = (byte)((_p & FC) << 7); _p = (byte)((_p & ~FC) | (_a & 1)); _a = (byte)((_a >> 1) | c); SetZN(_a); return 2; }
                case 0x66: a = AddrZP(); v = Read(a); { byte c = (byte)((_p & FC) << 7); _p = (byte)((_p & ~FC) | (v & 1)); v = (byte)((v >> 1) | c); } Write(a, v); SetZN(v); return 5;
                case 0x76: a = AddrZPX(); v = Read(a); { byte c = (byte)((_p & FC) << 7); _p = (byte)((_p & ~FC) | (v & 1)); v = (byte)((v >> 1) | c); } Write(a, v); SetZN(v); return 6;
                case 0x6E: a = AddrAbs(); v = Read(a); { byte c = (byte)((_p & FC) << 7); _p = (byte)((_p & ~FC) | (v & 1)); v = (byte)((v >> 1) | c); } Write(a, v); SetZN(v); return 6;
                case 0x7E: a = AddrAbsX(); v = Read(a); { byte c = (byte)((_p & FC) << 7); _p = (byte)((_p & ~FC) | (v & 1)); v = (byte)((v >> 1) | c); } Write(a, v); SetZN(v); return 7;

                case 0x4C: _pc = Read16(_pc); return 3;
                case 0x6C:
                    a = Read16(_pc);
                    ushort hiA = (ushort)((a & 0xFF00) | ((a + 1) & 0x00FF));
                    _pc = (ushort)(Read(a) | (Read(hiA) << 8));
                    return 5;
                case 0x20: a = Read16(_pc); _pc++; Push16(_pc); _pc = a; return 6;
                case 0x60: _pc = (ushort)(Pull16() + 1); return 6;
                case 0x40: _p = (byte)((Pull() & ~FB) | FU); _pc = Pull16(); return 6;
                case 0x00: _pc++; Push16(_pc); Push((byte)(_p | FB | FU)); _p |= FI; _pc = Read16(0xFFFE); return 7;

                case 0x10: Branch((_p & FN) == 0); return 2;
                case 0x30: Branch((_p & FN) != 0); return 2;
                case 0x50: Branch((_p & FV) == 0); return 2;
                case 0x70: Branch((_p & FV) != 0); return 2;
                case 0x90: Branch((_p & FC) == 0); return 2;
                case 0xB0: Branch((_p & FC) != 0); return 2;
                case 0xD0: Branch((_p & FZ) == 0); return 2;
                case 0xF0: Branch((_p & FZ) != 0); return 2;

                case 0x18: _p &= unchecked((byte)~FC); return 2;
                case 0x38: _p |= FC; return 2;
                case 0x58: _p &= unchecked((byte)~FI); return 2;
                case 0x78: _p |= FI; return 2;
                case 0xB8: _p &= unchecked((byte)~FV); return 2;
                case 0xD8: _p &= unchecked((byte)~FD); return 2;
                case 0xF8: _p |= FD; return 2;
                case 0xEA: return 2;

                // Common unofficial NOPs used by some commercial NES ROMs
                case 0x1A: case 0x3A: case 0x5A: case 0x7A: case 0xDA: case 0xFA: return 2;
                case 0x80: case 0x82: case 0x89: case 0xC2: case 0xE2: _pc++; return 2;
                case 0x04: case 0x44: case 0x64: _pc++; return 3;
                case 0x14: case 0x34: case 0x54: case 0x74: case 0xD4: case 0xF4: _pc++; return 4;
                case 0x0C: _pc += 2; return 4;
                case 0x1C: case 0x3C: case 0x5C: case 0x7C: case 0xDC: case 0xFC: _pc += 2; return 4;
                default: return 2;
            }
        }

        private void TriggerNmi()
        {
            Push16(_pc);
            Push((byte)((_p & ~FB) | FU));
            _p |= FI;
            _pc = Read16(0xFFFA);
            _extraCycles += 7;
        }

        private void IncrementLoopyY()
        {
            if ((_vAddr & 0x7000) != 0x7000)
                _vAddr += 0x1000;
            else
            {
                _vAddr &= 0x0FFF;
                int y = (_vAddr & 0x03E0) >> 5;
                if (y == 29) { y = 0; _vAddr ^= 0x0800; }
                else if (y == 31) y = 0;
                else y++;
                _vAddr = (ushort)((_vAddr & ~0x03E0) | (y << 5));
            }
        }

        private void RenderScanline(int y)
        {
            int rowOff = y * 256;
            uint bgCol = Palette[_pal[0] & 0x3F];
            for (int x = 0; x < 256; x++)
            {
                _fb[rowOff + x] = bgCol;
                _bgOpaque[x] = 0;
            }

            // Copy horizontal scroll bits from t -> v at start of each scanline when rendering enabled
            if ((_ppuMask & 0x18) != 0)
                _vAddr = (ushort)((_vAddr & ~0x041F) | (_tAddr & 0x041F));

            if ((_ppuMask & 0x08) != 0)
            {
                ushort patBase = (ushort)(((_ppuCtrl & 0x10) != 0) ? 0x1000 : 0x0000);
                int coarseX = _vAddr & 0x1F;
                int coarseY = (_vAddr >> 5) & 0x1F;
                int nt = (_vAddr >> 10) & 3;
                int fineY = (_vAddr >> 12) & 7;
                int startX = ((_ppuMask & 0x02) != 0) ? 0 : 8;

                int x = 0;
                int fx = _fineX;
                while (x < 256)
                {
                    ushort ntBase = (ushort)(0x2000 + nt * 0x400);
                    byte tile = PpuRead((ushort)(ntBase + coarseY * 32 + coarseX));
                    byte attr = PpuRead((ushort)(ntBase + 0x3C0 + (coarseY >> 2) * 8 + (coarseX >> 2)));
                    int shift = ((coarseY & 2) << 1) | (coarseX & 2);
                    int palIdx = (attr >> shift) & 3;

                    ushort pa = (ushort)(patBase + tile * 16 + fineY);
                    byte lo = PpuRead(pa);
                    byte hi = PpuRead((ushort)(pa + 8));

                    for (; fx < 8 && x < 256; fx++, x++)
                    {
                        if (x < startX) continue;
                        int bit = 7 - fx;
                        int c = ((lo >> bit) & 1) | (((hi >> bit) & 1) << 1);
                        if (c != 0)
                        {
                            _fb[rowOff + x] = Palette[_pal[palIdx * 4 + c] & 0x3F];
                            _bgOpaque[x] = 1;
                        }
                    }
                    fx = 0;
                    coarseX++;
                    if (coarseX == 32) { coarseX = 0; nt ^= 1; }
                }
            }

            if ((_ppuMask & 0x10) != 0)
            {
                bool tall = (_ppuCtrl & 0x20) != 0;
                ushort spBase = (ushort)(((_ppuCtrl & 0x08) != 0) ? 0x1000 : 0x0000);
                int h = tall ? 16 : 8;
                int startX = ((_ppuMask & 0x04) != 0) ? 0 : 8;

                for (int i = 63; i >= 0; i--)
                {
                    int sy = _oam[i * 4] + 1;
                    if (y < sy || y >= sy + h) continue;
                    byte tile = _oam[i * 4 + 1];
                    byte attr = _oam[i * 4 + 2];
                    int sx = _oam[i * 4 + 3];
                    int palIdx = attr & 3;
                    bool behindBg = (attr & 0x20) != 0;
                    bool flipH = (attr & 0x40) != 0;
                    bool flipV = (attr & 0x80) != 0;
                    int sr = flipV ? (h - 1 - (y - sy)) : (y - sy);

                    ushort pa;
                    if (tall)
                        pa = (ushort)(((tile & 1) * 0x1000) + ((tile & 0xFE) + (sr >= 8 ? 1 : 0)) * 16 + (sr & 7));
                    else
                        pa = (ushort)(spBase + tile * 16 + sr);

                    byte lo = PpuRead(pa);
                    byte hi = PpuRead((ushort)(pa + 8));
                    for (int col = 0; col < 8; col++)
                    {
                        int px = sx + col;
                        if (px < startX || px >= 256) continue;
                        int bit = flipH ? col : (7 - col);
                        int c = ((lo >> bit) & 1) | (((hi >> bit) & 1) << 1);
                        if (c == 0) continue;

                        // Authentic pixel-accurate Sprite-0 Hit detection!
                        if (i == 0 && _bgOpaque[px] != 0 && px < 255)
                            _ppuStatus |= 0x40;

                        if (!behindBg || _bgOpaque[px] == 0)
                            _fb[rowOff + px] = Palette[_pal[16 + palIdx * 4 + c] & 0x3F];
                    }
                }
            }

            if ((_ppuMask & 0x18) != 0)
            {
                IncrementLoopyY();
                ClockMmc3Irq();
            }
        }

        private void RunScanlineCycles(int target)
        {
            int c = _extraCycles;
            _extraCycles = 0;
            while (c < target)
            {
                c += StepCpu();
                if (_extraCycles > 0) { c += _extraCycles; _extraCycles = 0; }
            }
            _extraCycles = c - target;
        }

        private void RenderAudio(short[] buf, int count)
        {
            if (buf == null || count <= 0) return;
            const double sr = 22050.0;
            byte en = _apu[0x15];

            int t1 = _apu[2] | ((_apu[3] & 7) << 8);
            double f1 = t1 >= 8 ? (1789773.0 / (16.0 * (t1 + 1))) : 0;
            double v1 = ((en & 1) != 0 && _p1Len > 0) ? ((_apu[0] & 0x0F) / 15.0) : 0;
            byte d1 = DutyTable[(_apu[0] >> 6) & 3];

            int t2 = _apu[6] | ((_apu[7] & 7) << 8);
            double f2 = t2 >= 8 ? (1789773.0 / (16.0 * (t2 + 1))) : 0;
            double v2 = ((en & 2) != 0 && _p2Len > 0) ? ((_apu[4] & 0x0F) / 15.0) : 0;
            byte d2 = DutyTable[(_apu[4] >> 6) & 3];

            int t3 = _apu[10] | ((_apu[11] & 7) << 8);
            double f3 = t3 >= 4 ? (1789773.0 / (32.0 * (t3 + 1))) : 0;
            double v3 = ((en & 4) != 0 && _triLen > 0 && (_apu[8] & 0x7F) != 0) ? 0.50 : 0;

            double v4 = ((en & 8) != 0 && _noiLen > 0) ? ((_apu[12] & 0x0F) / 15.0) * 0.30 : 0;

            for (int i = 0; i < count; i++)
            {
                double s = 0;
                if (f1 > 30 && f1 < 9000 && v1 > 0)
                {
                    _p1Phase = (_p1Phase + f1 / sr) % 1.0;
                    s += (((d1 >> (int)(_p1Phase * 8)) & 1) != 0 ? 1.0 : -1.0) * v1 * 0.26;
                }
                if (f2 > 30 && f2 < 9000 && v2 > 0)
                {
                    _p2Phase = (_p2Phase + f2 / sr) % 1.0;
                    s += (((d2 >> (int)(_p2Phase * 8)) & 1) != 0 ? 1.0 : -1.0) * v2 * 0.24;
                }
                if (f3 > 30 && f3 < 9000 && v3 > 0)
                {
                    _triPhase = (_triPhase + f3 / sr) % 1.0;
                    s += (Math.Abs(_triPhase * 4.0 - 2.0) - 1.0) * v3 * 0.28;
                }
                if (v4 > 0)
                {
                    if ((i & 3) == 0) { uint fb = (_lfsr ^ (_lfsr >> 1)) & 1; _lfsr = (_lfsr >> 1) | (fb << 14); }
                    s += ((_lfsr & 1) != 0 ? 1.0 : -1.0) * v4;
                }
                int iv = (int)(s * 24000.0);
                if (iv > 32767) iv = 32767; else if (iv < -32768) iv = -32768;
                buf[i] = (short)iv;
            }
            if (_p1Len > 0 && (_apu[0] & 0x20) == 0) _p1Len--;
            if (_p2Len > 0 && (_apu[4] & 0x20) == 0) _p2Len--;
            if (_triLen > 0 && (_apu[8] & 0x80) == 0) _triLen--;
            if (_noiLen > 0 && (_apu[12] & 0x20) == 0) _noiLen--;
        }

        public void StepFrame(int joyMask, short[] audioOut, int audioSamples)
        {
            _joyState = (byte)joyMask;

            // Pre-render scanline (-1 / 261): clear VBlank & Sprite 0 Hit, copy full t -> v
            _ppuStatus &= 0x1F;
            if ((_ppuMask & 0x18) != 0)
                _vAddr = _tAddr;
            RunScanlineCycles(114);

            // Visible scanlines 0..239 (scanline-accurate scroll, Sprite-0 Hit & MMC3 IRQ!)
            for (int y = 0; y < 240; y++)
            {
                RenderScanline(y);
                RunScanlineCycles((y % 3 == 0) ? 114 : 113);
            }

            // Post-render scanline 240
            RunScanlineCycles(114);

            // VBlank scanlines 241..260
            _ppuStatus |= 0x80;
            if ((_ppuCtrl & 0x80) != 0) TriggerNmi();
            for (int y = 241; y <= 260; y++)
                RunScanlineCycles(114);

            RenderAudio(audioOut, audioSamples);
        }

        public byte[] SaveState()
        {
            using (MemoryStream ms = new MemoryStream())
            using (BinaryWriter bw = new BinaryWriter(ms))
            {
                bw.Write(0x3253454E); // NES2
                bw.Write(_a); bw.Write(_x); bw.Write(_y); bw.Write(_sp); bw.Write(_p); bw.Write(_pc);
                bw.Write(_ppuCtrl); bw.Write(_ppuMask); bw.Write(_ppuStatus); bw.Write(_oamAddr); bw.Write(_ppuBuf);
                bw.Write(_wLatch); bw.Write(_vAddr); bw.Write(_tAddr); bw.Write(_fineX);
                bw.Write(_prgBank); bw.Write(_chrBank); bw.Write(_mmc1Shift); bw.Write(_mmc1Ctrl);
                bw.Write(_mmc1Chr0); bw.Write(_mmc1Chr1); bw.Write(_mmc1Prg); bw.Write(_mirrorMode);
                bw.Write(_mmc3BankSel);
                for (int i = 0; i < 8; i++) bw.Write(_mmc3Regs[i]);
                bw.Write(_mmc3IrqLatch); bw.Write(_mmc3IrqCounter); bw.Write(_mmc3IrqReload); bw.Write(_mmc3IrqEnabled);
                bw.Write(_ram); bw.Write(_vram); bw.Write(_oam); bw.Write(_pal); bw.Write(_sram);
                if (_chrRam) { bw.Write(true); bw.Write(_chr); } else bw.Write(false);
                return ms.ToArray();
            }
        }

        public bool LoadState(byte[] data)
        {
            if (data == null || data.Length < 64) return false;
            try
            {
                using (MemoryStream ms = new MemoryStream(data))
                using (BinaryReader br = new BinaryReader(ms))
                {
                    if (br.ReadInt32() != 0x3253454E) return false;
                    _a = br.ReadByte(); _x = br.ReadByte(); _y = br.ReadByte(); _sp = br.ReadByte(); _p = br.ReadByte(); _pc = br.ReadUInt16();
                    _ppuCtrl = br.ReadByte(); _ppuMask = br.ReadByte(); _ppuStatus = br.ReadByte(); _oamAddr = br.ReadByte(); _ppuBuf = br.ReadByte();
                    _wLatch = br.ReadBoolean(); _vAddr = br.ReadUInt16(); _tAddr = br.ReadUInt16(); _fineX = br.ReadByte();
                    _prgBank = br.ReadInt32(); _chrBank = br.ReadInt32(); _mmc1Shift = br.ReadInt32(); _mmc1Ctrl = br.ReadInt32();
                    _mmc1Chr0 = br.ReadInt32(); _mmc1Chr1 = br.ReadInt32(); _mmc1Prg = br.ReadInt32(); _mirrorMode = br.ReadInt32();
                    _mmc3BankSel = br.ReadInt32();
                    for (int i = 0; i < 8; i++) _mmc3Regs[i] = br.ReadInt32();
                    _mmc3IrqLatch = br.ReadByte(); _mmc3IrqCounter = br.ReadByte(); _mmc3IrqReload = br.ReadBoolean(); _mmc3IrqEnabled = br.ReadBoolean();
                    Buffer.BlockCopy(br.ReadBytes(2048), 0, _ram, 0, 2048);
                    Buffer.BlockCopy(br.ReadBytes(2048), 0, _vram, 0, 2048);
                    Buffer.BlockCopy(br.ReadBytes(256), 0, _oam, 0, 256);
                    Buffer.BlockCopy(br.ReadBytes(32), 0, _pal, 0, 32);
                    Buffer.BlockCopy(br.ReadBytes(8192), 0, _sram, 0, 8192);
                    if (br.ReadBoolean() && _chrRam) Buffer.BlockCopy(br.ReadBytes(8192), 0, _chr, 0, 8192);
                    return true;
                }
            }
            catch { return false; }
        }
    }

    // =========================================================================
    // 2. COMMERCIAL-GRADE GAME BOY / GBC (DMG) CORE
    //    Sharp LR35902 + Full STAT Modes + BG/Window/Sprites + MBC0/1/2/3/5 + SRAM
    // =========================================================================
    public class GameBoyCore : IRetroCore
    {
        public string SystemName { get { return "Game Boy"; } }
        public string CoreDetails
        {
            get
            {
                return string.Format("Game Boy MBC{0} • ROM {1}KB • RAM {2}KB",
                    _mbcType, _rom.Length / 1024, _eram.Length / 1024);
            }
        }
        public int Width { get { return 160; } }
        public int Height { get { return 144; } }
        public uint[] Framebuffer { get { return _fb; } }

        private static readonly uint[][] Palettes = new uint[][]
        {
            new uint[] { 0xFF9BBC0F, 0xFF8BAC0F, 0xFF306230, 0xFF0F380F }, // Classic DMG Green
            new uint[] { 0xFFF8F8F8, 0xFFA8A8A8, 0xFF545454, 0xFF101010 }, // Pocket Gray
            new uint[] { 0xFFFFF4D6, 0xFFE69F52, 0xFF9E472A, 0xFF2B1312 }, // SGB Warm Amber
            new uint[] { 0xFFE0F8FF, 0xFF7DD3FC, 0xFF0284C7, 0xFF082F49 }, // Liquid Aqua
        };
        public int PaletteIndex = 0;

        private readonly uint[] _fb = new uint[160 * 144];
        private readonly byte[] _bgIdxLine = new byte[160];
        private byte[] _rom = new byte[32768];
        private readonly byte[] _vram = new byte[8192];
        private readonly byte[] _eram = new byte[32768]; // 4 banks x 8KB
        private readonly byte[] _wram = new byte[8192];
        private readonly byte[] _oam = new byte[160];
        private readonly byte[] _io = new byte[128];
        private readonly byte[] _hram = new byte[128];
        private byte _ie;

        private int _mbcType = 0; // 0, 1, 2, 3, 5
        private int _romBank = 1;
        private int _romBankHi = 0;
        private int _ramBank = 0;
        private int _mbc1Mode = 0;
        private bool _ramEnabled = false;
        private bool _hasBattery = false;

        private byte _a, _f, _b, _c, _d, _e, _h, _l;
        private ushort _sp, _pc;
        private bool _ime, _halted;
        private int _divCnt, _timaCnt;
        private int _joyMask, _prevJoyMask;
        private int _winLine;
        private double _sndPhase1, _sndPhase2;

        private ushort AF { get { return (ushort)((_a << 8) | (_f & 0xF0)); } set { _a = (byte)(value >> 8); _f = (byte)(value & 0xF0); } }
        private ushort BC { get { return (ushort)((_b << 8) | _c); } set { _b = (byte)(value >> 8); _c = (byte)value; } }
        private ushort DE { get { return (ushort)((_d << 8) | _e); } set { _d = (byte)(value >> 8); _e = (byte)value; } }
        private ushort HL { get { return (ushort)((_h << 8) | _l); } set { _h = (byte)(value >> 8); _l = (byte)value; } }

        public bool LoadRom(byte[] rom, string name)
        {
            if (rom == null || rom.Length < 0x150) return false;
            _rom = new byte[Math.Max(32768, rom.Length)];
            Buffer.BlockCopy(rom, 0, _rom, 0, rom.Length);

            byte cart = _rom[0x147];
            _hasBattery = (cart == 3 || cart == 6 || cart == 9 || cart == 0x0F || cart == 0x10 || cart == 0x13 || cart == 0x1B || cart == 0x1E);
            if (cart == 0 || cart == 8 || cart == 9) _mbcType = 0;
            else if (cart >= 1 && cart <= 3) _mbcType = 1;
            else if (cart == 5 || cart == 6) _mbcType = 2;
            else if (cart >= 0x0F && cart <= 0x13) _mbcType = 3;
            else if (cart >= 0x19 && cart <= 0x1E) _mbcType = 5;
            else _mbcType = 1;

            Reset();
            return true;
        }

        public void Reset()
        {
            Array.Clear(_vram, 0, _vram.Length);
            Array.Clear(_wram, 0, _wram.Length);
            Array.Clear(_oam, 0, _oam.Length);
            Array.Clear(_io, 0, _io.Length);
            Array.Clear(_hram, 0, _hram.Length);
            _ie = 0; _romBank = 1; _romBankHi = 0; _ramBank = 0; _mbc1Mode = 0; _ramEnabled = false;
            _ime = false; _halted = false; _divCnt = 0; _timaCnt = 0; _winLine = 0;
            _a = 0x01; _f = 0xB0; _b = 0x00; _c = 0x13; _d = 0x00; _e = 0xD8; _h = 0x01; _l = 0x4D;
            _sp = 0xFFFE; _pc = 0x0100;
            _io[0x40] = 0x91; // LCDC
            _io[0x41] = 0x85; // STAT
            _io[0x47] = 0xFC; // BGP
            _io[0x48] = 0xFF; // OBP0
            _io[0x49] = 0xFF; // OBP1
        }

        public byte[] GetBatteryRam() { return _hasBattery ? (byte[])_eram.Clone() : null; }
        public void LoadBatteryRam(byte[] ram)
        {
            if (ram != null && ram.Length > 0)
                Buffer.BlockCopy(ram, 0, _eram, 0, Math.Min(ram.Length, _eram.Length));
        }

        private byte Read(ushort a)
        {
            if (a < 0x4000) return _rom[a];
            if (a < 0x8000)
            {
                int bank = (_mbcType == 5) ? ((_romBankHi << 8) | _romBank) :
                           (_mbcType == 1) ? ((_romBankHi << 5) | (_romBank == 0 ? 1 : _romBank)) :
                           (_romBank == 0 ? 1 : _romBank);
                int maxBanks = Math.Max(1, _rom.Length / 0x4000);
                return _rom[(bank % maxBanks) * 0x4000 + (a - 0x4000)];
            }
            if (a < 0xA000) return _vram[a - 0x8000];
            if (a < 0xC000)
            {
                if (!_ramEnabled) return 0xFF;
                if (_mbcType == 3 && _ramBank >= 8) return 0; // RTC register stub
                return _eram[((_ramBank & 3) * 8192 + (a - 0xA000)) % _eram.Length];
            }
            if (a < 0xE000) return _wram[a - 0xC000];
            if (a < 0xFE00) return _wram[a - 0xE000];
            if (a < 0xFEA0) return _oam[a - 0xFE00];
            if (a < 0xFF00) return 0xFF;
            if (a == 0xFF00)
            {
                byte sel = _io[0];
                byte res = (byte)((sel & 0x30) | 0xCF);
                if ((sel & 0x10) == 0)
                {
                    if ((_joyMask & UsbGamepad.BTN_RIGHT) != 0) res &= 0xFE;
                    if ((_joyMask & UsbGamepad.BTN_LEFT) != 0) res &= 0xFD;
                    if ((_joyMask & UsbGamepad.BTN_UP) != 0) res &= 0xFB;
                    if ((_joyMask & UsbGamepad.BTN_DOWN) != 0) res &= 0xF7;
                }
                if ((sel & 0x20) == 0)
                {
                    if ((_joyMask & UsbGamepad.BTN_A) != 0) res &= 0xFE;
                    if ((_joyMask & UsbGamepad.BTN_B) != 0) res &= 0xFD;
                    if ((_joyMask & UsbGamepad.BTN_SELECT) != 0) res &= 0xFB;
                    if ((_joyMask & UsbGamepad.BTN_START) != 0) res &= 0xF7;
                }
                return res;
            }
            if (a < 0xFF80) return _io[a - 0xFF00];
            if (a < 0xFFFF) return _hram[a - 0xFF80];
            return _ie;
        }

        private void Write(ushort a, byte v)
        {
            if (a < 0x2000)
            {
                if (_mbcType == 2) { if ((a & 0x100) == 0) _ramEnabled = (v & 0x0F) == 0x0A; }
                else _ramEnabled = (v & 0x0F) == 0x0A;
                return;
            }
            if (a < 0x4000)
            {
                if (_mbcType == 5)
                {
                    if (a < 0x3000) _romBank = v;
                    else _romBankHi = v & 1;
                }
                else if (_mbcType == 3)
                {
                    int b = v & 0x7F;
                    _romBank = (b == 0) ? 1 : b;
                }
                else if (_mbcType == 2)
                {
                    if ((a & 0x100) != 0) { int b = v & 0x0F; _romBank = (b == 0) ? 1 : b; }
                }
                else if (_mbcType == 1)
                {
                    int b = v & 0x1F;
                    _romBank = (b == 0) ? 1 : b;
                }
                return;
            }
            if (a < 0x6000)
            {
                if (_mbcType == 1)
                {
                    if (_mbc1Mode == 0) _romBankHi = v & 3;
                    else _ramBank = v & 3;
                }
                else if (_mbcType == 3) _ramBank = v & 0x0F;
                else if (_mbcType == 5) _ramBank = v & 0x0F;
                return;
            }
            if (a < 0x8000)
            {
                if (_mbcType == 1) _mbc1Mode = v & 1;
                return;
            }
            if (a < 0xA000) { _vram[a - 0x8000] = v; return; }
            if (a < 0xC000)
            {
                if (_ramEnabled && !(_mbcType == 3 && _ramBank >= 8))
                    _eram[((_ramBank & 3) * 8192 + (a - 0xA000)) % _eram.Length] = v;
                return;
            }
            if (a < 0xE000) { _wram[a - 0xC000] = v; return; }
            if (a < 0xFE00) { _wram[a - 0xE000] = v; return; }
            if (a < 0xFEA0) { _oam[a - 0xFE00] = v; return; }
            if (a < 0xFF00) return;
            if (a == 0xFF04) { _io[4] = 0; return; }
            if (a == 0xFF41) { _io[0x41] = (byte)((_io[0x41] & 7) | (v & 0x78)); return; }
            if (a == 0xFF44) return; // LY read-only
            if (a == 0xFF46)
            {
                ushort src = (ushort)(v << 8);
                for (int i = 0; i < 160; i++) _oam[i] = Read((ushort)(src + i));
                return;
            }
            if (a < 0xFF80) { _io[a - 0xFF00] = v; return; }
            if (a < 0xFFFF) { _hram[a - 0xFF80] = v; return; }
            _ie = v;
        }

        private ushort Read16(ushort a) { return (ushort)(Read(a) | (Read((ushort)(a + 1)) << 8)); }
        private void Write16(ushort a, ushort v) { Write(a, (byte)v); Write((ushort)(a + 1), (byte)(v >> 8)); }
        private void Push16(ushort v) { _sp -= 2; Write16(_sp, v); }
        private ushort Pop16() { ushort v = Read16(_sp); _sp += 2; return v; }

        private byte GetR8(int i)
        {
            switch (i) { case 0: return _b; case 1: return _c; case 2: return _d; case 3: return _e; case 4: return _h; case 5: return _l; case 6: return Read(HL); default: return _a; }
        }
        private void SetR8(int i, byte v)
        {
            switch (i) { case 0: _b = v; break; case 1: _c = v; break; case 2: _d = v; break; case 3: _e = v; break; case 4: _h = v; break; case 5: _l = v; break; case 6: Write(HL, v); break; default: _a = v; break; }
        }

        private void Alu(int op, byte v)
        {
            int c = (_f & 0x10) != 0 ? 1 : 0;
            switch (op)
            {
                case 0: { int r = _a + v; _f = (byte)((((byte)r == 0) ? 0x80 : 0) | ((((_a & 0xF) + (v & 0xF)) > 0xF) ? 0x20 : 0) | (r > 0xFF ? 0x10 : 0)); _a = (byte)r; break; }
                case 1: { int r = _a + v + c; _f = (byte)((((byte)r == 0) ? 0x80 : 0) | ((((_a & 0xF) + (v & 0xF) + c) > 0xF) ? 0x20 : 0) | (r > 0xFF ? 0x10 : 0)); _a = (byte)r; break; }
                case 2: { int r = _a - v; _f = (byte)(0x40 | (((byte)r == 0) ? 0x80 : 0) | (((_a & 0xF) < (v & 0xF)) ? 0x20 : 0) | (_a < v ? 0x10 : 0)); _a = (byte)r; break; }
                case 3: { int r = _a - v - c; _f = (byte)(0x40 | (((byte)r == 0) ? 0x80 : 0) | (((_a & 0xF) < (v & 0xF) + c) ? 0x20 : 0) | (_a < v + c ? 0x10 : 0)); _a = (byte)r; break; }
                case 4: _a &= v; _f = (byte)(0x20 | (_a == 0 ? 0x80 : 0)); break;
                case 5: _a ^= v; _f = (byte)(_a == 0 ? 0x80 : 0); break;
                case 6: _a |= v; _f = (byte)(_a == 0 ? 0x80 : 0); break;
                case 7: { int r = _a - v; _f = (byte)(0x40 | (((byte)r == 0) ? 0x80 : 0) | (((_a & 0xF) < (v & 0xF)) ? 0x20 : 0) | (_a < v ? 0x10 : 0)); break; }
            }
        }

        private byte Inc8(byte v) { byte r = (byte)(v + 1); _f = (byte)((_f & 0x10) | (r == 0 ? 0x80 : 0) | ((v & 0xF) == 0xF ? 0x20 : 0)); return r; }
        private byte Dec8(byte v) { byte r = (byte)(v - 1); _f = (byte)((_f & 0x10) | 0x40 | (r == 0 ? 0x80 : 0) | ((v & 0xF) == 0 ? 0x20 : 0)); return r; }
        private void AddHL(ushort v) { int r = HL + v; _f = (byte)((_f & 0x80) | (((HL & 0xFFF) + (v & 0xFFF) > 0xFFF) ? 0x20 : 0) | (r > 0xFFFF ? 0x10 : 0)); HL = (ushort)r; }

        private int StepCB()
        {
            byte op = Read(_pc++);
            int r = op & 7;
            byte v = GetR8(r);
            int bit = (op >> 3) & 7;
            int grp = op >> 6;
            if (grp == 1) { _f = (byte)((_f & 0x10) | 0x20 | ((v & (1 << bit)) == 0 ? 0x80 : 0)); return r == 6 ? 12 : 8; }
            if (grp == 2) { SetR8(r, (byte)(v & ~(1 << bit))); return r == 6 ? 16 : 8; }
            if (grp == 3) { SetR8(r, (byte)(v | (1 << bit))); return r == 6 ? 16 : 8; }
            int c = (_f & 0x10) != 0 ? 1 : 0;
            byte res = v; int nc = 0;
            switch (bit)
            {
                case 0: nc = v >> 7; res = (byte)((v << 1) | nc); break;
                case 1: nc = v & 1; res = (byte)((v >> 1) | (nc << 7)); break;
                case 2: nc = v >> 7; res = (byte)((v << 1) | c); break;
                case 3: nc = v & 1; res = (byte)((v >> 1) | (c << 7)); break;
                case 4: nc = v >> 7; res = (byte)(v << 1); break;
                case 5: nc = v & 1; res = (byte)((v >> 1) | (v & 0x80)); break;
                case 6: nc = 0; res = (byte)((v << 4) | (v >> 4)); break;
                case 7: nc = v & 1; res = (byte)(v >> 1); break;
            }
            _f = (byte)((res == 0 ? 0x80 : 0) | (nc != 0 ? 0x10 : 0));
            SetR8(r, res);
            return r == 6 ? 16 : 8;
        }

        private bool Cond(int cc)
        {
            switch (cc) { case 0: return (_f & 0x80) == 0; case 1: return (_f & 0x80) != 0; case 2: return (_f & 0x10) == 0; default: return (_f & 0x10) != 0; }
        }

        private int StepCpu()
        {
            byte pending = (byte)(_ie & _io[0x0F] & 0x1F);
            if (pending != 0)
            {
                _halted = false;
                if (_ime)
                {
                    _ime = false;
                    for (int i = 0; i < 5; i++)
                    {
                        if ((pending & (1 << i)) != 0)
                        {
                            _io[0x0F] &= (byte)~(1 << i);
                            Push16(_pc);
                            _pc = (ushort)(0x40 + i * 8);
                            return 20;
                        }
                    }
                }
            }
            if (_halted) return 4;

            byte op = Read(_pc++);
            if (op >= 0x40 && op <= 0x7F)
            {
                if (op == 0x76) { _halted = true; return 4; }
                SetR8((op >> 3) & 7, GetR8(op & 7));
                return ((op & 7) == 6 || ((op >> 3) & 7) == 6) ? 8 : 4;
            }
            if (op >= 0x80 && op <= 0xBF) { Alu((op >> 3) & 7, GetR8(op & 7)); return (op & 7) == 6 ? 8 : 4; }

            switch (op)
            {
                case 0x00: return 4;
                case 0x10: _pc++; return 4; // STOP
                case 0x01: BC = Read16(_pc); _pc += 2; return 12;
                case 0x11: DE = Read16(_pc); _pc += 2; return 12;
                case 0x21: HL = Read16(_pc); _pc += 2; return 12;
                case 0x31: _sp = Read16(_pc); _pc += 2; return 12;
                case 0x02: Write(BC, _a); return 8;
                case 0x12: Write(DE, _a); return 8;
                case 0x22: Write(HL, _a); HL++; return 8;
                case 0x32: Write(HL, _a); HL--; return 8;
                case 0x0A: _a = Read(BC); return 8;
                case 0x1A: _a = Read(DE); return 8;
                case 0x2A: _a = Read(HL); HL++; return 8;
                case 0x3A: _a = Read(HL); HL--; return 8;
                case 0x03: BC++; return 8; case 0x13: DE++; return 8; case 0x23: HL++; return 8; case 0x33: _sp++; return 8;
                case 0x0B: BC--; return 8; case 0x1B: DE--; return 8; case 0x2B: HL--; return 8; case 0x3B: _sp--; return 8;
                case 0x04: _b = Inc8(_b); return 4; case 0x0C: _c = Inc8(_c); return 4; case 0x14: _d = Inc8(_d); return 4; case 0x1C: _e = Inc8(_e); return 4;
                case 0x24: _h = Inc8(_h); return 4; case 0x2C: _l = Inc8(_l); return 4; case 0x34: Write(HL, Inc8(Read(HL))); return 12; case 0x3C: _a = Inc8(_a); return 4;
                case 0x05: _b = Dec8(_b); return 4; case 0x0D: _c = Dec8(_c); return 4; case 0x15: _d = Dec8(_d); return 4; case 0x1D: _e = Dec8(_e); return 4;
                case 0x25: _h = Dec8(_h); return 4; case 0x2D: _l = Dec8(_l); return 4; case 0x35: Write(HL, Dec8(Read(HL))); return 12; case 0x3D: _a = Dec8(_a); return 4;
                case 0x06: _b = Read(_pc++); return 8; case 0x0E: _c = Read(_pc++); return 8; case 0x16: _d = Read(_pc++); return 8; case 0x1E: _e = Read(_pc++); return 8;
                case 0x26: _h = Read(_pc++); return 8; case 0x2E: _l = Read(_pc++); return 8; case 0x36: Write(HL, Read(_pc++)); return 12; case 0x3E: _a = Read(_pc++); return 8;
                case 0x09: AddHL(BC); return 8; case 0x19: AddHL(DE); return 8; case 0x29: AddHL(HL); return 8; case 0x39: AddHL(_sp); return 8;
                case 0x07: { int c = _a >> 7; _a = (byte)((_a << 1) | c); _f = (byte)(c != 0 ? 0x10 : 0); return 4; }
                case 0x0F: { int c = _a & 1; _a = (byte)((_a >> 1) | (c << 7)); _f = (byte)(c != 0 ? 0x10 : 0); return 4; }
                case 0x17: { int c = _a >> 7; _a = (byte)((_a << 1) | ((_f & 0x10) != 0 ? 1 : 0)); _f = (byte)(c != 0 ? 0x10 : 0); return 4; }
                case 0x1F: { int c = _a & 1; _a = (byte)((_a >> 1) | ((_f & 0x10) != 0 ? 0x80 : 0)); _f = (byte)(c != 0 ? 0x10 : 0); return 4; }
                case 0x08: Write16(Read16(_pc), _sp); _pc += 2; return 20;
                case 0x18: { sbyte o = (sbyte)Read(_pc++); _pc = (ushort)(_pc + o); return 12; }
                case 0x20: case 0x28: case 0x30: case 0x38: { sbyte o = (sbyte)Read(_pc++); if (Cond((op >> 3) & 3)) { _pc = (ushort)(_pc + o); return 12; } return 8; }
                case 0x27:
                    {
                        int corr = 0;
                        if ((_f & 0x40) == 0)
                        {
                            if ((_f & 0x10) != 0 || _a > 0x99) { corr |= 0x60; _f |= 0x10; }
                            if ((_f & 0x20) != 0 || (_a & 0xF) > 9) corr |= 0x06;
                            _a = (byte)(_a + corr);
                        }
                        else
                        {
                            if ((_f & 0x10) != 0) corr |= 0x60;
                            if ((_f & 0x20) != 0) corr |= 0x06;
                            _a = (byte)(_a - corr);
                        }
                        _f = (byte)((_f & 0x50) | (_a == 0 ? 0x80 : 0));
                        return 4;
                    }
                case 0x2F: _a = (byte)~_a; _f |= 0x60; return 4;
                case 0x37: _f = (byte)((_f & 0x80) | 0x10); return 4;
                case 0x3F: _f = (byte)((_f & 0x80) | ((_f & 0x10) != 0 ? 0 : 0x10)); return 4;
                case 0xC1: BC = Pop16(); return 12; case 0xD1: DE = Pop16(); return 12; case 0xE1: HL = Pop16(); return 12; case 0xF1: AF = Pop16(); return 12;
                case 0xC5: Push16(BC); return 16; case 0xD5: Push16(DE); return 16; case 0xE5: Push16(HL); return 16; case 0xF5: Push16(AF); return 16;
                case 0xC3: _pc = Read16(_pc); return 16;
                case 0xC2: case 0xCA: case 0xD2: case 0xDA: { ushort t = Read16(_pc); _pc += 2; if (Cond((op >> 3) & 3)) { _pc = t; return 16; } return 12; }
                case 0xCD: { ushort t = Read16(_pc); _pc += 2; Push16(_pc); _pc = t; return 24; }
                case 0xC4: case 0xCC: case 0xD4: case 0xDC: { ushort t = Read16(_pc); _pc += 2; if (Cond((op >> 3) & 3)) { Push16(_pc); _pc = t; return 24; } return 12; }
                case 0xC9: _pc = Pop16(); return 16;
                case 0xD9: _pc = Pop16(); _ime = true; return 16;
                case 0xC0: case 0xC8: case 0xD0: case 0xD8: if (Cond((op >> 3) & 3)) { _pc = Pop16(); return 20; } return 8;
                case 0xC7: case 0xCF: case 0xD7: case 0xDF: case 0xE7: case 0xEF: case 0xF7: case 0xFF: Push16(_pc); _pc = (ushort)(op & 0x38); return 16;
                case 0xC6: case 0xCE: case 0xD6: case 0xDE: case 0xE6: case 0xEE: case 0xF6: case 0xFE: Alu((op >> 3) & 7, Read(_pc++)); return 8;
                case 0xCB: return StepCB();
                case 0xE0: Write((ushort)(0xFF00 + Read(_pc++)), _a); return 12;
                case 0xF0: _a = Read((ushort)(0xFF00 + Read(_pc++))); return 12;
                case 0xE2: Write((ushort)(0xFF00 + _c), _a); return 8;
                case 0xF2: _a = Read((ushort)(0xFF00 + _c)); return 8;
                case 0xEA: Write(Read16(_pc), _a); _pc += 2; return 16;
                case 0xFA: _a = Read(Read16(_pc)); _pc += 2; return 16;
                case 0xE8: { sbyte o = (sbyte)Read(_pc++); int r = _sp + o; _f = (byte)((((_sp & 0xF) + (o & 0xF) > 0xF) ? 0x20 : 0) | (((_sp & 0xFF) + (o & 0xFF) > 0xFF) ? 0x10 : 0)); _sp = (ushort)r; return 16; }
                case 0xF8: { sbyte o = (sbyte)Read(_pc++); int r = _sp + o; _f = (byte)((((_sp & 0xF) + (o & 0xF) > 0xF) ? 0x20 : 0) | (((_sp & 0xFF) + (o & 0xFF) > 0xFF) ? 0x10 : 0)); HL = (ushort)r; return 12; }
                case 0xE9: _pc = HL; return 4;
                case 0xF9: _sp = HL; return 8;
                case 0xF3: _ime = false; return 4;
                case 0xFB: _ime = true; return 4;
                default: return 4;
            }
        }

        private void StepTimers(int sc)
        {
            _divCnt += sc;
            while (_divCnt >= 256) { _divCnt -= 256; _io[4]++; }
            if ((_io[7] & 4) != 0)
            {
                int[] thr = { 1024, 16, 64, 256 };
                int t = thr[_io[7] & 3];
                _timaCnt += sc;
                while (_timaCnt >= t)
                {
                    _timaCnt -= t;
                    if (_io[5] == 0xFF) { _io[5] = _io[6]; _io[0x0F] |= 4; }
                    else _io[5]++;
                }
            }
        }

        private void RunCycles(int target)
        {
            int c = 0;
            while (c < target)
            {
                int sc = StepCpu();
                c += sc;
                StepTimers(sc);
            }
        }

        private void RenderScanline(int ly)
        {
            uint[] pal = Palettes[PaletteIndex % Palettes.Length];
            byte lcdc = _io[0x40];
            int rowOff = ly * 160;
            if ((lcdc & 0x80) == 0)
            {
                for (int x = 0; x < 160; x++) _fb[rowOff + x] = pal[0];
                return;
            }

            byte bgp = _io[0x47];
            byte scy = _io[0x42], scx = _io[0x43];
            bool unsign = (lcdc & 0x10) != 0;

            if ((lcdc & 1) != 0)
            {
                int mapBase = (lcdc & 0x08) != 0 ? 0x1C00 : 0x1800;
                int wy = (ly + scy) & 0xFF;
                int ty = wy >> 3;
                int fy = wy & 7;
                for (int x = 0; x < 160; x++)
                {
                    int wx = (x + scx) & 0xFF;
                    byte tile = _vram[mapBase + ty * 32 + (wx >> 3)];
                    int addr = unsign ? (tile * 16 + fy * 2) : (0x1000 + ((sbyte)tile) * 16 + fy * 2);
                    int bit = 7 - (wx & 7);
                    int ci = ((_vram[addr] >> bit) & 1) | (((_vram[addr + 1] >> bit) & 1) << 1);
                    _bgIdxLine[x] = (byte)ci;
                    _fb[rowOff + x] = pal[(bgp >> (ci * 2)) & 3];
                }

                // Full Game Boy Window Layer (LCDC bit 5: HUDs, Pokemon text boxes, Zelda menus!)
                int winY = _io[0x4A];
                int winX = _io[0x4B] - 7;
                if ((lcdc & 0x20) != 0 && ly >= winY && winX < 160)
                {
                    int wMap = (lcdc & 0x40) != 0 ? 0x1C00 : 0x1800;
                    int wty = _winLine >> 3;
                    int wfy = _winLine & 7;
                    for (int x = Math.Max(0, winX); x < 160; x++)
                    {
                        int lx = x - winX;
                        byte tile = _vram[wMap + wty * 32 + (lx >> 3)];
                        int addr = unsign ? (tile * 16 + wfy * 2) : (0x1000 + ((sbyte)tile) * 16 + wfy * 2);
                        int bit = 7 - (lx & 7);
                        int ci = ((_vram[addr] >> bit) & 1) | (((_vram[addr + 1] >> bit) & 1) << 1);
                        _bgIdxLine[x] = (byte)ci;
                        _fb[rowOff + x] = pal[(bgp >> (ci * 2)) & 3];
                    }
                    _winLine++;
                }
            }
            else
            {
                for (int x = 0; x < 160; x++) { _bgIdxLine[x] = 0; _fb[rowOff + x] = pal[0]; }
            }

            if ((lcdc & 2) != 0)
            {
                int h = (lcdc & 4) != 0 ? 16 : 8;
                for (int i = 39; i >= 0; i--)
                {
                    int sy = _oam[i * 4] - 16;
                    int sx = _oam[i * 4 + 1] - 8;
                    if (ly < sy || ly >= sy + h) continue;
                    byte tile = _oam[i * 4 + 2];
                    if (h == 16) tile &= 0xFE;
                    byte attr = _oam[i * 4 + 3];
                    bool behindBg = (attr & 0x80) != 0;
                    byte obp = (attr & 0x10) != 0 ? _io[0x49] : _io[0x48];
                    int sr = (attr & 0x40) != 0 ? (h - 1 - (ly - sy)) : (ly - sy);
                    int addr = tile * 16 + sr * 2;
                    for (int col = 0; col < 8; col++)
                    {
                        int px = sx + col;
                        if (px < 0 || px >= 160) continue;
                        int bit = (attr & 0x20) != 0 ? col : (7 - col);
                        int ci = ((_vram[addr] >> bit) & 1) | (((_vram[addr + 1] >> bit) & 1) << 1);
                        if (ci != 0 && (!behindBg || _bgIdxLine[px] == 0))
                            _fb[rowOff + px] = pal[(obp >> (ci * 2)) & 3];
                    }
                }
            }
        }

        public void StepFrame(int joyMask, short[] audioOut, int audioSamples)
        {
            if ((joyMask & ~_prevJoyMask) != 0) _io[0x0F] |= 0x10; // Joypad IRQ
            _prevJoyMask = joyMask;
            _joyMask = joyMask;
            _winLine = 0;

            for (int ly = 0; ly < 154; ly++)
            {
                _io[0x44] = (byte)ly;
                if (ly == _io[0x45])
                {
                    _io[0x41] |= 4;
                    if ((_io[0x41] & 0x40) != 0) _io[0x0F] |= 2;
                }
                else _io[0x41] &= 0xFB;

                if (ly < 144)
                {
                    // Mode 2: OAM Search (80 cycles)
                    _io[0x41] = (byte)((_io[0x41] & 0xFC) | 2);
                    if ((_io[0x41] & 0x20) != 0) _io[0x0F] |= 2;
                    RunCycles(80);

                    // Mode 3: Pixel Transfer (172 cycles)
                    _io[0x41] = (byte)((_io[0x41] & 0xFC) | 3);
                    RunCycles(172);
                    RenderScanline(ly);

                    // Mode 0: HBlank (204 cycles)
                    _io[0x41] = (byte)(_io[0x41] & 0xFC);
                    if ((_io[0x41] & 0x08) != 0) _io[0x0F] |= 2;
                    RunCycles(204);
                }
                else
                {
                    if (ly == 144)
                    {
                        _io[0x41] = (byte)((_io[0x41] & 0xFC) | 1); // Mode 1: VBlank
                        _io[0x0F] |= 1;
                        if ((_io[0x41] & 0x10) != 0) _io[0x0F] |= 2;
                    }
                    RunCycles(456);
                }
            }

            if (audioOut != null && audioSamples > 0)
            {
                bool master = (_io[0x26] & 0x80) != 0;
                int f1r = _io[0x13] | ((_io[0x14] & 7) << 8);
                double hz1 = (master && (_io[0x12] >> 4) > 0 && f1r < 2040) ? (131072.0 / Math.Max(1, 2048 - f1r)) : 0;
                double v1 = hz1 > 0 ? ((_io[0x12] >> 4) / 15.0) * 0.20 : 0;

                int f2r = _io[0x18] | ((_io[0x19] & 7) << 8);
                double hz2 = (master && (_io[0x17] >> 4) > 0 && f2r < 2040) ? (131072.0 / Math.Max(1, 2048 - f2r)) : 0;
                double v2 = hz2 > 0 ? ((_io[0x17] >> 4) / 15.0) * 0.18 : 0;

                for (int i = 0; i < audioSamples; i++)
                {
                    double s = 0;
                    if (hz1 > 40 && hz1 < 8000) { _sndPhase1 = (_sndPhase1 + hz1 / 22050.0) % 1.0; s += (_sndPhase1 < 0.5 ? 1 : -1) * v1; }
                    if (hz2 > 40 && hz2 < 8000) { _sndPhase2 = (_sndPhase2 + hz2 / 22050.0) % 1.0; s += (_sndPhase2 < 0.5 ? 1 : -1) * v2; }
                    audioOut[i] = (short)(s * 24000.0);
                }
            }
        }

        public byte[] SaveState()
        {
            using (MemoryStream ms = new MemoryStream())
            using (BinaryWriter bw = new BinaryWriter(ms))
            {
                bw.Write(0x32474247);
                bw.Write(_a); bw.Write(_f); bw.Write(_b); bw.Write(_c); bw.Write(_d); bw.Write(_e); bw.Write(_h); bw.Write(_l);
                bw.Write(_sp); bw.Write(_pc); bw.Write(_ime); bw.Write(_halted); bw.Write(_ie);
                bw.Write(_romBank); bw.Write(_romBankHi); bw.Write(_ramBank); bw.Write(_mbc1Mode); bw.Write(_ramEnabled);
                bw.Write(_vram); bw.Write(_eram); bw.Write(_wram); bw.Write(_oam); bw.Write(_io); bw.Write(_hram);
                return ms.ToArray();
            }
        }

        public bool LoadState(byte[] data)
        {
            if (data == null || data.Length < 64) return false;
            try
            {
                using (MemoryStream ms = new MemoryStream(data))
                using (BinaryReader br = new BinaryReader(ms))
                {
                    if (br.ReadInt32() != 0x32474247) return false;
                    _a = br.ReadByte(); _f = br.ReadByte(); _b = br.ReadByte(); _c = br.ReadByte();
                    _d = br.ReadByte(); _e = br.ReadByte(); _h = br.ReadByte(); _l = br.ReadByte();
                    _sp = br.ReadUInt16(); _pc = br.ReadUInt16(); _ime = br.ReadBoolean(); _halted = br.ReadBoolean(); _ie = br.ReadByte();
                    _romBank = br.ReadInt32(); _romBankHi = br.ReadInt32(); _ramBank = br.ReadInt32(); _mbc1Mode = br.ReadInt32(); _ramEnabled = br.ReadBoolean();
                    Buffer.BlockCopy(br.ReadBytes(8192), 0, _vram, 0, 8192);
                    Buffer.BlockCopy(br.ReadBytes(32768), 0, _eram, 0, 32768);
                    Buffer.BlockCopy(br.ReadBytes(8192), 0, _wram, 0, 8192);
                    Buffer.BlockCopy(br.ReadBytes(160), 0, _oam, 0, 160);
                    Buffer.BlockCopy(br.ReadBytes(128), 0, _io, 0, 128);
                    Buffer.BlockCopy(br.ReadBytes(128), 0, _hram, 0, 128);
                    return true;
                }
            }
            catch { return false; }
        }
    }

    // =========================================================================
    // 3. CHIP-8 & RAYCASTER 3D FPS (Kept + Upgraded Interface)
    // =========================================================================
    public class Chip8Core : IRetroCore
    {
        public string SystemName { get { return "CHIP-8 Arcade"; } }
        public string CoreDetails { get { return "CHIP-8 VM • 64x32 • 16 op/frame"; } }
        public int Width { get { return 64; } }
        public int Height { get { return 32; } }
        public uint[] Framebuffer { get { return _fb; } }

        private static readonly byte[] Font = {
            0xF0,0x90,0x90,0x90,0xF0, 0x20,0x60,0x20,0x20,0x70, 0xF0,0x10,0xF0,0x80,0xF0, 0xF0,0x10,0xF0,0x10,0xF0,
            0x90,0x90,0xF0,0x10,0x10, 0xF0,0x80,0xF0,0x10,0xF0, 0xF0,0x80,0xF0,0x90,0xF0, 0xF0,0x10,0x20,0x40,0x40,
            0xF0,0x90,0xF0,0x90,0xF0, 0xF0,0x90,0xF0,0x10,0xF0, 0xF0,0x90,0xF0,0x90,0x90, 0xE0,0x90,0xE0,0x90,0xE0,
            0xF0,0x80,0x80,0x80,0xF0, 0xE0,0x90,0x90,0x90,0xE0, 0xF0,0x80,0xF0,0x80,0xF0, 0xF0,0x80,0xF0,0x80,0x80
        };

        private readonly uint[] _fb = new uint[64 * 32];
        private readonly byte[] _mem = new byte[4096];
        private readonly byte[] _v = new byte[16];
        private readonly ushort[] _stack = new ushort[16];
        private readonly byte[] _gfx = new byte[64 * 32];
        private byte[] _romData = new byte[0];
        private ushort _pc, _i;
        private byte _sp, _dt, _st;
        private readonly Random _rng = new Random();
        private double _phase;

        public bool LoadRom(byte[] rom, string name)
        {
            if (rom == null || rom.Length == 0 || rom.Length > 3584) return false;
            _romData = (byte[])rom.Clone();
            Reset();
            return true;
        }

        public void Reset()
        {
            Array.Clear(_mem, 0, _mem.Length);
            Array.Clear(_v, 0, _v.Length);
            Array.Clear(_gfx, 0, _gfx.Length);
            Buffer.BlockCopy(Font, 0, _mem, 0, Font.Length);
            Buffer.BlockCopy(_romData, 0, _mem, 0x200, Math.Min(_romData.Length, 3584));
            _pc = 0x200; _i = 0; _sp = 0; _dt = 0; _st = 0;
        }

        private bool KeyDown(int k, int joy)
        {
            if (k == 2 || k == 1) return (joy & UsbGamepad.BTN_UP) != 0;
            if (k == 8 || k == 4) return (joy & UsbGamepad.BTN_DOWN) != 0;
            if (k == 4 || k == 7) return (joy & UsbGamepad.BTN_LEFT) != 0;
            if (k == 6 || k == 9) return (joy & UsbGamepad.BTN_RIGHT) != 0;
            if (k == 5) return (joy & UsbGamepad.BTN_A) != 0;
            return (joy & UsbGamepad.BTN_B) != 0 && k == 0;
        }

        public void StepFrame(int joyMask, short[] audioOut, int audioSamples)
        {
            for (int cyc = 0; cyc < 16; cyc++)
            {
                ushort op = (ushort)((_mem[_pc] << 8) | _mem[_pc + 1]);
                _pc += 2;
                int x = (op >> 8) & 0xF, y = (op >> 4) & 0xF, n = op & 0xF;
                byte kk = (byte)(op & 0xFF);
                ushort nnn = (ushort)(op & 0xFFF);

                switch (op & 0xF000)
                {
                    case 0x0000:
                        if (op == 0x00E0) Array.Clear(_gfx, 0, _gfx.Length);
                        else if (op == 0x00EE && _sp > 0) _pc = _stack[--_sp];
                        break;
                    case 0x1000: _pc = nnn; break;
                    case 0x2000: if (_sp < 16) _stack[_sp++] = _pc; _pc = nnn; break;
                    case 0x3000: if (_v[x] == kk) _pc += 2; break;
                    case 0x4000: if (_v[x] != kk) _pc += 2; break;
                    case 0x5000: if (_v[x] == _v[y]) _pc += 2; break;
                    case 0x6000: _v[x] = kk; break;
                    case 0x7000: _v[x] = (byte)(_v[x] + kk); break;
                    case 0x8000:
                        if (n == 0) _v[x] = _v[y];
                        else if (n == 1) _v[x] |= _v[y];
                        else if (n == 2) _v[x] &= _v[y];
                        else if (n == 3) _v[x] ^= _v[y];
                        else if (n == 4) { int s = _v[x] + _v[y]; _v[15] = (byte)(s > 255 ? 1 : 0); _v[x] = (byte)s; }
                        else if (n == 5) { _v[15] = (byte)(_v[x] >= _v[y] ? 1 : 0); _v[x] = (byte)(_v[x] - _v[y]); }
                        else if (n == 6) { _v[15] = (byte)(_v[x] & 1); _v[x] >>= 1; }
                        else if (n == 7) { _v[15] = (byte)(_v[y] >= _v[x] ? 1 : 0); _v[x] = (byte)(_v[y] - _v[x]); }
                        else if (n == 0xE) { _v[15] = (byte)(_v[x] >> 7); _v[x] <<= 1; }
                        break;
                    case 0x9000: if (_v[x] != _v[y]) _pc += 2; break;
                    case 0xA000: _i = nnn; break;
                    case 0xB000: _pc = (ushort)(nnn + _v[0]); break;
                    case 0xC000: _v[x] = (byte)(_rng.Next(256) & kk); break;
                    case 0xD000:
                        _v[15] = 0;
                        for (int r = 0; r < n; r++)
                        {
                            byte row = _mem[(_i + r) & 0xFFF];
                            int py = (_v[y] + r) & 31;
                            for (int c = 0; c < 8; c++)
                            {
                                if ((row & (0x80 >> c)) == 0) continue;
                                int px = (_v[x] + c) & 63;
                                int idx = py * 64 + px;
                                if (_gfx[idx] != 0) _v[15] = 1;
                                _gfx[idx] ^= 1;
                            }
                        }
                        break;
                    case 0xE000:
                        if (kk == 0x9E && KeyDown(_v[x], joyMask)) _pc += 2;
                        else if (kk == 0xA1 && !KeyDown(_v[x], joyMask)) _pc += 2;
                        break;
                    case 0xF000:
                        if (kk == 0x07) _v[x] = _dt;
                        else if (kk == 0x15) _dt = _v[x];
                        else if (kk == 0x18) _st = _v[x];
                        else if (kk == 0x1E) _i = (ushort)(_i + _v[x]);
                        else if (kk == 0x29) _i = (ushort)(_v[x] * 5);
                        else if (kk == 0x33) { _mem[_i] = (byte)(_v[x] / 100); _mem[_i + 1] = (byte)((_v[x] / 10) % 10); _mem[_i + 2] = (byte)(_v[x] % 10); }
                        else if (kk == 0x55) { for (int k = 0; k <= x; k++) _mem[(_i + k) & 0xFFF] = _v[k]; }
                        else if (kk == 0x65) { for (int k = 0; k <= x; k++) _v[k] = _mem[(_i + k) & 0xFFF]; }
                        break;
                }
            }
            if (_dt > 0) _dt--;
            if (_st > 0) _st--;
            for (int i = 0; i < _gfx.Length; i++)
                _fb[i] = _gfx[i] != 0 ? 0xFF38BDF8 : 0xFF0B1120;

            if (audioOut != null && audioSamples > 0)
            {
                for (int i = 0; i < audioSamples; i++)
                {
                    if (_st > 0) { _phase = (_phase + 440.0 / 22050.0) % 1.0; audioOut[i] = (short)((_phase < 0.5 ? 1 : -1) * 7000); }
                    else audioOut[i] = 0;
                }
            }
        }

        public byte[] SaveState() { return null; }
        public bool LoadState(byte[] data) { return false; }
        public byte[] GetBatteryRam() { return null; }
        public void LoadBatteryRam(byte[] ram) { }
    }

    public class Raycaster3DCore : IRetroCore
    {
        public string SystemName { get { return "Raycaster 3D FPS"; } }
        public string CoreDetails { get { return "Native 3D Engine • 320x200 • 60 FPS"; } }
        public int Width { get { return 320; } }
        public int Height { get { return 200; } }
        public uint[] Framebuffer { get { return _fb; } }

        private readonly uint[] _fb = new uint[320 * 200];
        private readonly int[,] _map = {
            {1,1,1,1,1,1,1,1,1,1,1,1},
            {1,0,0,0,0,0,0,0,2,0,0,1},
            {1,0,2,2,0,0,3,0,2,0,0,1},
            {1,0,2,0,0,0,0,0,0,0,4,1},
            {1,0,0,0,0,4,4,0,0,0,4,1},
            {1,0,3,0,0,4,0,0,0,0,0,1},
            {1,0,3,0,0,0,0,2,2,0,0,1},
            {1,0,0,0,0,0,0,2,0,0,3,1},
            {1,0,4,4,0,0,0,0,0,0,0,1},
            {1,1,1,1,1,1,1,1,1,1,1,1}
        };
        private double _px = 1.5, _py = 1.5, _ang = 0.4;
        private int _flash = 0, _score = 0;
        private double _tx = 5.5, _ty = 3.5;

        public bool LoadRom(byte[] rom, string name) { Reset(); return true; }
        public void Reset() { _px = 1.5; _py = 1.5; _ang = 0.4; _flash = 0; _score = 0; }

        public void StepFrame(int joy, short[] audioOut, int audioSamples)
        {
            double dx = Math.Cos(_ang), dy = Math.Sin(_ang);
            double spd = 0.08;
            if ((joy & UsbGamepad.BTN_LEFT) != 0) _ang -= 0.06;
            if ((joy & UsbGamepad.BTN_RIGHT) != 0) _ang += 0.06;
            if ((joy & UsbGamepad.BTN_UP) != 0)
            {
                if (_map[(int)_py, (int)(_px + dx * spd)] == 0) _px += dx * spd;
                if (_map[(int)(_py + dy * spd), (int)_px] == 0) _py += dy * spd;
            }
            if ((joy & UsbGamepad.BTN_DOWN) != 0)
            {
                if (_map[(int)_py, (int)(_px - dx * spd)] == 0) _px -= dx * spd;
                if (_map[(int)(_py - dy * spd), (int)_px] == 0) _py -= dy * spd;
            }
            if ((joy & UsbGamepad.BTN_A) != 0 && _flash == 0)
            {
                _flash = 8;
                double angToT = Math.Atan2(_ty - _py, _tx - _px) - _ang;
                while (angToT > Math.PI) angToT -= 2 * Math.PI;
                while (angToT < -Math.PI) angToT += 2 * Math.PI;
                if (Math.Abs(angToT) < 0.25)
                {
                    _score++;
                    _tx = 1.5 + ((_score * 37) % 8);
                    _ty = 1.5 + ((_score * 53) % 7);
                    if (_map[(int)_ty, (int)_tx] != 0) { _tx = 6.5; _ty = 5.5; }
                }
            }
            if (_flash > 0) _flash--;

            for (int y = 0; y < 100; y++)
            {
                uint sky = (uint)(0xFF0F172A + (y / 4));
                for (int x = 0; x < 320; x++) _fb[y * 320 + x] = sky;
            }
            for (int y = 100; y < 200; y++)
            {
                uint flr = (uint)(0xFF1E293B + ((y - 100) / 5));
                for (int x = 0; x < 320; x++) _fb[y * 320 + x] = flr;
            }

            uint[] wallCols = { 0xFFFFFFFF, 0xFF38BDF8, 0xFF8B5CF6, 0xFF22C55E, 0xFFF59E0B };
            for (int x = 0; x < 320; x++)
            {
                double ra = _ang - 0.52 + (x / 320.0) * 1.04;
                double rdx = Math.Cos(ra), rdy = Math.Sin(ra);
                double dist = 0.05;
                int hit = 0;
                while (dist < 14.0)
                {
                    int mx = (int)(_px + rdx * dist);
                    int my = (int)(_py + rdy * dist);
                    if (mx < 0 || my < 0 || my >= 10 || mx >= 12) { hit = 1; break; }
                    if (_map[my, mx] != 0) { hit = _map[my, mx]; break; }
                    dist += 0.04;
                }
                double perp = dist * Math.Cos(ra - _ang);
                int h = (int)(180.0 / Math.Max(0.15, perp));
                int top = Math.Max(0, 100 - h / 2);
                int bot = Math.Min(199, 100 + h / 2);
                uint baseC = wallCols[hit % wallCols.Length];
                double shade = Math.Max(0.25, 1.0 - perp / 10.0);
                uint r = (uint)(((baseC >> 16) & 0xFF) * shade);
                uint g = (uint)(((baseC >> 8) & 0xFF) * shade);
                uint b = (uint)((baseC & 0xFF) * shade);
                uint col = 0xFF000000u | (r << 16) | (g << 8) | b;
                for (int y = top; y <= bot; y++) _fb[y * 320 + x] = col;
            }

            for (int i = -6; i <= 6; i++)
            {
                _fb[100 * 320 + 160 + i] = 0xFFEF4444;
                _fb[(100 + i) * 320 + 160] = 0xFFEF4444;
            }
            if (_flash > 0)
            {
                for (int y = 165; y < 200; y++)
                    for (int x = 148; x < 172; x++)
                        _fb[y * 320 + x] = 0xFFFACC15;
            }

            if (audioOut != null && audioSamples > 0)
            {
                for (int i = 0; i < audioSamples; i++)
                    audioOut[i] = _flash > 3 ? (short)(((i * 97) % 16000) - 8000) : (short)0;
            }
        }

        public byte[] SaveState() { return null; }
        public bool LoadState(byte[] data) { return false; }
        public byte[] GetBatteryRam() { return null; }
        public void LoadBatteryRam(byte[] ram) { }
    }

    public static class DemoRomFactory
    {
        public static byte[] BuildDemoChip8Bounce()
        {
            return new byte[]
            {
                0x60, 0x10, 0x61, 0x08, 0x62, 0x01, 0x63, 0x01,
                0xA2, 0x2E, 0xD0, 0x14, 0x64, 0x02, 0xF4, 0x15,
                0xF4, 0x07, 0x34, 0x00, 0x12, 0x10, 0xD0, 0x14,
                0x80, 0x24, 0x81, 0x34, 0x40, 0x3A, 0x62, 0xFF,
                0x40, 0x01, 0x62, 0x01, 0x41, 0x1B, 0x63, 0xFF,
                0x41, 0x01, 0x63, 0x01, 0x12, 0x0A,
                0x3C, 0x7E, 0x7E, 0x3C
            };
        }

        public static void EnsureDemoRoms()
        {
            try
            {
                string readme = Path.Combine(AppPaths.RomsDir, "README.txt");
                if (!File.Exists(readme))
                {
                    File.WriteAllText(readme,
                        "Surface2Hub RomM Vault Directory\r\n" +
                        "================================\r\n" +
                        "Drop .NES, .GB, .GBC, .SMS, .GG, .CH8 or .ZIP archives right here\r\n" +
                        "(or organize in subfolders like ROMS\\NES\\, ROMS\\GB\\, ROMS\\SEGA\\)!\r\n" +
                        "You can also connect a RomM server or upload wirelessly via Wi-Fi ROM Drop.\r\n");
                }
                string demoCh8 = Path.Combine(AppPaths.RomsDir, "DEMO_BOUNCE.ch8");
                if (!File.Exists(demoCh8))
                    File.WriteAllBytes(demoCh8, BuildDemoChip8Bounce());
            }
            catch { }
        }
    }
}
