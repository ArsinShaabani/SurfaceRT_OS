using System;
using System.Collections.Generic;
using System.Drawing;
using System.Drawing.Drawing2D;
using System.Drawing.Imaging;
using System.IO;
using System.Runtime.InteropServices;
using System.Windows.Forms;

namespace Surface2Hub
{
    public class RetroConsoleModule : HubModule
    {
        public override string ModuleId { get { return "retro"; } }
        public override string ModuleTitle { get { return "Retro Console"; } }
        public override string ModuleIcon { get { return "G"; } }
        public override string ModuleDescription { get { return "NES, Game Boy, CHIP-8 & 3D FPS + Portrait Touch Gamepad"; } }
        public override Color ModuleAccent { get { return Theme.Pink; } }

        private ListBox _romList;
        private Panel _leftPanel;
        private DoubleBufferedPanel _viewport;
        private Panel _padPanel;
        private Label _statusLbl;
        private Button _modeBtn;
        private Button _speedBtn;
        private Button _muteBtn;
        private Button _fsBtn;

        private IRetroCore _core;
        private string _currentRomName = "";
        private Bitmap _bmp;
        private System.Windows.Forms.Timer _frameTimer;
        private WaveOutEngine _audio;
        private readonly short[] _audioBuf = new short[735]; // ~33ms @ 22050 Hz (22050/60 = 368)
        private int _keyMask = 0;
        private int _touchMask = 0;
        private bool _portraitGamepad = true;
        private bool _fast2x = false;
        private bool _muted = false;
        private bool _paused = false;
        private bool _fullscreen = false;
        private Action<bool> _toggleFullscreen;

        private class PadButtonInfo
        {
            public Rectangle Rect;
            public int Mask;
            public string Label;
            public Color Color;
            public bool Round;
        }
        private readonly List<PadButtonInfo> _padButtons = new List<PadButtonInfo>();

