using System;
using System.Collections.Generic;
using System.Drawing;
using System.Drawing.Drawing2D;
using System.Runtime.InteropServices;
using System.Windows.Forms;

namespace Surface2Hub
{
    public static class Theme
    {
        public static readonly Color Bg = Color.FromArgb(10, 18, 36);
        public static readonly Color Panel = Color.FromArgb(18, 30, 56);
        public static readonly Color Card = Color.FromArgb(26, 42, 74);
        public static readonly Color CardHover = Color.FromArgb(36, 58, 98);
        public static readonly Color Border = Color.FromArgb(68, 98, 148);
        public static readonly Color Accent = Color.FromArgb(56, 189, 248);
        public static readonly Color Accent2 = Color.FromArgb(139, 92, 246);
        public static readonly Color Green = Color.FromArgb(34, 197, 94);
        public static readonly Color Amber = Color.FromArgb(245, 158, 11);
        public static readonly Color Red = Color.FromArgb(239, 68, 68);
        public static readonly Color Pink = Color.FromArgb(236, 72, 153);
        public static readonly Color Text = Color.FromArgb(248, 250, 252);
        public static readonly Color Muted = Color.FromArgb(176, 196, 222);

        public static Font TitleFont = new Font("Segoe UI", 16f, FontStyle.Bold);
        public static Font SubFont = new Font("Segoe UI", 11f, FontStyle.Bold);
        public static Font BodyFont = new Font("Segoe UI", 9.5f, FontStyle.Regular);
        public static Font BoldBodyFont = new Font("Segoe UI", 9.5f, FontStyle.Bold);
        public static Font SmallFont = new Font("Segoe UI", 8.2f, FontStyle.Regular);
        public static Font SmallBoldFont = new Font("Segoe UI", 8.5f, FontStyle.Bold);
        public static Font MonoFont = new Font("Consolas", 9.5f, FontStyle.Regular);
        public static Font BigFont = new Font("Segoe UI", 28f, FontStyle.Bold);
        public static readonly StringFormat CenterSf = new StringFormat { Alignment = StringAlignment.Center, LineAlignment = StringAlignment.Center, Trimming = StringTrimming.EllipsisCharacter, FormatFlags = StringFormatFlags.NoWrap };
        public static readonly StringFormat WrapCenterSf = new StringFormat { Alignment = StringAlignment.Center, LineAlignment = StringAlignment.Center, Trimming = StringTrimming.EllipsisWord };

        public static Button MakeButton(string text, Color accent, int width, int height)
        {
            RoundedGlassButton b = new RoundedGlassButton(accent, false);
            b.Text = text;
            b.Width = width;
            b.Height = height;
            b.ForeColor = Color.White;
            b.Font = new Font("Segoe UI", 9.5f, FontStyle.Bold);
            b.Cursor = Cursors.Hand;
            return b;
        }

        public static Button MakePrimaryButton(string text, Color bg, int width, int height)
        {
            RoundedGlassButton b = new RoundedGlassButton(bg, true);
            b.Text = text;
            b.Width = width;
            b.Height = height;
            b.ForeColor = Color.White;
            b.Font = new Font("Segoe UI", 9.5f, FontStyle.Bold);
            b.Cursor = Cursors.Hand;
            return b;
        }

        public static TextBox MakeTextBox(string text, int width)
        {
            TextBox tb = new TextBox();
            tb.Text = text;
            tb.Width = width;
            tb.BackColor = Bg;
            tb.ForeColor = Text;
            tb.BorderStyle = BorderStyle.FixedSingle;
            tb.Font = BodyFont;
            return tb;
        }

        public static Label MakeLabel(string text, Font f, Color c)
        {
            Label l = new Label();
            l.Text = text;
            l.Font = f;
            l.ForeColor = c;
            l.AutoSize = true;
            l.UseMnemonic = false;
            l.BackColor = Color.Transparent;
            return l;
        }

        public static Panel MakeCard(int pad)
        {
            Panel p = new Panel();
            p.BackColor = Card;
            p.Padding = new Padding(pad);
            return p;
        }

