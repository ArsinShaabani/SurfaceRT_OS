using System;
using System.IO;

namespace Surface2Hub
{
    /// <summary>
    /// Full Sega Master System (.sms) & Sega Game Gear (.gg) Emulator Core:
    ///   - Zilog Z80 CPU (main, CB, ED, DD/FD IX/IY, DDCB/FDCB, EXX, IM1 IRQ, NMI)
    ///   - Sega VDP 315-5124 / 315-5378 (Mode 4 4bpp tiles, H/V flip, scroll, 64 sprites, 6-bit SMS / 12-bit GG CRAM)
    ///   - Sega Standard Mapper ($FFFC-$FFFF) + 32KB Battery SRAM
    ///   - SN76489 PSG 3-Tone + Noise Audio Synthesizer
    /// </summary>
    public class SmsCore : IRetroCore
    {
        public string SystemName { get { return _isGameGear ? "Sega Game Gear" : "Sega Master System"; } }
        public string CoreDetails
        {
            get
            {
                return string.Format("{0} • Z80 + VDP + PSG • {1}KB",
                    _isGameGear ? "Game Gear" : "Master System", _rom.Length / 1024);
            }
        }
        public int Width { get { return _isGameGear ? 160 : 256; } }
        public int Height { get { return _isGameGear ? 144 : 192; } }
        public uint[] Framebuffer { get { return _fb; } }

        private bool _isGameGear = false;
        private uint[] _fb = new uint[256 * 192];
        private readonly uint[] _fullFb = new uint[256 * 192];
        private readonly byte[] _bgPrio = new byte[256];

        private byte[] _rom = new byte[32768];
        private int _romPages = 2; // 16KB pages
        private readonly byte[] _ram = new byte[8192];
        private readonly byte[] _sram = new byte[32768];
        private readonly byte[] _vram = new byte[16384];
        private readonly byte[] _cram = new byte[64];

        // Sega Mapper ($FFFC-$FFFF)
        private byte _ramCtrl;
        private int _slot0 = 0, _slot1 = 1, _slot2 = 2;

        // Z80 Registers
        private byte _a, _f, _b, _c, _d, _e, _h, _l;
        private byte _a2, _f2, _b2, _c2, _d2, _e2, _h2, _l2;
        private ushort _ix, _iy, _sp, _pc;
        private byte _ir, _rr;
        private bool _iff1, _iff2, _halted;

        // VDP Registers
        private readonly byte[] _vdpReg = new byte[16];
        private ushort _vdpAddr;
        private byte _vdpCode, _vdpBuf, _vdpStatus, _vdpLatch, _ggCramLatch;
        private bool _vdpSecond;
        private int _vdpLine;
        private int _lineCounter;
        private bool _irqPending;

        // Joypad
        private int _joyMask;

        // SN76489 PSG
        private readonly int[] _psgTone = new int[4];
        private readonly int[] _psgVol = { 15, 15, 15, 15 };
        private int _psgLatchCh = 0;
        private bool _psgLatchVol = false;
        private readonly double[] _psgPhase = new double[3];
        private uint _psgLfsr = 0x8000;

        private const byte FC = 0x01, FN = 0x02, FP = 0x04, FH = 0x10, FZ = 0x40, FS = 0x80;
        private static readonly byte[] ParityTable = BuildParity();

        private static byte[] BuildParity()
        {
            byte[] t = new byte[256];
            for (int i = 0; i < 256; i++)
            {
                int bits = 0, v = i;
                while (v != 0) { bits += v & 1; v >>= 1; }
                t[i] = (byte)((bits & 1) == 0 ? FP : 0);
            }
            return t;
        }

        public bool LoadRom(byte[] rom, string name)
        {
            if (rom == null || rom.Length < 1024) return false;
            // Strip optional 512-byte copier header if (len % 16384 == 512)
            int off = (rom.Length % 16384 == 512) ? 512 : 0;
            int len = rom.Length - off;
            int padded = Math.Max(32768, ((len + 16383) / 16384) * 16384);
            _rom = new byte[padded];
            Buffer.BlockCopy(rom, off, _rom, 0, len);
            _romPages = padded / 16384;
            _isGameGear = name != null && name.EndsWith(".gg", StringComparison.OrdinalIgnoreCase);
            _fb = new uint[Width * Height];
            Reset();
            return true;
        }

        public void Reset()
        {
            Array.Clear(_ram, 0, _ram.Length);
            Array.Clear(_vram, 0, _vram.Length);
            Array.Clear(_cram, 0, _cram.Length);
            Array.Clear(_vdpReg, 0, _vdpReg.Length);
            _ramCtrl = 0; _slot0 = 0; _slot1 = 1 % _romPages; _slot2 = 2 % _romPages;
            _a = _f = _b = _c = _d = _e = _h = _l = 0;
            _a2 = _f2 = _b2 = _c2 = _d2 = _e2 = _h2 = _l2 = 0;
            _ix = _iy = 0; _sp = 0xDFF0; _pc = 0x0000; _ir = 0; _rr = 0;
            _iff1 = _iff2 = _halted = false;
            _vdpAddr = 0; _vdpCode = 0; _vdpBuf = 0; _vdpStatus = 0; _vdpSecond = false;
            _vdpLine = 0; _lineCounter = 255; _irqPending = false;
            _vdpReg[0] = 0x04; _vdpReg[1] = 0x00; _vdpReg[2] = 0xFF; _vdpReg[5] = 0xFF; _vdpReg[10] = 0xFF;
            for (int i = 0; i < 4; i++) { _psgTone[i] = 1; _psgVol[i] = 15; }
        }

        public byte[] GetBatteryRam() { return (byte[])_sram.Clone(); }
        public void LoadBatteryRam(byte[] ram)
        {
            if (ram != null && ram.Length > 0)
                Buffer.BlockCopy(ram, 0, _sram, 0, Math.Min(ram.Length, _sram.Length));
        }