        public RetroConsoleModule(Action<bool> toggleFullscreen)
        {
            _toggleFullscreen = toggleFullscreen;
            DemoRomFactory.EnsureDemoRoms();

            // Top toolbar
            FlowLayoutPanel top = new FlowLayoutPanel();
            top.Dock = DockStyle.Top;
            top.Height = 46;
            top.BackColor = Theme.Panel;
            top.Padding = new Padding(6);

            Button openBtn = Theme.MakePrimaryButton("Open ROM...", Theme.Accent, 108, 32);
            openBtn.Click += delegate { BrowseRom(); };

            Button fpsBtn = Theme.MakePrimaryButton("Play 3D FPS", Theme.Accent2, 102, 32);
            fpsBtn.Click += delegate { StartCore(new Raycaster3DCore(), null, "Built-in 3D FPS"); };

            Button refBtn = Theme.MakeButton("Refresh ROMS", Theme.Green, 114, 32);
            refBtn.Click += delegate { RefreshRomList(); };

            _modeBtn = Theme.MakeButton("Gamepad: ON", Theme.Pink, 118, 32);
            _modeBtn.Click += delegate
            {
                _portraitGamepad = !_portraitGamepad;
                _padPanel.Visible = _portraitGamepad;
                _modeBtn.Text = _portraitGamepad ? "Gamepad: ON" : "Gamepad: OFF";
            };

            Button saveBtn = Theme.MakeButton("Save State", Theme.Green, 94, 32);
            saveBtn.Click += delegate { DoSaveState(); };

            Button loadBtn = Theme.MakeButton("Load State", Theme.Amber, 94, 32);
            loadBtn.Click += delegate { DoLoadState(); };

            _speedBtn = Theme.MakeButton("1x Speed", Theme.Accent, 86, 32);
            _speedBtn.Click += delegate
            {
                _fast2x = !_fast2x;
                _speedBtn.Text = _fast2x ? "2x FAST" : "1x Speed";
            };

            _muteBtn = Theme.MakeButton("Audio: ON", Theme.Green, 90, 32);
            _muteBtn.Click += delegate
            {
                _muted = !_muted;
                _muteBtn.Text = _muted ? "Audio: OFF" : "Audio: ON";
            };

            Button palBtn = Theme.MakeButton("GB Palette", Theme.Muted, 92, 32);
            palBtn.Click += delegate
            {
                GameBoyCore gb = _core as GameBoyCore;
                if (gb != null) gb.PaletteIndex = (gb.PaletteIndex + 1) % 3;
            };

            _fsBtn = Theme.MakeButton("Fullscreen", Theme.Accent, 96, 32);
            _fsBtn.Click += delegate
            {
                _fullscreen = !_fullscreen;
                _leftPanel.Visible = !_fullscreen;
                _fsBtn.Text = _fullscreen ? "Exit FS" : "Fullscreen";
                if (_toggleFullscreen != null) _toggleFullscreen(_fullscreen);
            };

            top.Controls.AddRange(new Control[] { openBtn, fpsBtn, refBtn, _modeBtn, saveBtn, loadBtn, _speedBtn, _muteBtn, palBtn, _fsBtn });

            // Left ROM library panel
            _leftPanel = new Panel();
            _leftPanel.Dock = DockStyle.Left;
            _leftPanel.Width = 230;
            _leftPanel.BackColor = Theme.Panel;
            _leftPanel.Padding = new Padding(8);

            Label libTitle = Theme.MakeLabel("ROMS\\ Library", Theme.SubFont, Theme.Text);
            libTitle.Dock = DockStyle.Top;
            libTitle.Height = 28;

            _romList = new ListBox();
            _romList.Dock = DockStyle.Fill;
            _romList.BackColor = Theme.Bg;
            _romList.ForeColor = Theme.Text;
            _romList.BorderStyle = BorderStyle.FixedSingle;
            _romList.Font = Theme.BodyFont;
            _romList.DoubleClick += delegate { LoadSelectedRom(); };

            Button playSelBtn = Theme.MakePrimaryButton("Play Selected", Theme.Green, 210, 36);
            playSelBtn.Dock = DockStyle.Bottom;
            playSelBtn.Click += delegate { LoadSelectedRom(); };

            _leftPanel.Controls.Add(_romList);
            _leftPanel.Controls.Add(playSelBtn);
            _leftPanel.Controls.Add(libTitle);

            // Right game container: Screen on top + Touch Gamepad on bottom (works great in Portrait & Landscape!)
            Panel rightContainer = new Panel();
            rightContainer.Dock = DockStyle.Fill;
            rightContainer.BackColor = Color.Black;

            _statusLbl = new Label();
            _statusLbl.Dock = DockStyle.Top;
            _statusLbl.Height = 24;
            _statusLbl.BackColor = Color.FromArgb(18, 22, 32);
            _statusLbl.ForeColor = Theme.Muted;
            _statusLbl.Font = Theme.MonoFont;
            _statusLbl.TextAlign = ContentAlignment.MiddleLeft;
            _statusLbl.Text = "  Keys: Arrows=D-Pad | Z=A | X=B | Enter=Start | Shift=Select | USB Gamepad Auto";

            _padPanel = new DoubleBufferedPanel();
            _padPanel.Dock = DockStyle.Bottom;
            _padPanel.Height = 215;
            _padPanel.BackColor = Color.FromArgb(20, 24, 36);
            _padPanel.Resize += delegate { LayoutGamepad(); _padPanel.Invalidate(); };
            _padPanel.Paint += PaintGamepad;
            _padPanel.MouseDown += PadMouseUpdate;
            _padPanel.MouseMove += PadMouseUpdate;
            _padPanel.MouseUp += delegate { _touchMask = 0; _padPanel.Invalidate(); };

            _viewport = new DoubleBufferedPanel();
            _viewport.Dock = DockStyle.Fill;
            _viewport.BackColor = Color.Black;
            _viewport.Paint += PaintViewport;

            rightContainer.Controls.Add(_viewport);
            rightContainer.Controls.Add(_padPanel);
            rightContainer.Controls.Add(_statusLbl);

            this.Controls.Add(rightContainer);
            this.Controls.Add(_leftPanel);
            this.Controls.Add(top);

            _audio = new WaveOutEngine(22050, 368);
            _frameTimer = new System.Windows.Forms.Timer();
            _frameTimer.Interval = 16; // ~60 FPS
            _frameTimer.Tick += OnFrameTick;

            RefreshRomList();
            LayoutGamepad();
        }