        public static void StyleListView(ListView lv)
        {
            lv.BackColor = Bg;
            lv.ForeColor = Text;
            lv.BorderStyle = BorderStyle.FixedSingle;
            lv.FullRowSelect = true;
            lv.GridLines = false;
            lv.Font = BodyFont;
            lv.View = View.Details;
        }
    }

    /// <summary>
    /// Drop-in Button subclass painted as a glossy iOS 27 Liquid Glass water-drop pill so every
    /// sub-module automatically inherits the translucent droplet aesthetic!
    /// </summary>
    public class RoundedGlassButton : Button
    {
        private readonly Color _accent;
        private readonly bool _primary;
        private bool _hover;
        private bool _down;

        public RoundedGlassButton(Color accent, bool primary)
        {
            _accent = accent;
            _primary = primary;
            this.FlatStyle = FlatStyle.Flat;
            this.FlatAppearance.BorderSize = 0;
            this.DoubleBuffered = true;
            this.BackColor = Color.Transparent;
            this.SetStyle(ControlStyles.AllPaintingInWmPaint | ControlStyles.UserPaint | ControlStyles.OptimizedDoubleBuffer | ControlStyles.SupportsTransparentBackColor, true);
        }

        protected override void OnMouseEnter(EventArgs e) { _hover = true; Invalidate(); base.OnMouseEnter(e); }
        protected override void OnMouseLeave(EventArgs e) { _hover = false; _down = false; Invalidate(); base.OnMouseLeave(e); }
        protected override void OnMouseDown(MouseEventArgs e) { _down = true; Invalidate(); base.OnMouseDown(e); }
        protected override void OnMouseUp(MouseEventArgs e) { _down = false; Invalidate(); base.OnMouseUp(e); }

        protected override void OnPaint(PaintEventArgs e)
        {
            Graphics g = e.Graphics;
            g.SmoothingMode = SmoothingMode.AntiAlias;
            g.TextRenderingHint = System.Drawing.Text.TextRenderingHint.ClearTypeGridFit;
            Color parentBg = Parent != null && Parent.BackColor != Color.Transparent ? Parent.BackColor : Theme.Panel;
            using (SolidBrush clr = new SolidBrush(parentBg))
                g.FillRectangle(clr, ClientRectangle);

            Rectangle r = new Rectangle(1, 1, Math.Max(4, Width - 3), Math.Max(4, Height - 4));
            float rad = Math.Min(16f, r.Height * 0.44f);
            using (GraphicsPath gp = LiquidGlass.RoundedRect(r, rad))
            {
                Color c1 = _primary
                    ? Color.FromArgb(_down ? 245 : (_hover ? 230 : 205), ControlPaint.Light(_accent, 0.15f))
                    : Color.FromArgb(_down ? 120 : (_hover ? 95 : 65), _accent.R / 2 + 120, _accent.G / 2 + 120, _accent.B / 2 + 120);
                Color c2 = _primary
                    ? Color.FromArgb(_down ? 245 : (_hover ? 220 : 185), ControlPaint.Dark(_accent, 0.2f))
                    : Color.FromArgb(_down ? 100 : (_hover ? 72 : 44), _accent);

                using (LinearGradientBrush bg = new LinearGradientBrush(r, c1, c2, 110f))
                    g.FillPath(bg, gp);

                // Top water-drop specular curve
                Region old = g.Clip;
                g.SetClip(gp, CombineMode.Intersect);
                using (LinearGradientBrush gl = new LinearGradientBrush(
                    new Rectangle(r.X, r.Y, r.Width, Math.Max(4, r.Height / 2 + 2)),
                    Color.FromArgb(_hover ? 125 : 92, 255, 255, 255),
                    Color.FromArgb(0, 255, 255, 255), 90f))
                    g.FillEllipse(gl, r.X - 6, r.Y - r.Height * 0.25f, r.Width + 12, r.Height * 0.78f);
                g.Clip = old;

                using (LinearGradientBrush rim = new LinearGradientBrush(r,
                    Color.FromArgb(_hover ? 235 : 180, 255, 255, 255),
                    Color.FromArgb(_hover ? 175 : 115, _accent), 125f))
                using (Pen rp = new Pen(rim, _hover ? 1.7f : 1.25f))
                    g.DrawPath(rp, gp);
            }

            using (StringFormat sf = new StringFormat { Alignment = StringAlignment.Center, LineAlignment = StringAlignment.Center, Trimming = StringTrimming.EllipsisCharacter })
            using (Brush tb = new SolidBrush(ForeColor))
                g.DrawString(Text, Font, tb, r, sf);
        }
    }