        private byte MemRead(ushort addr)
        {
            if (addr < 0x0400) return _rom[addr]; // First 1KB always fixed
            if (addr < 0x4000) return _rom[(_slot0 % _romPages) * 16384 + addr];
            if (addr < 0x8000) return _rom[(_slot1 % _romPages) * 16384 + (addr - 0x4000)];
            if (addr < 0xC000)
            {
                if ((_ramCtrl & 0x08) != 0)
                {
                    int bank = (_ramCtrl & 0x04) != 0 ? 1 : 0;
                    return _sram[bank * 16384 + (addr - 0x8000)];
                }
                return _rom[(_slot2 % _romPages) * 16384 + (addr - 0x8000)];
            }
            return _ram[addr & 0x1FFF];
        }

        private void MemWrite(ushort addr, byte val)
        {
            if (addr >= 0x8000 && addr < 0xC000 && (_ramCtrl & 0x08) != 0)
            {
                int bank = (_ramCtrl & 0x04) != 0 ? 1 : 0;
                _sram[bank * 16384 + (addr - 0x8000)] = val;
                return;
            }
            if (addr >= 0xC000)
            {
                _ram[addr & 0x1FFF] = val;
                if (addr == 0xFFFC) _ramCtrl = val;
                else if (addr == 0xFFFD) _slot0 = val % _romPages;
                else if (addr == 0xFFFE) _slot1 = val % _romPages;
                else if (addr == 0xFFFF) _slot2 = val % _romPages;
            }
        }

        private byte IoRead(byte port)
        {
            if (_isGameGear && port == 0x00)
            {
                // Bit 7 = Start button (active low)
                return (byte)(((_joyMask & UsbGamepad.BTN_START) != 0) ? 0x7F : 0xFF);
            }
            if (port < 0x40) return 0xFF;
            if (port < 0x80) return (port & 1) == 0 ? (byte)_vdpLine : (byte)0x00; // V/H Counter
            if (port < 0xC0)
            {
                if ((port & 1) == 0) // VDP Data
                {
                    _vdpSecond = false;
                    byte r = _vdpBuf;
                    _vdpBuf = _vram[_vdpAddr & 0x3FFF];
                    _vdpAddr = (ushort)((_vdpAddr + 1) & 0x3FFF);
                    return r;
                }
                else // VDP Status
                {
                    _vdpSecond = false;
                    byte st = _vdpStatus;
                    _vdpStatus &= 0x1F;
                    _irqPending = false;
                    return st;
                }
            }
            // Joypad ports $DC / $DD
            if ((port & 1) == 0)
            {
                byte p1 = 0xFF;
                if ((_joyMask & UsbGamepad.BTN_UP) != 0) p1 &= 0xFE;
                if ((_joyMask & UsbGamepad.BTN_DOWN) != 0) p1 &= 0xFD;
                if ((_joyMask & UsbGamepad.BTN_LEFT) != 0) p1 &= 0xFB;
                if ((_joyMask & UsbGamepad.BTN_RIGHT) != 0) p1 &= 0xF7;
                if ((_joyMask & UsbGamepad.BTN_B) != 0) p1 &= 0xEF; // Button 1
                if ((_joyMask & UsbGamepad.BTN_A) != 0) p1 &= 0xDF; // Button 2
                return p1;
            }
            return 0xFF;
        }

        private void IoWrite(byte port, byte val)
        {
            if (port >= 0x40 && port < 0x80) // SN76489 PSG
            {
                if ((val & 0x80) != 0)
                {
                    _psgLatchCh = (val >> 5) & 3;
                    _psgLatchVol = (val & 0x10) != 0;
                    if (_psgLatchVol) _psgVol[_psgLatchCh] = val & 0x0F;
                    else _psgTone[_psgLatchCh] = (_psgTone[_psgLatchCh] & 0x3F0) | (val & 0x0F);
                }
                else
                {
                    if (_psgLatchVol) _psgVol[_psgLatchCh] = val & 0x0F;
                    else _psgTone[_psgLatchCh] = (_psgTone[_psgLatchCh] & 0x0F) | ((val & 0x3F) << 4);
                }
                return;
            }
            if (port >= 0x80 && port < 0xC0)
            {
                if ((port & 1) == 0) // VDP Data
                {
                    _vdpSecond = false;
                    _vdpBuf = val;
                    if (_vdpCode == 3)
                    {
                        if (_isGameGear)
                        {
                            if ((_vdpAddr & 1) == 0) _ggCramLatch = val;
                            else { _cram[(_vdpAddr - 1) & 0x3E] = _ggCramLatch; _cram[(_vdpAddr & 0x3E) | 1] = val; }
                        }
                        else _cram[_vdpAddr & 0x1F] = val;
                    }
                    else
                    {
                        _vram[_vdpAddr & 0x3FFF] = val;
                    }
                    _vdpAddr = (ushort)((_vdpAddr + 1) & 0x3FFF);
                }
                else // VDP Control
                {
                    if (!_vdpSecond)
                    {
                        _vdpLatch = val;
                        _vdpAddr = (ushort)((_vdpAddr & 0x3F00) | val);
                        _vdpSecond = true;
                    }
                    else
                    {
                        _vdpSecond = false;
                        _vdpAddr = (ushort)(_vdpLatch | ((val & 0x3F) << 8));
                        _vdpCode = (byte)(val >> 6);
                        if (_vdpCode == 0)
                        {
                            _vdpBuf = _vram[_vdpAddr & 0x3FFF];
                            _vdpAddr = (ushort)((_vdpAddr + 1) & 0x3FFF);
                        }
                        else if (_vdpCode == 2)
                        {
                            _vdpReg[val & 0x0F] = _vdpLatch;
                        }
                    }
                }
            }
        }