        public override void OnActivated()
        {
            RefreshRomList();
            if (_core == null) StartCore(new Raycaster3DCore(), null, "Built-in 3D FPS");
            _paused = false;
            _frameTimer.Start();
        }

        public override void OnDeactivated()
        {
            _paused = true;
            _frameTimer.Stop();
            _keyMask = 0;
            _touchMask = 0;
        }

        public void OpenRomFile(string path)
        {
            if (string.IsNullOrEmpty(path) || !File.Exists(path)) return;
            try
            {
                byte[] data = File.ReadAllBytes(path);
                string ext = Path.GetExtension(path).ToLowerInvariant();
                string name = Path.GetFileName(path);

                if (ext == ".nes" || (data.Length >= 4 && data[0] == 'N' && data[1] == 'E' && data[2] == 'S' && data[3] == 0x1A))
                    StartCore(new NesCore(), data, name);
                else if (ext == ".gb" || ext == ".gbc")
                    StartCore(new GameBoyCore(), data, name);
                else if (ext == ".ch8" || ext == ".c8")
                    StartCore(new Chip8Core(), data, name);
                else if (ext == ".smd" || ext == ".md" || ext == ".gen" || ext == ".rom")
                {
                    // Inspect Sega Genesis header or fall back to NES/GB/CHIP-8 auto-detect
                    if (data.Length >= 0x200 && data[0x100] == 'S' && data[0x101] == 'E' && data[0x102] == 'G' && data[0x103] == 'A')
                    {
                        string title = System.Text.Encoding.ASCII.GetString(data, 0x150, 48).Trim();
                        MessageBox.Show("Sega Genesis / Mega Drive Cartridge Detected:\nTitle: " + title + "\nSize: " + data.Length + " bytes\n\nTip: NES (.nes), Game Boy (.gb/.gbc), and CHIP-8 (.ch8) play natively at 60 FPS!", "Sega ROM Inspector");
                    }
                    else if (data.Length <= 3584)
                        StartCore(new Chip8Core(), data, name);
                    else
                        StartCore(new GameBoyCore(), data, name);
                }
            }
            catch (Exception ex) { MessageBox.Show("Failed to load ROM: " + ex.Message); }
        }

        private void StartCore(IRetroCore core, byte[] data, string name)
        {
            if (data != null && !core.LoadRom(data, name))
            {
                MessageBox.Show("Invalid ROM format for " + core.SystemName);
                return;
            }
            if (data == null) core.Reset();
            _core = core;
            _currentRomName = name;
            if (_bmp != null) _bmp.Dispose();
            _bmp = new Bitmap(core.Width, core.Height, PixelFormat.Format32bppArgb);
            _statusLbl.Text = string.Format("  Playing: {0} [{1} {2}x{3}]  |  Arrows + Z(A) + X(B) + Enter(Start) + USB Pad",
                name, core.SystemName, core.Width, core.Height);
            _frameTimer.Start();
        }

        private void RefreshRomList()
        {
            _romList.Items.Clear();
            _romList.Items.Add("[Built-in] Raycaster 3D FPS");
            try
            {
                foreach (string f in Directory.GetFiles(AppPaths.RomsDir))
                {
                    string ext = Path.GetExtension(f).ToLowerInvariant();
                    if (ext == ".nes" || ext == ".gb" || ext == ".gbc" || ext == ".ch8" || ext == ".c8" || ext == ".rom" || ext == ".md" || ext == ".smd")
                        _romList.Items.Add(Path.GetFileName(f));
                }
            }
            catch { }
        }

        private void LoadSelectedRom()
        {
            if (_romList.SelectedItem == null) return;
            string s = _romList.SelectedItem.ToString();
            if (s.StartsWith("[Built-in]")) { StartCore(new Raycaster3DCore(), null, "Built-in 3D FPS"); return; }
            OpenRomFile(Path.Combine(AppPaths.RomsDir, s));
        }