    public class DoubleBufferedPanel : Panel
    {
        public DoubleBufferedPanel()
        {
            this.DoubleBuffered = true;
            this.ResizeRedraw = true;
            this.SetStyle(ControlStyles.AllPaintingInWmPaint | ControlStyles.UserPaint | ControlStyles.OptimizedDoubleBuffer, true);
        }
    }

    public abstract class HubModule : UserControl
    {
        public abstract string ModuleId { get; }
        public abstract string ModuleTitle { get; }
        public abstract string ModuleIcon { get; }
        public abstract string ModuleDescription { get; }
        public abstract Color ModuleAccent { get; }

        public virtual void OnActivated() { }
        public virtual void OnDeactivated() { }
        public virtual bool HandleKeyDown(Keys key) { return false; }
        public virtual bool HandleKeyUp(Keys key) { return false; }

        protected HubModule()
        {
            this.Dock = DockStyle.Fill;
            this.BackColor = Theme.Bg;
            this.ForeColor = Theme.Text;
            this.DoubleBuffered = true;
        }
    }

    /// <summary>
    /// Low-latency PCM waveOut audio engine (winmm.dll) for emulators, synth piano, and UI chimes.
    /// Zero external dependencies — works natively on Windows RT 8.1 ARM32 and Windows 10/11 x64.
    /// </summary>
    public class WaveOutEngine : IDisposable
    {
        [StructLayout(LayoutKind.Sequential)]
        private struct WAVEFORMATEX
        {
            public ushort wFormatTag;
            public ushort nChannels;
            public uint nSamplesPerSec;
            public uint nAvgBytesPerSec;
            public ushort nBlockAlign;
            public ushort wBitsPerSample;
            public ushort cbSize;
        }

        [StructLayout(LayoutKind.Sequential)]
        private struct WAVEHDR
        {
            public IntPtr lpData;
            public uint dwBufferLength;
            public uint dwBytesRecorded;
            public IntPtr dwUser;
            public uint dwFlags;
            public uint dwLoops;
            public IntPtr lpNext;
            public IntPtr reserved;
        }

        [DllImport("winmm.dll")]
        private static extern int waveOutOpen(out IntPtr hWaveOut, int uDeviceID, ref WAVEFORMATEX lpFormat, IntPtr dwCallback, IntPtr dwInstance, int dwFlags);
        [DllImport("winmm.dll")]
        private static extern int waveOutPrepareHeader(IntPtr hWaveOut, IntPtr lpWaveOutHdr, int uSize);
        [DllImport("winmm.dll")]
        private static extern int waveOutUnprepareHeader(IntPtr hWaveOut, IntPtr lpWaveOutHdr, int uSize);
        [DllImport("winmm.dll")]
        private static extern int waveOutWrite(IntPtr hWaveOut, IntPtr lpWaveOutHdr, int uSize);
        [DllImport("winmm.dll")]
        private static extern int waveOutReset(IntPtr hWaveOut);
        [DllImport("winmm.dll")]
        private static extern int waveOutClose(IntPtr hWaveOut);

        private const int WAVE_MAPPER = -1;
        private const uint WHDR_DONE = 1;
        private const int NUM_BUFS = 6;

        private IntPtr _hWave = IntPtr.Zero;
        private readonly int _sampleRate;
        private readonly int _samplesPerBuf;
        private readonly IntPtr[] _hdrPtrs = new IntPtr[NUM_BUFS];
        private readonly IntPtr[] _dataPtrs = new IntPtr[NUM_BUFS];
        private readonly int _bufBytes;
        private int _nextIdx = 0;
        private bool _ok = false;
        private readonly object _lock = new object();

        public bool IsOpen { get { return _ok; } }
        public int SampleRate { get { return _sampleRate; } }