        // ---- Z80 Helpers ----
        private ushort BC { get { return (ushort)((_b << 8) | _c); } set { _b = (byte)(value >> 8); _c = (byte)value; } }
        private ushort DE { get { return (ushort)((_d << 8) | _e); } set { _d = (byte)(value >> 8); _e = (byte)value; } }
        private ushort HL { get { return (ushort)((_h << 8) | _l); } set { _h = (byte)(value >> 8); _l = (byte)value; } }
        private ushort Read16(ushort a) { return (ushort)(MemRead(a) | (MemRead((ushort)(a + 1)) << 8)); }
        private void Write16(ushort a, ushort v) { MemWrite(a, (byte)v); MemWrite((ushort)(a + 1), (byte)(v >> 8)); }
        private void Push(ushort v) { _sp -= 2; Write16(_sp, v); }
        private ushort Pop() { ushort v = Read16(_sp); _sp += 2; return v; }
        private byte Fetch() { _rr = (byte)((_rr & 0x80) | ((_rr + 1) & 0x7F)); return MemRead(_pc++); }
        private ushort Fetch16() { byte lo = Fetch(); byte hi = Fetch(); return (ushort)(lo | (hi << 8)); }

        private byte GetR(int idx, ushort idxReg, sbyte disp, bool useIdx)
        {
            switch (idx)
            {
                case 0: return _b; case 1: return _c; case 2: return _d; case 3: return _e;
                case 4: return useIdx ? (byte)(idxReg >> 8) : _h;
                case 5: return useIdx ? (byte)(idxReg & 0xFF) : _l;
                case 6: return MemRead(useIdx ? (ushort)(idxReg + disp) : HL);
                default: return _a;
            }
        }
        private void SetR(int idx, byte v, ref ushort idxReg, sbyte disp, bool useIdx)
        {
            switch (idx)
            {
                case 0: _b = v; break; case 1: _c = v; break; case 2: _d = v; break; case 3: _e = v; break;
                case 4: if (useIdx) idxReg = (ushort)((v << 8) | (idxReg & 0xFF)); else _h = v; break;
                case 5: if (useIdx) idxReg = (ushort)((idxReg & 0xFF00) | v); else _l = v; break;
                case 6: MemWrite(useIdx ? (ushort)(idxReg + disp) : HL, v); break;
                default: _a = v; break;
            }
        }

        private byte Inc8(byte v)
        {
            byte r = (byte)(v + 1);
            _f = (byte)((_f & FC) | (r == 0 ? FZ : 0) | (r & FS) | ((v & 0xF) == 0xF ? FH : 0) | (v == 0x7F ? FP : 0));
            return r;
        }
        private byte Dec8(byte v)
        {
            byte r = (byte)(v - 1);
            _f = (byte)((_f & FC) | FN | (r == 0 ? FZ : 0) | (r & FS) | ((v & 0xF) == 0 ? FH : 0) | (v == 0x80 ? FP : 0));
            return r;
        }
        private void Alu(int op, byte v)
        {
            int c = (_f & FC) != 0 ? 1 : 0;
            switch (op)
            {
                case 0: // ADD
                    { int r = _a + v; _f = (byte)((((byte)r == 0) ? FZ : 0) | (r & FS) | ((((_a & 0xF) + (v & 0xF)) > 0xF) ? FH : 0) | ((~(_a ^ v) & (_a ^ r) & 0x80) != 0 ? FP : 0) | (r > 0xFF ? FC : 0)); _a = (byte)r; break; }
                case 1: // ADC
                    { int r = _a + v + c; _f = (byte)((((byte)r == 0) ? FZ : 0) | (r & FS) | ((((_a & 0xF) + (v & 0xF) + c) > 0xF) ? FH : 0) | ((~(_a ^ v) & (_a ^ r) & 0x80) != 0 ? FP : 0) | (r > 0xFF ? FC : 0)); _a = (byte)r; break; }
                case 2: // SUB
                    { int r = _a - v; _f = (byte)(FN | (((byte)r == 0) ? FZ : 0) | (r & FS) | (((_a & 0xF) < (v & 0xF)) ? FH : 0) | ((((_a ^ v) & (_a ^ r) & 0x80) != 0) ? FP : 0) | (r < 0 ? FC : 0)); _a = (byte)r; break; }
                case 3: // SBC
                    { int r = _a - v - c; _f = (byte)(FN | (((byte)r == 0) ? FZ : 0) | (r & FS) | (((_a & 0xF) < (v & 0xF) + c) ? FH : 0) | ((((_a ^ v) & (_a ^ r) & 0x80) != 0) ? FP : 0) | (r < 0 ? FC : 0)); _a = (byte)r; break; }
                case 4: _a &= v; _f = (byte)(FH | (_a == 0 ? FZ : 0) | (_a & FS) | ParityTable[_a]); break;
                case 5: _a ^= v; _f = (byte)((_a == 0 ? FZ : 0) | (_a & FS) | ParityTable[_a]); break;
                case 6: _a |= v; _f = (byte)((_a == 0 ? FZ : 0) | (_a & FS) | ParityTable[_a]); break;
                case 7: // CP
                    { int r = _a - v; _f = (byte)(FN | (((byte)r == 0) ? FZ : 0) | (r & FS) | (((_a & 0xF) < (v & 0xF)) ? FH : 0) | ((((_a ^ v) & (_a ^ r) & 0x80) != 0) ? FP : 0) | (r < 0 ? FC : 0)); break; }
            }
        }
        private ushort Add16(ushort a, ushort b)
        {
            int r = a + b;
            _f = (byte)((_f & (FS | FZ | FP)) | (((a & 0xFFF) + (b & 0xFFF) > 0xFFF) ? FH : 0) | (r > 0xFFFF ? FC : 0));
            return (ushort)r;
        }
        private bool Cond(int cc)
        {
            switch (cc)
            {
                case 0: return (_f & FZ) == 0; case 1: return (_f & FZ) != 0;
                case 2: return (_f & FC) == 0; case 3: return (_f & FC) != 0;
                case 4: return (_f & FP) == 0; case 5: return (_f & FP) != 0;
                case 6: return (_f & FS) == 0; default: return (_f & FS) != 0;
            }
        }