        private void BrowseRom()
        {
            using (OpenFileDialog ofd = new OpenFileDialog())
            {
                ofd.InitialDirectory = AppPaths.RomsDir;
                ofd.Filter = "Retro ROMs|*.nes;*.gb;*.gbc;*.ch8;*.c8;*.rom;*.md;*.smd|All Files|*.*";
                if (ofd.ShowDialog() == DialogResult.OK)
                    OpenRomFile(ofd.FileName);
            }
        }

        private void DoSaveState()
        {
            if (_core == null) return;
            byte[] st = _core.SaveState();
            if (st == null) { MessageBox.Show("Save states supported for NES & Game Boy."); return; }
            string p = Path.Combine(AppPaths.SavesDir, _currentRomName + ".sav");
            File.WriteAllBytes(p, st);
            _statusLbl.Text = "  Saved state -> " + Path.GetFileName(p);
        }

        private void DoLoadState()
        {
            if (_core == null) return;
            string p = Path.Combine(AppPaths.SavesDir, _currentRomName + ".sav");
            if (!File.Exists(p)) { MessageBox.Show("No saved state found for " + _currentRomName); return; }
            if (_core.LoadState(File.ReadAllBytes(p)))
                _statusLbl.Text = "  Loaded state <- " + Path.GetFileName(p);
        }

        private void OnFrameTick(object sender, EventArgs e)
        {
            if (_paused || _core == null || _bmp == null) return;
            bool padConn;
            int usbMask = UsbGamepad.Poll(0, out padConn);
            int joy = _keyMask | _touchMask | usbMask;

            int steps = _fast2x ? 2 : 1;
            for (int s = 0; s < steps; s++)
            {
                bool wantAudio = !_muted && s == steps - 1 && _audio != null && _audio.IsOpen;
                _core.StepFrame(joy, wantAudio ? _audioBuf : null, wantAudio ? 368 : 0);
                if (wantAudio) _audio.WriteSamples(_audioBuf, 368);
            }

            // Copy uint[] framebuffer to Bitmap fast via LockBits
            BitmapData bd = _bmp.LockBits(new Rectangle(0, 0, _bmp.Width, _bmp.Height), ImageLockMode.WriteOnly, PixelFormat.Format32bppArgb);
            uint[] fb = _core.Framebuffer;
            int[] signed = new int[fb.Length];
            Buffer.BlockCopy(fb, 0, signed, 0, fb.Length * 4);
            Marshal.Copy(signed, 0, bd.Scan0, signed.Length);
            _bmp.UnlockBits(bd);
            _viewport.Invalidate();
        }

        private void PaintViewport(object sender, PaintEventArgs e)
        {
            if (_bmp == null) return;
            e.Graphics.InterpolationMode = InterpolationMode.NearestNeighbor;
            e.Graphics.PixelOffsetMode = PixelOffsetMode.Half;
            float aspect = (float)_bmp.Width / _bmp.Height;
            int vw = _viewport.Width, vh = _viewport.Height;
            int dw = vw, dh = (int)(vw / aspect);
            if (dh > vh) { dh = vh; dw = (int)(vh * aspect); }
            int dx = (vw - dw) / 2, dy = (vh - dh) / 2;
            e.Graphics.DrawImage(_bmp, new Rectangle(dx, dy, Math.Max(1, dw), Math.Max(1, dh)));
        }