        public WaveOutEngine(int sampleRate, int samplesPerBuf)
        {
            _sampleRate = sampleRate;
            _samplesPerBuf = samplesPerBuf;
            _bufBytes = samplesPerBuf * 2; // 16-bit mono PCM

            WAVEFORMATEX fmt = new WAVEFORMATEX();
            fmt.wFormatTag = 1; // PCM
            fmt.nChannels = 1;
            fmt.nSamplesPerSec = (uint)sampleRate;
            fmt.wBitsPerSample = 16;
            fmt.nBlockAlign = 2;
            fmt.nAvgBytesPerSec = (uint)(sampleRate * 2);
            fmt.cbSize = 0;

            try
            {
                int res = waveOutOpen(out _hWave, WAVE_MAPPER, ref fmt, IntPtr.Zero, IntPtr.Zero, 0);
                if (res != 0 || _hWave == IntPtr.Zero)
                {
                    _ok = false;
                    return;
                }
                int hdrSize = Marshal.SizeOf(typeof(WAVEHDR));
                for (int i = 0; i < NUM_BUFS; i++)
                {
                    _dataPtrs[i] = Marshal.AllocHGlobal(_bufBytes);
                    byte[] zeros = new byte[_bufBytes];
                    Marshal.Copy(zeros, 0, _dataPtrs[i], _bufBytes);
                    WAVEHDR hdr = new WAVEHDR();
                    hdr.lpData = _dataPtrs[i];
                    hdr.dwBufferLength = (uint)_bufBytes;
                    hdr.dwFlags = 0;
                    _hdrPtrs[i] = Marshal.AllocHGlobal(hdrSize);
                    Marshal.StructureToPtr(hdr, _hdrPtrs[i], false);
                    waveOutPrepareHeader(_hWave, _hdrPtrs[i], hdrSize);
                    // Mark initially done so WriteSamples can reuse immediately
                    Marshal.WriteInt32(_hdrPtrs[i], Marshal.OffsetOf(typeof(WAVEHDR), "dwFlags").ToInt32(), (int)(WHDR_DONE | 2));
                }
                _ok = true;
            }
            catch
            {
                _ok = false;
            }
        }

        public void WriteSamples(short[] samples, int count)
        {
            if (!_ok || samples == null || count <= 0) return;
            lock (_lock)
            {
                if (!_ok) return;
                int n = Math.Min(count, _samplesPerBuf);
                int flagOff = Marshal.OffsetOf(typeof(WAVEHDR), "dwFlags").ToInt32();
                int lenOff = Marshal.OffsetOf(typeof(WAVEHDR), "dwBufferLength").ToInt32();
                int hdrSize = Marshal.SizeOf(typeof(WAVEHDR));

                for (int attempt = 0; attempt < NUM_BUFS; attempt++)
                {
                    int idx = (_nextIdx + attempt) % NUM_BUFS;
                    uint flags = (uint)Marshal.ReadInt32(_hdrPtrs[idx], flagOff);
                    if ((flags & WHDR_DONE) != 0)
                    {
                        Marshal.Copy(samples, 0, _dataPtrs[idx], n);
                        Marshal.WriteInt32(_hdrPtrs[idx], lenOff, n * 2);
                        waveOutWrite(_hWave, _hdrPtrs[idx], hdrSize);
                        _nextIdx = (idx + 1) % NUM_BUFS;
                        return;
                    }
                }
            }
        }

        public static void PlayToneAsync(double freqHz, int durationMs, double volume)
        {
            System.Threading.ThreadPool.QueueUserWorkItem(delegate
            {
                try
                {
                    int sr = 22050;
                    int count = Math.Max(128, sr * durationMs / 1000);
                    short[] pcm = new short[count];
                    double step = 2.0 * Math.PI * freqHz / sr;
                    for (int i = 0; i < count; i++)
                    {
                        double env = 1.0;
                        if (i < 120) env = i / 120.0;
                        else if (i > count - 300) env = Math.Max(0.0, (count - i) / 300.0);
                        pcm[i] = (short)(Math.Sin(i * step) * 28000.0 * volume * env);
                    }
                    using (WaveOutEngine w = new WaveOutEngine(sr, count))
                    {
                        if (w.IsOpen)
                        {
                            w.WriteSamples(pcm, count);
                            System.Threading.Thread.Sleep(durationMs + 40);
                        }
                    }
                }
                catch { }
            });
        }