        private byte CbShift(int op, byte v)
        {
            int c = (_f & FC) != 0 ? 1 : 0;
            int nc = 0; byte r = v;
            switch (op)
            {
                case 0: nc = v >> 7; r = (byte)((v << 1) | nc); break;
                case 1: nc = v & 1; r = (byte)((v >> 1) | (nc << 7)); break;
                case 2: nc = v >> 7; r = (byte)((v << 1) | c); break;
                case 3: nc = v & 1; r = (byte)((v >> 1) | (c << 7)); break;
                case 4: nc = v >> 7; r = (byte)(v << 1); break;
                case 5: nc = v & 1; r = (byte)((v >> 1) | (v & 0x80)); break;
                case 6: nc = v >> 7; r = (byte)((v << 1) | 1); break; // SLL
                case 7: nc = v & 1; r = (byte)(v >> 1); break;
            }
            _f = (byte)((r == 0 ? FZ : 0) | (r & FS) | ParityTable[r] | (nc != 0 ? FC : 0));
            return r;
        }

        private int StepCB(bool useIdx, ushort idxReg)
        {
            sbyte disp = useIdx ? (sbyte)Fetch() : (sbyte)0;
            byte op = Fetch();
            int reg = op & 7;
            int bit = (op >> 3) & 7;
            int grp = op >> 6;
            byte v = useIdx ? MemRead((ushort)(idxReg + disp)) : GetR(reg, 0, 0, false);

            if (grp == 1)
            {
                byte z = (byte)((v & (1 << bit)) == 0 ? (FZ | FP) : 0);
                _f = (byte)((_f & FC) | FH | z | ((bit == 7 && (v & 0x80) != 0) ? FS : 0));
                return useIdx ? 20 : (reg == 6 ? 12 : 8);
            }
            byte res = grp == 0 ? CbShift(bit, v) : (grp == 2 ? (byte)(v & ~(1 << bit)) : (byte)(v | (1 << bit)));
            if (useIdx)
            {
                MemWrite((ushort)(idxReg + disp), res);
                if (reg != 6) { ushort dummy = 0; SetR(reg, res, ref dummy, 0, false); }
                return 23;
            }
            ushort d0 = 0;
            SetR(reg, res, ref d0, 0, false);
            return reg == 6 ? 15 : 8;
        }