        private void LayoutGamepad()
        {
            _padButtons.Clear();
            int w = _padPanel.Width, h = _padPanel.Height;
            int dpadCx = 115, dpadCy = h / 2;
            int sz = 54;
            _padButtons.Add(new PadButtonInfo { Rect = new Rectangle(dpadCx - sz / 2, dpadCy - sz - 22, sz, sz), Mask = UsbGamepad.BTN_UP, Label = "UP", Color = Theme.Accent });
            _padButtons.Add(new PadButtonInfo { Rect = new Rectangle(dpadCx - sz / 2, dpadCy + 22, sz, sz), Mask = UsbGamepad.BTN_DOWN, Label = "DN", Color = Theme.Accent });
            _padButtons.Add(new PadButtonInfo { Rect = new Rectangle(dpadCx - sz - 22, dpadCy - sz / 2, sz, sz), Mask = UsbGamepad.BTN_LEFT, Label = "LT", Color = Theme.Accent });
            _padButtons.Add(new PadButtonInfo { Rect = new Rectangle(dpadCx + 22, dpadCy - sz / 2, sz, sz), Mask = UsbGamepad.BTN_RIGHT, Label = "RT", Color = Theme.Accent });

            int midX = w / 2;
            _padButtons.Add(new PadButtonInfo { Rect = new Rectangle(midX - 90, h - 56, 80, 34), Mask = UsbGamepad.BTN_SELECT, Label = "SELECT", Color = Theme.Muted });
            _padButtons.Add(new PadButtonInfo { Rect = new Rectangle(midX + 10, h - 56, 80, 34), Mask = UsbGamepad.BTN_START, Label = "START", Color = Theme.Green });

            int abCx = Math.Max(midX + 130, w - 135);
            _padButtons.Add(new PadButtonInfo { Rect = new Rectangle(abCx - 66, dpadCy - 6, 70, 70), Mask = UsbGamepad.BTN_B, Label = "B", Color = Theme.Amber, Round = true });
            _padButtons.Add(new PadButtonInfo { Rect = new Rectangle(abCx + 22, dpadCy - 52, 70, 70), Mask = UsbGamepad.BTN_A, Label = "A", Color = Theme.Pink, Round = true });
        }

        private void PaintGamepad(object sender, PaintEventArgs e)
        {
            Graphics g = e.Graphics;
            g.SmoothingMode = SmoothingMode.AntiAlias;
            foreach (PadButtonInfo b in _padButtons)
            {
                bool active = (_touchMask & b.Mask) != 0 || (_keyMask & b.Mask) != 0;
                Color fill = active ? b.Color : Color.FromArgb(40, b.Color.R, b.Color.G, b.Color.B);
                using (Brush br = new SolidBrush(fill))
                using (Pen pen = new Pen(b.Color, 2f))
                using (StringFormat sf = new StringFormat { Alignment = StringAlignment.Center, LineAlignment = StringAlignment.Center })
                {
                    if (b.Round) { g.FillEllipse(br, b.Rect); g.DrawEllipse(pen, b.Rect); }
                    else { g.FillRectangle(br, b.Rect); g.DrawRectangle(pen, b.Rect); }
                    g.DrawString(b.Label, Theme.SubFont, Brushes.White, b.Rect, sf);
                }
            }
        }

        private void PadMouseUpdate(object sender, MouseEventArgs e)
        {
            if (e.Button != MouseButtons.Left) return;
            int m = 0;
            foreach (PadButtonInfo b in _padButtons)
                if (b.Rect.Contains(e.Location)) m |= b.Mask;
            if (m != _touchMask) { _touchMask = m; _padPanel.Invalidate(); }
        }

        private int MapKey(Keys k)
        {
            switch (k)
            {
                case Keys.Up: case Keys.W: return UsbGamepad.BTN_UP;
                case Keys.Down: case Keys.S: return UsbGamepad.BTN_DOWN;
                case Keys.Left: case Keys.A: return UsbGamepad.BTN_LEFT;
                case Keys.Right: case Keys.D: return UsbGamepad.BTN_RIGHT;
                case Keys.Z: case Keys.J: case Keys.Space: return UsbGamepad.BTN_A;
                case Keys.X: case Keys.K: return UsbGamepad.BTN_B;
                case Keys.Enter: return UsbGamepad.BTN_START;
                case Keys.ShiftKey: case Keys.RShiftKey: case Keys.LShiftKey: return UsbGamepad.BTN_SELECT;
                default: return 0;
            }
        }

        public override bool HandleKeyDown(Keys key)
        {
            int m = MapKey(key);
            if (m != 0) { _keyMask |= m; _padPanel.Invalidate(); return true; }
            return false;
        }

        public override bool HandleKeyUp(Keys key)
        {
            int m = MapKey(key);
            if (m != 0) { _keyMask &= ~m; _padPanel.Invalidate(); return true; }
            return false;
        }

        protected override void Dispose(bool disposing)
        {
            if (disposing)
            {
                if (_frameTimer != null) _frameTimer.Dispose();
                if (_audio != null) _audio.Dispose();
                if (_bmp != null) _bmp.Dispose();
            }
            base.Dispose(disposing);
        }
    }
}