        public void Dispose()
        {
            lock (_lock)
            {
                if (!_ok && _hWave == IntPtr.Zero) return;
                _ok = false;
                try
                {
                    if (_hWave != IntPtr.Zero)
                    {
                        waveOutReset(_hWave);
                        int hdrSize = Marshal.SizeOf(typeof(WAVEHDR));
                        for (int i = 0; i < NUM_BUFS; i++)
                        {
                            if (_hdrPtrs[i] != IntPtr.Zero)
                            {
                                waveOutUnprepareHeader(_hWave, _hdrPtrs[i], hdrSize);
                                Marshal.FreeHGlobal(_hdrPtrs[i]);
                                _hdrPtrs[i] = IntPtr.Zero;
                            }
                            if (_dataPtrs[i] != IntPtr.Zero)
                            {
                                Marshal.FreeHGlobal(_dataPtrs[i]);
                                _dataPtrs[i] = IntPtr.Zero;
                            }
                        }
                        waveOutClose(_hWave);
                        _hWave = IntPtr.Zero;
                    }
                }
                catch { }
            }
        }
    }

    /// <summary>
    /// Native USB Gamepad reader via winmm.dll joyGetPosEx (works with Xbox / DirectInput / USB pads on Windows RT 8.1).
    /// </summary>
    public static class UsbGamepad
    {
        [StructLayout(LayoutKind.Sequential)]
        private struct JOYINFOEX
        {
            public int dwSize;
            public int dwFlags;
            public int dwXpos;
            public int dwYpos;
            public int dwZpos;
            public int dwRpos;
            public int dwUpos;
            public int dwVpos;
            public int dwButtons;
            public int dwButtonNumber;
            public int dwPOV;
            public int dwReserved1;
            public int dwReserved2;
        }

        [DllImport("winmm.dll")]
        private static extern int joyGetPosEx(int uJoyID, ref JOYINFOEX pji);

        public const int BTN_A = 0x01;
        public const int BTN_B = 0x02;
        public const int BTN_SELECT = 0x04;
        public const int BTN_START = 0x08;
        public const int BTN_UP = 0x10;
        public const int BTN_DOWN = 0x20;
        public const int BTN_LEFT = 0x40;
        public const int BTN_RIGHT = 0x80;

        // Extended shortcut bits returned by InputMapper.PollGamepad
        public const int ACT_FASTFWD = 0x100;
        public const int ACT_REWIND = 0x200;
        public const int ACT_SAVE = 0x400;
        public const int ACT_LOAD = 0x800;
        public const int ACT_FULLSCREEN = 0x1000;

        public static bool PollRaw(int joyId, out int buttons, out int pov, out int xpos, out int ypos)
        {
            buttons = 0; pov = 65535; xpos = 32768; ypos = 32768;
            try
            {
                JOYINFOEX ji = new JOYINFOEX();
                ji.dwSize = Marshal.SizeOf(typeof(JOYINFOEX));
                ji.dwFlags = 0xFF; // JOY_RETURNALL
                if (joyGetPosEx(joyId, ref ji) != 0) return false;
                buttons = ji.dwButtons;
                pov = ji.dwPOV;
                xpos = ji.dwXpos;
                ypos = ji.dwYpos;
                return true;
            }
            catch { return false; }
        }

        public static int Poll(int joyId, out bool connected)
        {
            int shortcuts;
            return InputMapper.PollGamepad(joyId, out connected, out shortcuts);
        }
    }