        private int StepED()
        {
            byte op = Fetch();
            switch (op)
            {
                case 0x40: case 0x48: case 0x50: case 0x58: case 0x60: case 0x68: case 0x70: case 0x78:
                    {
                        byte v = IoRead(_c);
                        int r = (op >> 3) & 7;
                        if (r != 6) { ushort d = 0; SetR(r, v, ref d, 0, false); }
                        _f = (byte)((_f & FC) | (v == 0 ? FZ : 0) | (v & FS) | ParityTable[v]);
                        return 12;
                    }
                case 0x41: case 0x49: case 0x51: case 0x59: case 0x61: case 0x69: case 0x71: case 0x79:
                    {
                        int r = (op >> 3) & 7;
                        IoWrite(_c, r == 6 ? (byte)0 : GetR(r, 0, 0, false));
                        return 12;
                    }
                case 0x42: case 0x52: case 0x62: case 0x72: // SBC HL, rr
                    {
                        ushort rr = op == 0x42 ? BC : op == 0x52 ? DE : op == 0x62 ? HL : _sp;
                        int c = (_f & FC) != 0 ? 1 : 0;
                        int r = HL - rr - c;
                        _f = (byte)(FN | (((ushort)r == 0) ? FZ : 0) | ((r >> 8) & FS) | (((HL & 0xFFF) < (rr & 0xFFF) + c) ? FH : 0) | ((((HL ^ rr) & (HL ^ r) & 0x8000) != 0) ? FP : 0) | (r < 0 ? FC : 0));
                        HL = (ushort)r; return 15;
                    }
                case 0x4A: case 0x5A: case 0x6A: case 0x7A: // ADC HL, rr
                    {
                        ushort rr = op == 0x4A ? BC : op == 0x5A ? DE : op == 0x6A ? HL : _sp;
                        int c = (_f & FC) != 0 ? 1 : 0;
                        int r = HL + rr + c;
                        _f = (byte)((((ushort)r == 0) ? FZ : 0) | ((r >> 8) & FS) | (((HL & 0xFFF) + (rr & 0xFFF) + c > 0xFFF) ? FH : 0) | (((~(HL ^ rr) & (HL ^ r) & 0x8000) != 0) ? FP : 0) | (r > 0xFFFF ? FC : 0));
                        HL = (ushort)r; return 15;
                    }
                case 0x43: Write16(Fetch16(), BC); return 20;
                case 0x53: Write16(Fetch16(), DE); return 20;
                case 0x63: Write16(Fetch16(), HL); return 20;
                case 0x73: Write16(Fetch16(), _sp); return 20;
                case 0x4B: BC = Read16(Fetch16()); return 20;
                case 0x5B: DE = Read16(Fetch16()); return 20;
                case 0x6B: HL = Read16(Fetch16()); return 20;
                case 0x7B: _sp = Read16(Fetch16()); return 20;
                case 0x44: case 0x4C: case 0x54: case 0x5C: case 0x64: case 0x6C: case 0x74: case 0x7C: // NEG
                    { byte tmp = _a; _a = 0; Alu(2, tmp); return 8; }
                case 0x45: case 0x4D: case 0x55: case 0x5D: case 0x65: case 0x6D: case 0x75: case 0x7D: // RETN / RETI
                    _iff1 = _iff2; _pc = Pop(); return 14;
                case 0x47: _ir = _a; return 9;
                case 0x4F: _rr = _a; return 9;
                case 0x57: _a = _ir; _f = (byte)((_f & FC) | (_a == 0 ? FZ : 0) | (_a & FS) | (_iff2 ? FP : 0)); return 9;
                case 0x5F: _a = _rr; _f = (byte)((_f & FC) | (_a == 0 ? FZ : 0) | (_a & FS) | (_iff2 ? FP : 0)); return 9;
                case 0x67: // RRD
                    { byte m = MemRead(HL); MemWrite(HL, (byte)((_a << 4) | (m >> 4))); _a = (byte)((_a & 0xF0) | (m & 0x0F)); _f = (byte)((_f & FC) | (_a == 0 ? FZ : 0) | (_a & FS) | ParityTable[_a]); return 18; }
                case 0x6F: // RLD
                    { byte m = MemRead(HL); MemWrite(HL, (byte)((m << 4) | (_a & 0x0F))); _a = (byte)((_a & 0xF0) | (m >> 4)); _f = (byte)((_f & FC) | (_a == 0 ? FZ : 0) | (_a & FS) | ParityTable[_a]); return 18; }
                case 0xA0: case 0xB0: // LDI / LDIR
                    MemWrite(DE, MemRead(HL)); HL++; DE++; BC--;
                    _f = (byte)((_f & (FS | FZ | FC)) | (BC != 0 ? FP : 0));
                    if (op == 0xB0 && BC != 0) { _pc -= 2; return 21; }
                    return 16;
                case 0xA8: case 0xB8: // LDD / LDDR
                    MemWrite(DE, MemRead(HL)); HL--; DE--; BC--;
                    _f = (byte)((_f & (FS | FZ | FC)) | (BC != 0 ? FP : 0));
                    if (op == 0xB8 && BC != 0) { _pc -= 2; return 21; }
                    return 16;
                case 0xA1: case 0xB1: // CPI / CPIR
                    { byte v = MemRead(HL); HL++; BC--; int r = _a - v; _f = (byte)((_f & FC) | FN | ((byte)r == 0 ? FZ : 0) | (r & FS) | (((_a & 0xF) < (v & 0xF)) ? FH : 0) | (BC != 0 ? FP : 0)); if (op == 0xB1 && BC != 0 && (byte)r != 0) { _pc -= 2; return 21; } return 16; }
                case 0xA9: case 0xB9: // CPD / CPDR
                    { byte v = MemRead(HL); HL--; BC--; int r = _a - v; _f = (byte)((_f & FC) | FN | ((byte)r == 0 ? FZ : 0) | (r & FS) | (((_a & 0xF) < (v & 0xF)) ? FH : 0) | (BC != 0 ? FP : 0)); if (op == 0xB9 && BC != 0 && (byte)r != 0) { _pc -= 2; return 21; } return 16; }
                case 0xA2: case 0xB2: // INI / INIR
                    MemWrite(HL, IoRead(_c)); HL++; _b--; _f = (byte)(FN | (_b == 0 ? FZ : 0));
                    if (op == 0xB2 && _b != 0) { _pc -= 2; return 21; }
                    return 16;
                case 0xA3: case 0xB3: // OUTI / OTIR
                    _b--; IoWrite(_c, MemRead(HL)); HL++; _f = (byte)(FN | (_b == 0 ? FZ : 0));
                    if (op == 0xB3 && _b != 0) { _pc -= 2; return 21; }
                    return 16;
                case 0xAB: case 0xBB: // OUTD / OTDR
                    _b--; IoWrite(_c, MemRead(HL)); HL--; _f = (byte)(FN | (_b == 0 ? FZ : 0));
                    if (op == 0xBB && _b != 0) { _pc -= 2; return 21; }
                    return 16;
                default: return 8;
            }
        }

        private int StepCpu()
        {
            if (_irqPending && _iff1)
            {
                _halted = false;
                _iff1 = _iff2 = false;
                Push(_pc);
                _pc = 0x0038; // IM1
                return 13;
            }
            if (_halted) return 4;

            bool useIdx = false;
            bool isIy = false;
            byte op = Fetch();
            while (op == 0xDD || op == 0xFD)
            {
                useIdx = true;
                isIy = (op == 0xFD);
                op = Fetch();
            }

            ushort idxReg = isIy ? _iy : _ix;
            int cyc = ExecOp(op, useIdx, ref idxReg);
            if (useIdx) { if (isIy) _iy = idxReg; else _ix = idxReg; }
            return cyc;
        }

        private int ExecOp(byte op, bool useIdx, ref ushort idxReg)
        {
            if (op == 0xCB) return StepCB(useIdx, idxReg);
            if (op == 0xED) return StepED();

            if (op >= 0x40 && op <= 0x7F)
            {
                if (op == 0x76) { _halted = true; return 4; }
                int dst = (op >> 3) & 7, src = op & 7;
                sbyte disp = (useIdx && (dst == 6 || src == 6)) ? (sbyte)Fetch() : (sbyte)0;
                byte val = GetR(src, idxReg, disp, useIdx && (src == 6 || dst != 6));
                SetR(dst, val, ref idxReg, disp, useIdx && (dst == 6 || src != 6));
                return (dst == 6 || src == 6) ? (useIdx ? 19 : 7) : 4;
            }
            if (op >= 0x80 && op <= 0xBF)
            {
                int src = op & 7;
                sbyte disp = (useIdx && src == 6) ? (sbyte)Fetch() : (sbyte)0;
                Alu((op >> 3) & 7, GetR(src, idxReg, disp, useIdx));
                return src == 6 ? (useIdx ? 19 : 7) : 4;
            }

            switch (op)
            {
                case 0x00: return 4;
                case 0x08: { byte ta = _a, tf = _f; _a = _a2; _f = _f2; _a2 = ta; _f2 = tf; return 4; }
                case 0xD9:
                    { byte tb = _b, tc = _c, td = _d, te = _e, th = _h, tl = _l; _b = _b2; _c = _c2; _d = _d2; _e = _e2; _h = _h2; _l = _l2; _b2 = tb; _c2 = tc; _d2 = td; _e2 = te; _h2 = th; _l2 = tl; return 4; }
                case 0x10: { sbyte o = (sbyte)Fetch(); _b--; if (_b != 0) { _pc = (ushort)(_pc + o); return 13; } return 8; }
                case 0x18: { sbyte o = (sbyte)Fetch(); _pc = (ushort)(_pc + o); return 12; }
                case 0x20: case 0x28: case 0x30: case 0x38: { sbyte o = (sbyte)Fetch(); if (Cond((op >> 3) & 3)) { _pc = (ushort)(_pc + o); return 12; } return 7; }
                case 0x01: BC = Fetch16(); return 10;
                case 0x11: DE = Fetch16(); return 10;
                case 0x21: if (useIdx) idxReg = Fetch16(); else HL = Fetch16(); return 10;
                case 0x31: _sp = Fetch16(); return 10;
                case 0x02: MemWrite(BC, _a); return 7;
                case 0x12: MemWrite(DE, _a); return 7;
                case 0x22: Write16(Fetch16(), useIdx ? idxReg : HL); return 16;
                case 0x32: MemWrite(Fetch16(), _a); return 13;
                case 0x0A: _a = MemRead(BC); return 7;
                case 0x1A: _a = MemRead(DE); return 7;
                case 0x2A: if (useIdx) idxReg = Read16(Fetch16()); else HL = Read16(Fetch16()); return 16;
                case 0x3A: _a = MemRead(Fetch16()); return 13;
                case 0x03: BC++; return 6; case 0x13: DE++; return 6; case 0x23: if (useIdx) idxReg++; else HL++; return 6; case 0x33: _sp++; return 6;
                case 0x0B: BC--; return 6; case 0x1B: DE--; return 6; case 0x2B: if (useIdx) idxReg--; else HL--; return 6; case 0x3B: _sp--; return 6;
                case 0x04: case 0x0C: case 0x14: case 0x1C: case 0x24: case 0x2C: case 0x34: case 0x3C:
                    { int r = (op >> 3) & 7; sbyte d = (useIdx && r == 6) ? (sbyte)Fetch() : (sbyte)0; SetR(r, Inc8(GetR(r, idxReg, d, useIdx)), ref idxReg, d, useIdx); return r == 6 ? 11 : 4; }
                case 0x05: case 0x0D: case 0x15: case 0x1D: case 0x25: case 0x2D: case 0x35: case 0x3D:
                    { int r = (op >> 3) & 7; sbyte d = (useIdx && r == 6) ? (sbyte)Fetch() : (sbyte)0; SetR(r, Dec8(GetR(r, idxReg, d, useIdx)), ref idxReg, d, useIdx); return r == 6 ? 11 : 4; }
                case 0x06: case 0x0E: case 0x16: case 0x1E: case 0x26: case 0x2E: case 0x36: case 0x3E:
                    { int r = (op >> 3) & 7; sbyte d = (useIdx && r == 6) ? (sbyte)Fetch() : (sbyte)0; SetR(r, Fetch(), ref idxReg, d, useIdx); return r == 6 ? 10 : 7; }
                case 0x09: if (useIdx) idxReg = Add16(idxReg, BC); else HL = Add16(HL, BC); return 11;
                case 0x19: if (useIdx) idxReg = Add16(idxReg, DE); else HL = Add16(HL, DE); return 11;
                case 0x29: if (useIdx) idxReg = Add16(idxReg, idxReg); else HL = Add16(HL, HL); return 11;
                case 0x39: if (useIdx) idxReg = Add16(idxReg, _sp); else HL = Add16(HL, _sp); return 11;
                case 0x07: { int c = _a >> 7; _a = (byte)((_a << 1) | c); _f = (byte)((_f & (FS | FZ | FP)) | c); return 4; }
                case 0x0F: { int c = _a & 1; _a = (byte)((_a >> 1) | (c << 7)); _f = (byte)((_f & (FS | FZ | FP)) | c); return 4; }
                case 0x17: { int c = _a >> 7; _a = (byte)((_a << 1) | (_f & FC)); _f = (byte)((_f & (FS | FZ | FP)) | c); return 4; }
                case 0x1F: { int c = _a & 1; _a = (byte)((_a >> 1) | ((_f & FC) << 7)); _f = (byte)((_f & (FS | FZ | FP)) | c); return 4; }
                case 0x27: // DAA
                    {
                        int corr = 0; bool nc = (_f & FC) != 0;
                        if ((_f & FH) != 0 || (_a & 0xF) > 9) corr |= 0x06;
                        if (nc || _a > 0x99) { corr |= 0x60; nc = true; }
                        _a = (byte)((_f & FN) != 0 ? (_a - corr) : (_a + corr));
                        _f = (byte)((_f & FN) | (_a == 0 ? FZ : 0) | (_a & FS) | ParityTable[_a] | (nc ? FC : 0));
                        return 4;
                    }
                case 0x2F: _a = (byte)~_a; _f |= (FN | FH); return 4;
                case 0x37: _f = (byte)((_f & (FS | FZ | FP)) | FC); return 4;
                case 0x3F: _f = (byte)((_f & (FS | FZ | FP)) | ((_f & FC) != 0 ? FH : FC)); return 4;
                case 0xC1: BC = Pop(); return 10; case 0xD1: DE = Pop(); return 10;
                case 0xE1: if (useIdx) idxReg = Pop(); else HL = Pop(); return 10;
                case 0xF1: { ushort v = Pop(); _a = (byte)(v >> 8); _f = (byte)v; return 10; }
                case 0xC5: Push(BC); return 11; case 0xD5: Push(DE); return 11;
                case 0xE5: Push(useIdx ? idxReg : HL); return 11;
                case 0xF5: Push((ushort)((_a << 8) | _f)); return 11;
                case 0xC3: _pc = Fetch16(); return 10;
                case 0xC2: case 0xCA: case 0xD2: case 0xDA: case 0xE2: case 0xEA: case 0xF2: case 0xFA:
                    { ushort t = Fetch16(); if (Cond((op >> 3) & 7)) _pc = t; return 10; }
                case 0xCD: { ushort t = Fetch16(); Push(_pc); _pc = t; return 17; }
                case 0xC4: case 0xCC: case 0xD4: case 0xDC: case 0xE4: case 0xEC: case 0xF4: case 0xFC:
                    { ushort t = Fetch16(); if (Cond((op >> 3) & 7)) { Push(_pc); _pc = t; return 17; } return 10; }
                case 0xC9: _pc = Pop(); return 10;
                case 0xC0: case 0xC8: case 0xD0: case 0xD8: case 0xE0: case 0xE8: case 0xF0: case 0xF8:
                    if (Cond((op >> 3) & 7)) { _pc = Pop(); return 11; } return 5;
                case 0xC7: case 0xCF: case 0xD7: case 0xDF: case 0xE7: case 0xEF: case 0xF7: case 0xFF:
                    Push(_pc); _pc = (ushort)(op & 0x38); return 11;
                case 0xC6: case 0xCE: case 0xD6: case 0xDE: case 0xE6: case 0xEE: case 0xF6: case 0xFE:
                    Alu((op >> 3) & 7, Fetch()); return 7;
                case 0xD3: IoWrite(Fetch(), _a); return 11;
                case 0xDB: _a = IoRead(Fetch()); return 11;
                case 0xE3: { ushort v = Read16(_sp); Write16(_sp, useIdx ? idxReg : HL); if (useIdx) idxReg = v; else HL = v; return 19; }
                case 0xEB: { ushort t = DE; DE = HL; HL = t; return 4; }
                case 0xE9: _pc = useIdx ? idxReg : HL; return 4;
                case 0xF9: _sp = useIdx ? idxReg : HL; return 6;
                case 0xF3: _iff1 = _iff2 = false; return 4;
                case 0xFB: _iff1 = _iff2 = true; return 4;
                default: return 4;
            }
        }