    /// <summary>
    /// Persistent Keyboard & USB Gamepad Key-Mapping engine (saved in Surface2Hub.cfg).
    /// Supports binding any Keyboard Key or USB Gamepad Button/POV/Axis to all console buttons & hotkeys!
    /// </summary>
    public static class InputMapper
    {
        public static readonly string[] ActionIds = {
            "UP", "DOWN", "LEFT", "RIGHT", "A", "B", "C", "START", "FASTFWD", "REWIND", "SAVE", "LOAD", "FULLSCREEN"
        };
        public static readonly string[] ActionLabels = {
            "D-Pad UP", "D-Pad DOWN", "D-Pad LEFT", "D-Pad RIGHT",
            "Button A (Jump/Fire)", "Button B (Action)", "Button C / SELECT", "START / Pause",
            "Speed Toggle (1x-2x)", "Rewind (Hold)", "Quick Save State", "Quick Load State", "Toggle Fullscreen"
        };
        public static readonly int[] ActionMasks = {
            UsbGamepad.BTN_UP, UsbGamepad.BTN_DOWN, UsbGamepad.BTN_LEFT, UsbGamepad.BTN_RIGHT,
            UsbGamepad.BTN_A, UsbGamepad.BTN_B, UsbGamepad.BTN_SELECT, UsbGamepad.BTN_START,
            UsbGamepad.ACT_FASTFWD, UsbGamepad.ACT_REWIND, UsbGamepad.ACT_SAVE, UsbGamepad.ACT_LOAD, UsbGamepad.ACT_FULLSCREEN
        };

        // Default Keyboard bindings
        private static readonly Keys[] DefaultKeys = {
            Keys.Up, Keys.Down, Keys.Left, Keys.Right,
            Keys.Z, Keys.X, Keys.C, Keys.Enter,
            Keys.Tab, Keys.Back, Keys.F5, Keys.F8, Keys.F11
        };

        // Default USB Gamepad bindings:
        //   "POV_U/D/L/R", "BTN_0".."BTN_15" (bit index), or "NONE"
        private static readonly string[] DefaultPads = {
            "POV_U", "POV_D", "POV_L", "POV_R",
            "BTN_0", "BTN_1", "BTN_2", "BTN_7",
            "BTN_5", "BTN_4", "NONE", "NONE", "BTN_6"
        };

        private static readonly Keys[] _keys = new Keys[13];
        private static readonly string[] _pads = new string[13];

        static InputMapper()
        {
            Load();
        }

        public static void Load()
        {
            for (int i = 0; i < ActionIds.Length; i++)
            {
                string ks = AppConfig.Get("map_key_" + ActionIds[i], "");
                Keys parsed;
                if (!string.IsNullOrEmpty(ks) && Enum.TryParse(ks, true, out parsed)) _keys[i] = parsed;
                else _keys[i] = DefaultKeys[i];

                string ps = AppConfig.Get("map_pad_" + ActionIds[i], "");
                _pads[i] = !string.IsNullOrEmpty(ps) ? ps : DefaultPads[i];
            }
        }

        public static void ResetDefaults()
        {
            for (int i = 0; i < ActionIds.Length; i++)
            {
                _keys[i] = DefaultKeys[i];
                _pads[i] = DefaultPads[i];
                AppConfig.Set("map_key_" + ActionIds[i], _keys[i].ToString());
                AppConfig.Set("map_pad_" + ActionIds[i], _pads[i]);
            }
        }

        public static Keys GetKey(int idx) { return _keys[idx]; }
        public static string GetPad(int idx) { return _pads[idx]; }

        public static void SetKey(int idx, Keys k)
        {
            _keys[idx] = k;
            AppConfig.Set("map_key_" + ActionIds[idx], k.ToString());
        }

        public static void SetPad(int idx, string code)
        {
            _pads[idx] = string.IsNullOrEmpty(code) ? "NONE" : code;
            AppConfig.Set("map_pad_" + ActionIds[idx], _pads[idx]);
        }

        public static string FormatPadCode(string code)
        {
            if (string.IsNullOrEmpty(code) || code == "NONE") return "Unbound";
            if (code == "POV_U") return "D-Pad/Stick Up";
            if (code == "POV_D") return "D-Pad/Stick Down";
            if (code == "POV_L") return "D-Pad/Stick Left";
            if (code == "POV_R") return "D-Pad/Stick Right";
            if (code.StartsWith("BTN_"))
            {
                int n;
                if (int.TryParse(code.Substring(4), out n)) return "Pad Button " + (n + 1);
            }
            return code;
        }