        private uint GetColor(int idx)
        {
            if (_isGameGear)
            {
                int i = (idx & 31) * 2;
                int v = _cram[i] | (_cram[i + 1] << 8);
                uint r = (uint)((v & 0x0F) * 17);
                uint g = (uint)(((v >> 4) & 0x0F) * 17);
                uint b = (uint)(((v >> 8) & 0x0F) * 17);
                return 0xFF000000u | (r << 16) | (g << 8) | b;
            }
            else
            {
                byte c = _cram[idx & 31];
                uint r = (uint)((c & 3) * 85);
                uint g = (uint)(((c >> 2) & 3) * 85);
                uint b = (uint)(((c >> 4) & 3) * 85);
                return 0xFF000000u | (r << 16) | (g << 8) | b;
            }
        }

        private void RenderScanline(int y)
        {
            int rowOff = y * 256;
            uint backdrop = GetColor(16 + (_vdpReg[7] & 0x0F));
            if ((_vdpReg[1] & 0x40) == 0)
            {
                for (int x = 0; x < 256; x++) _fullFb[rowOff + x] = backdrop;
                return;
            }

            int ntBase = (_vdpReg[2] & 0x0E) << 10;
            int scrollX = _vdpReg[8];
            int scrollY = _vdpReg[9];
            bool lockTop = (_vdpReg[0] & 0x40) != 0 && y < 16;
            bool maskLeft = (_vdpReg[0] & 0x20) != 0;

            for (int x = 0; x < 256; x++)
            {
                int sx = lockTop ? x : ((x - scrollX) & 0xFF);
                int sy = (y + scrollY) % 224;
                int tx = sx >> 3;
                int ty = sy >> 3;
                int ntAddr = (ntBase + (ty * 32 + tx) * 2) & 0x3FFF;
                int entry = _vram[ntAddr] | (_vram[ntAddr + 1] << 8);
                int tile = entry & 0x1FF;
                bool flipX = (entry & 0x200) != 0;
                bool flipY = (entry & 0x400) != 0;
                int palOff = (entry & 0x800) != 0 ? 16 : 0;
                bool prio = (entry & 0x1000) != 0;

                int fy = flipY ? (7 - (sy & 7)) : (sy & 7);
                int fx = flipX ? (sx & 7) : (7 - (sx & 7));
                int pat = (tile * 32 + fy * 4) & 0x3FFF;
                int c = ((_vram[pat] >> fx) & 1) |
                        (((_vram[pat + 1] >> fx) & 1) << 1) |
                        (((_vram[pat + 2] >> fx) & 1) << 2) |
                        (((_vram[pat + 3] >> fx) & 1) << 3);

                _bgPrio[x] = (byte)((prio && c != 0) ? 1 : 0);
                _fullFb[rowOff + x] = GetColor(palOff + c);
            }

            // Sprites (SAT at Reg5)
            int satBase = (_vdpReg[5] & 0x7E) << 7;
            int spPatBase = (_vdpReg[6] & 0x04) != 0 ? 256 : 0;
            int spH = (_vdpReg[1] & 0x02) != 0 ? 16 : 8;
            int shiftX = (_vdpReg[0] & 0x08) != 0 ? -8 : 0;

            int drawn = 0;
            for (int i = 0; i < 64; i++)
            {
                int sy = _vram[(satBase + i) & 0x3FFF];
                if (sy == 0xD0) break;
                if (sy > 0xD0) sy -= 256;
                sy += 1;
                if (y < sy || y >= sy + spH) continue;
                if (++drawn > 8) { _vdpStatus |= 0x40; break; }

                int sx = _vram[(satBase + 128 + i * 2) & 0x3FFF] + shiftX;
                int tile = _vram[(satBase + 128 + i * 2 + 1) & 0x3FFF];
                if (spH == 16) tile &= 0xFE;
                int pat = ((spPatBase + tile) * 32 + (y - sy) * 4) & 0x3FFF;

                for (int col = 0; col < 8; col++)
                {
                    int px = sx + col;
                    if (px < 0 || px >= 256) continue;
                    int bit = 7 - col;
                    int c = ((_vram[pat] >> bit) & 1) |
                            (((_vram[pat + 1] >> bit) & 1) << 1) |
                            (((_vram[pat + 2] >> bit) & 1) << 2) |
                            (((_vram[pat + 3] >> bit) & 1) << 3);
                    if (c != 0 && _bgPrio[px] == 0)
                        _fullFb[rowOff + px] = GetColor(16 + c);
                }
            }

            if (maskLeft)
                for (int x = 0; x < 8; x++) _fullFb[rowOff + x] = backdrop;
        }