        public static string CaptureGamepadPress(int joyId)
        {
            int btns, pov, x, y;
            if (!UsbGamepad.PollRaw(joyId, out btns, out pov, out x, out y)) return null;
            for (int b = 0; b < 16; b++)
                if ((btns & (1 << b)) != 0) return "BTN_" + b;
            if (pov != 65535 && pov >= 0 && pov <= 36000)
            {
                if (pov >= 31500 || pov <= 4500) return "POV_U";
                if (pov >= 4500 && pov <= 13500) return "POV_R";
                if (pov >= 13500 && pov <= 22500) return "POV_D";
                if (pov >= 22500 && pov <= 31500) return "POV_L";
            }
            if (y < 16000) return "POV_U";
            if (y > 49000) return "POV_D";
            if (x < 16000) return "POV_L";
            if (x > 49000) return "POV_R";
            return null;
        }

        public static int MapKeyboardKey(Keys k)
        {
            int mask = 0;
            for (int i = 0; i < ActionIds.Length; i++)
                if (_keys[i] == k) mask |= ActionMasks[i];

            // Convenient secondary WASD / Space / Shift aliases when not conflicting
            if (mask == 0)
            {
                if (k == Keys.W) mask |= UsbGamepad.BTN_UP;
                else if (k == Keys.S) mask |= UsbGamepad.BTN_DOWN;
                else if (k == Keys.A) mask |= UsbGamepad.BTN_LEFT;
                else if (k == Keys.D) mask |= UsbGamepad.BTN_RIGHT;
                else if (k == Keys.Space || k == Keys.J) mask |= UsbGamepad.BTN_A;
                else if (k == Keys.K) mask |= UsbGamepad.BTN_B;
                else if (k == Keys.L || k == Keys.ShiftKey || k == Keys.RShiftKey || k == Keys.LShiftKey) mask |= UsbGamepad.BTN_SELECT;
            }
            return mask;
        }

        private static bool IsPadCodeActive(string code, int btns, int pov, int x, int y)
        {
            if (string.IsNullOrEmpty(code) || code == "NONE") return false;
            if (code == "POV_U") return y < 18000 || (pov != 65535 && (pov >= 31500 || pov <= 4500));
            if (code == "POV_D") return y > 47000 || (pov != 65535 && pov >= 13500 && pov <= 22500);
            if (code == "POV_L") return x < 18000 || (pov != 65535 && pov >= 22500 && pov <= 31500);
            if (code == "POV_R") return x > 47000 || (pov != 65535 && pov >= 4500 && pov <= 13500);
            if (code.StartsWith("BTN_"))
            {
                int b;
                if (int.TryParse(code.Substring(4), out b) && b >= 0 && b < 32)
                    return (btns & (1 << b)) != 0;
            }
            return false;
        }

        public static int PollGamepad(int joyId, out bool connected, out int shortcuts)
        {
            shortcuts = 0;
            int btns, pov, x, y;
            connected = UsbGamepad.PollRaw(joyId, out btns, out pov, out x, out y);
            if (!connected) return 0;

            int mask = 0;
            for (int i = 0; i < ActionIds.Length; i++)
            {
                if (IsPadCodeActive(_pads[i], btns, pov, x, y))
                {
                    if (ActionMasks[i] < 0x100) mask |= ActionMasks[i];
                    else shortcuts |= ActionMasks[i];
                }
            }
            // Also support standard XInput/DirectInput Start (BTN_9) & Select (BTN_8) as fallback
            if ((btns & (1 << 9)) != 0) mask |= UsbGamepad.BTN_START;
            if ((btns & (1 << 8)) != 0) mask |= UsbGamepad.BTN_SELECT;
            return mask;
        }
    }

    /// <summary>
    /// High-resolution 1ms Windows multimedia timer & RAM/Screen-Off utilities for Surface 2 ARM32.
    /// </summary>
    public static class SystemBooster
    {
        [DllImport("winmm.dll")]
        private static extern uint timeBeginPeriod(uint uPeriod);
        [DllImport("winmm.dll")]
        private static extern uint timeEndPeriod(uint uPeriod);
        [DllImport("psapi.dll")]
        private static extern bool EmptyWorkingSet(IntPtr hProcess);
        [DllImport("user32.dll")]
        private static extern IntPtr SendMessage(IntPtr hWnd, int Msg, IntPtr wParam, IntPtr lParam);

        private static bool _hiRes = false;

        public static void SetHighResTimer(bool enable)
        {
            try
            {
                if (enable && !_hiRes) { timeBeginPeriod(1); _hiRes = true; }
                else if (!enable && _hiRes) { timeEndPeriod(1); _hiRes = false; }
            }
            catch { }
        }

        public static long BoostMemory()
        {
            long before = GC.GetTotalMemory(false);
            try
            {
                GC.Collect();
                GC.WaitForPendingFinalizers();
                GC.Collect();
                EmptyWorkingSet(System.Diagnostics.Process.GetCurrentProcess().Handle);
            }
            catch { }
            return Math.Max(0, before - GC.GetTotalMemory(false));
        }

        public static void TurnOffDisplay(IntPtr hwnd)
        {
            try { SendMessage(hwnd == IntPtr.Zero ? (IntPtr)0xFFFF : hwnd, 0x0112, (IntPtr)0xF170, (IntPtr)2); }
            catch { }
        }
    }

    public static class AppPaths
    {
        private static string _writableRoot;
        public static string BaseDir
        {
            get
            {
                if (_writableRoot != null) return _writableRoot;
                string exeDir = "";
                try { exeDir = System.IO.Path.GetDirectoryName(typeof(AppPaths).Assembly.Location); } catch { }
                if (string.IsNullOrEmpty(exeDir)) exeDir = AppDomain.CurrentDomain.BaseDirectory;
                try
                {
                    string probe = System.IO.Path.Combine(exeDir, "ROMS");
                    if (!System.IO.Directory.Exists(probe)) System.IO.Directory.CreateDirectory(probe);
                    _writableRoot = exeDir;
                    return _writableRoot;
                }
                catch
                {
                    string docs = System.IO.Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.MyDocuments), "Surface2Hub");
                    try { System.IO.Directory.CreateDirectory(docs); } catch { }
                    _writableRoot = docs;
                    return _writableRoot;
                }
            }
        }
        public static string RomsDir
        {
            get
            {
                string d = System.IO.Path.Combine(BaseDir, "ROMS");
                try { if (!System.IO.Directory.Exists(d)) System.IO.Directory.CreateDirectory(d); } catch { }
                return d;
            }
        }
        public static string SavesDir
        {
            get
            {
                string d = System.IO.Path.Combine(RomsDir, "SAVES");
                try { if (!System.IO.Directory.Exists(d)) System.IO.Directory.CreateDirectory(d); } catch { }
                return d;
            }
        }
        public static string NotesDir
        {
            get
            {
                string d = System.IO.Path.Combine(BaseDir, "NOTES");
                try { if (!System.IO.Directory.Exists(d)) System.IO.Directory.CreateDirectory(d); } catch { }
                return d;
            }
        }
        public static string ConfigFile { get { return System.IO.Path.Combine(BaseDir, "Surface2Hub.cfg"); } }
    }

    public static class AppConfig
    {
        private static readonly Dictionary<string, string> _kv = new Dictionary<string, string>(StringComparer.OrdinalIgnoreCase);

        static AppConfig()
        {
            Load();
        }

        public static void Load()
        {
            try
            {
                if (!System.IO.File.Exists(AppPaths.ConfigFile)) return;
                foreach (string raw in System.IO.File.ReadAllLines(AppPaths.ConfigFile))
                {
                    string line = raw.Trim();
                    if (line.Length == 0 || line.StartsWith("#")) continue;
                    int eq = line.IndexOf('=');
                    if (eq > 0)
                        _kv[line.Substring(0, eq).Trim()] = line.Substring(eq + 1).Trim();
                }
            }
            catch { }
        }

        public static string Get(string key, string defVal)
        {
            string v;
            return _kv.TryGetValue(key, out v) ? v : defVal;
        }

        public static void Set(string key, string val)
        {
            _kv[key] = val ?? "";
            Save();
        }

        public static void Save()
        {
            try
            {
                List<string> lines = new List<string>();
                lines.Add("# Surface2Hub Configuration");
                foreach (KeyValuePair<string, string> p in _kv)
                    lines.Add(p.Key + "=" + p.Value);
                System.IO.File.WriteAllLines(AppPaths.ConfigFile, lines.ToArray());
            }
            catch { }
        }
    }
}