        private void RenderAudio(short[] buf, int count)
        {
            if (buf == null || count <= 0) return;
            for (int i = 0; i < count; i++)
            {
                double s = 0;
                for (int ch = 0; ch < 3; ch++)
                {
                    if (_psgVol[ch] >= 15 || _psgTone[ch] < 2) continue;
                    double hz = 3579545.0 / (32.0 * _psgTone[ch]);
                    if (hz > 30 && hz < 9500)
                    {
                        _psgPhase[ch] = (_psgPhase[ch] + hz / 22050.0) % 1.0;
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

        public void StepFrame(int joyMask, short[] audioOut, int audioSamples)
        {
            _joyMask = joyMask;
            for (int line = 0; line < 262; line++)
            {
                _vdpLine = line < 219 ? line : (line - 6);
                if (line < 192) RenderScanline(line);

                int cyc = 0;
                while (cyc < 228) cyc += StepCpu();

                if (line <= 192)
                {
                    if (--_lineCounter < 0)
                    {
                        _lineCounter = _vdpReg[10];
                        if ((_vdpReg[0] & 0x10) != 0) _irqPending = true;
                    }
                }
                else
                {
                    _lineCounter = _vdpReg[10];
                }

                if (line == 192)
                {
                    _vdpStatus |= 0x80;
                    if ((_vdpReg[1] & 0x20) != 0) _irqPending = true;
                }
            }

            if (_isGameGear)
            {
                // Crop center 160x144 (x=48..207, y=24..167)
                for (int y = 0; y < 144; y++)
                    Array.Copy(_fullFb, (y + 24) * 256 + 48, _fb, y * 160, 160);
            }
            else
            {
                Array.Copy(_fullFb, _fb, 256 * 192);
            }

            RenderAudio(audioOut, audioSamples);
        }

        public byte[] SaveState()
        {
            using (MemoryStream ms = new MemoryStream())
            using (BinaryWriter bw = new BinaryWriter(ms))
            {
                bw.Write(0x31534D53); // SMS1
                bw.Write(_a); bw.Write(_f); bw.Write(_b); bw.Write(_c); bw.Write(_d); bw.Write(_e); bw.Write(_h); bw.Write(_l);
                bw.Write(_a2); bw.Write(_f2); bw.Write(_b2); bw.Write(_c2); bw.Write(_d2); bw.Write(_e2); bw.Write(_h2); bw.Write(_l2);
                bw.Write(_ix); bw.Write(_iy); bw.Write(_sp); bw.Write(_pc); bw.Write(_ir); bw.Write(_rr);
                bw.Write(_iff1); bw.Write(_iff2); bw.Write(_halted);
                bw.Write(_ramCtrl); bw.Write(_slot0); bw.Write(_slot1); bw.Write(_slot2);
                bw.Write(_vdpReg); bw.Write(_vdpAddr); bw.Write(_vdpCode); bw.Write(_vdpBuf); bw.Write(_vdpStatus); bw.Write(_vdpSecond);
                bw.Write(_ram); bw.Write(_sram); bw.Write(_vram); bw.Write(_cram);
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
                    if (br.ReadInt32() != 0x31534D53) return false;
                    _a = br.ReadByte(); _f = br.ReadByte(); _b = br.ReadByte(); _c = br.ReadByte();
                    _d = br.ReadByte(); _e = br.ReadByte(); _h = br.ReadByte(); _l = br.ReadByte();
                    _a2 = br.ReadByte(); _f2 = br.ReadByte(); _b2 = br.ReadByte(); _c2 = br.ReadByte();
                    _d2 = br.ReadByte(); _e2 = br.ReadByte(); _h2 = br.ReadByte(); _l2 = br.ReadByte();
                    _ix = br.ReadUInt16(); _iy = br.ReadUInt16(); _sp = br.ReadUInt16(); _pc = br.ReadUInt16();
                    _ir = br.ReadByte(); _rr = br.ReadByte(); _iff1 = br.ReadBoolean(); _iff2 = br.ReadBoolean(); _halted = br.ReadBoolean();
                    _ramCtrl = br.ReadByte(); _slot0 = br.ReadInt32(); _slot1 = br.ReadInt32(); _slot2 = br.ReadInt32();
                    Buffer.BlockCopy(br.ReadBytes(16), 0, _vdpReg, 0, 16);
                    _vdpAddr = br.ReadUInt16(); _vdpCode = br.ReadByte(); _vdpBuf = br.ReadByte(); _vdpStatus = br.ReadByte(); _vdpSecond = br.ReadBoolean();
                    Buffer.BlockCopy(br.ReadBytes(8192), 0, _ram, 0, 8192);
                    Buffer.BlockCopy(br.ReadBytes(32768), 0, _sram, 0, 32768);
                    Buffer.BlockCopy(br.ReadBytes(16384), 0, _vram, 0, 16384);
                    Buffer.BlockCopy(br.ReadBytes(64), 0, _cram, 0, 64);
                    return true;
                }
            }
            catch { return false; }
        }
    }
}
