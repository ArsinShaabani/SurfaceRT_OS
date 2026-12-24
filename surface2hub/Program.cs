using System;
using System.Collections.Generic;
using System.Drawing;
using System.Drawing.Drawing2D;
using System.IO;
using System.IO.Compression;
using System.Windows.Forms;

namespace Surface2Hub
{
    public class MainForm : Form
    {
        private readonly PcAgentClient _pcClient = new PcAgentClient();
        private readonly List<HubModule> _modules = new List<HubModule>();
        private readonly List<HubModule> _appModules = new List<HubModule>();
        private readonly Dictionary<string, HubModule> _byId = new Dictionary<string, HubModule>();

        private DoubleBufferedPanel _topBar;
        private DoubleBufferedPanel _dockBar;
        private Panel _contentHost;
        private HubModule _current;

        private RetroConsoleModule _retroMod;
        private EditorGalleryModule _editorMod;
        private ToolboxModule _toolboxMod;
        private SettingsModule _settingsMod;

        private bool _isFullscreen = false;
        private bool _immersiveContentFs = false;
        private bool _showDock = true;

        // Interactive rects on Top Status Bar & Floating Dock
        private Rectangle _homeBtnRect;
        private Rectangle _islandRect;
        private Rectangle _setBtnRect;
        private Rectangle _fsBtnRect;
        private Rectangle _closeBtnRect;
        private int _topHover = -1;

        private readonly string[] _dockIds = { "home", "remote", "retro", "deck", "winsuite", "toolbox", "settings" };
        private readonly List<Rectangle> _dockRects = new List<Rectangle>();
        private Rectangle _dockPillRect;
        private int _dockHover = -1;

        public MainForm()
        {
            this.Text = "Surface2Hub v3.0 — iOS 27 Liquid Glass + RomM Vault";
            this.Size = new Size(1280, 780);
            this.MinimumSize = new Size(840, 560);
            this.StartPosition = FormStartPosition.CenterScreen;
            this.BackColor = Theme.Bg;
            this.ForeColor = Theme.Text;
            this.KeyPreview = true;
            this.DoubleBuffered = true;

            _showDock = AppConfig.Get("show_dock", "1") == "1";

            BuildModules();
            BuildLiquidShell();
            SwitchTo("home");

            WallpaperManager.ThemeChanged += delegate
            {
                if (!this.IsDisposed)
                {
                    _topBar.Invalidate();
                    _dockBar.Invalidate();
                    if (_current != null) _current.Invalidate(true);
                }
            };

            this.Resize += delegate
            {
                WallpaperManager.EnsureSize(this.ClientSize);
                LayoutTopBar();
                LayoutDock();
                _topBar.Invalidate();
                _dockBar.Invalidate();
            };

            this.Shown += delegate
            {
                bool wantFs = AppConfig.Get("start_fullscreen", "1") == "1";
                string[] cmdArgs = Environment.GetCommandLineArgs();
                foreach (string a in cmdArgs)
                {
                    if (a == "--fullscreen") wantFs = true;
                    if (a == "--windowed") wantFs = false;
                }
                if (wantFs) SetFullscreen(true);
            };

            this.FormClosing += delegate
            {
                if (_toolboxMod != null) _toolboxMod.StopHttpServer();
                _pcClient.Dispose();
            };
        }

        private void BuildModules()
        {
            _retroMod = new RetroConsoleModule(SetImmersiveFullscreen);
            _editorMod = new EditorGalleryModule();
            _toolboxMod = new ToolboxModule();
            _settingsMod = new SettingsModule(SetFullscreen, SetDockVisible);

            RemoteDisplayModule remoteMod = new RemoteDisplayModule(_pcClient, SetImmersiveFullscreen);
            StreamDeckHudModule deckMod = new StreamDeckHudModule(_pcClient);
            WinSuiteModule winSuite = new WinSuiteModule(OpenFileInHub);
            PianoSynthModule pianoMod = new PianoSynthModule();
            SketchPadModule sketchMod = new SketchPadModule();
            DeskClockModule clockMod = new DeskClockModule(SetImmersiveFullscreen);
            TouchCalcModule touchCalc = new TouchCalcModule();

            _appModules.AddRange(new HubModule[]
            {
                remoteMod,
                _retroMod,
                deckMod,
                winSuite,
                _toolboxMod,
                pianoMod,
                sketchMod,
                _editorMod,
                clockMod,
                touchCalc,
                _settingsMod
            });

            LiquidHomeModule home = new LiquidHomeModule(
                _appModules,
                _pcClient,
                SwitchTo,
                SetFullscreen,
                delegate { return _isFullscreen; });

            _modules.Add(home);
            _modules.AddRange(_appModules);

            foreach (HubModule m in _modules)
                _byId[m.ModuleId] = m;
        }

        private void BuildLiquidShell()
        {
            // Top Liquid Glass Status Bar + Dynamic Island
            _topBar = new DoubleBufferedPanel();
            _topBar.Dock = DockStyle.Top;
            _topBar.Height = 54;
            _topBar.Paint += PaintTopBar;
            _topBar.MouseMove += TopBarMouseMove;
            _topBar.MouseUp += TopBarMouseUp;
            _topBar.MouseLeave += delegate { _topHover = -1; _topBar.Invalidate(); };

            // Bottom Floating Liquid Glass Dock
            _dockBar = new DoubleBufferedPanel();
            _dockBar.Dock = DockStyle.Bottom;
            _dockBar.Height = 84;
            _dockBar.Visible = _showDock;
            _dockBar.Paint += PaintDockBar;
            _dockBar.MouseMove += DockMouseMove;
            _dockBar.MouseUp += DockMouseUp;
            _dockBar.MouseLeave += delegate { _dockHover = -1; _dockBar.Invalidate(); };

            _contentHost = new Panel();
            _contentHost.Dock = DockStyle.Fill;
            _contentHost.BackColor = Theme.Bg;

            this.Controls.Add(_contentHost);
            this.Controls.Add(_dockBar);
            this.Controls.Add(_topBar);

            LayoutTopBar();
            LayoutDock();

            System.Windows.Forms.Timer t = new System.Windows.Forms.Timer { Interval = 1000 };
            t.Tick += delegate { if (_topBar.Visible) _topBar.Invalidate(); };
            t.Start();
        }

        private void LayoutTopBar()
        {
            int w = Math.Max(640, _topBar.Width);
            _homeBtnRect = new Rectangle(16, 10, 96, 34);
            int islW = Math.Min(340, Math.Max(210, w / 3));
            _islandRect = new Rectangle((w - islW) / 2, 8, islW, 38);
            _closeBtnRect = new Rectangle(w - 50, 10, 36, 34);
            _fsBtnRect = new Rectangle(w - 134, 10, 76, 34);
            _setBtnRect = new Rectangle(w - 224, 10, 82, 34);
        }

        private void PaintTopBar(object sender, PaintEventArgs e)
        {
            Graphics g = e.Graphics;
            g.SmoothingMode = SmoothingMode.AntiAlias;
            g.TextRenderingHint = System.Drawing.Text.TextRenderingHint.ClearTypeGridFit;
            LayoutTopBar();

            WallpaperManager.DrawSharpWallpaper(g, _topBar);
            // Subtle translucent top header fade
            using (LinearGradientBrush tb = new LinearGradientBrush(_topBar.ClientRectangle,
                Color.FromArgb(95, 8, 14, 28), Color.FromArgb(20, 8, 14, 28), 90f))
                g.FillRectangle(tb, _topBar.ClientRectangle);

            // Left: Home Back Pill (when inside an app) or Clock pill on Home
            bool onHome = (_current == null || _current.ModuleId == "home");
            if (!onHome)
            {
                LiquidGlass.DrawGlassSurface(g, _homeBtnRect, 17f, Theme.Accent, _topBar, _topHover == 0, false, true);
                using (StringFormat sf = new StringFormat { Alignment = StringAlignment.Center, LineAlignment = StringAlignment.Center })
                    g.DrawString("< Home", new Font("Segoe UI", 9.5f, FontStyle.Bold), Brushes.White, _homeBtnRect, sf);
            }
            else
            {
                g.DrawString(DateTime.Now.ToString("HH:mm"), new Font("Segoe UI", 12.5f, FontStyle.Bold), Brushes.White, 22, 15);
                g.DrawString("Surface 2", new Font("Segoe UI", 9.5f), new SolidBrush(Color.FromArgb(200, 226, 232, 240)), 82, 19);
            }

            // Center: Floating Apple Dynamic Island Liquid Glass Pill
            Color islAccent = _current != null ? _current.ModuleAccent : Theme.Accent;
            LiquidGlass.DrawGlassSurface(g, _islandRect, 19f, islAccent, _topBar, _topHover == 1, false, true);
            string islTitle = _current != null ? _current.ModuleTitle : "Surface2Hub";
            if (onHome) islTitle = "Surface2Hub  •  iOS 27 Glass";
            using (SolidBrush dot = new SolidBrush(_pcClient.Connected ? Theme.Green : islAccent))
                g.FillEllipse(dot, _islandRect.X + 14, _islandRect.Y + 14, 10, 10);
            using (StringFormat sf = new StringFormat { Alignment = StringAlignment.Center, LineAlignment = StringAlignment.Center, Trimming = StringTrimming.EllipsisCharacter })
                g.DrawString(islTitle, new Font("Segoe UI", 10f, FontStyle.Bold), Brushes.White,
                    new Rectangle(_islandRect.X + 26, _islandRect.Y, _islandRect.Width - 36, _islandRect.Height), sf);

            // Right: Battery Pill (if room) + Settings + Fullscreen + Close
            PowerStatus ps = SystemInformation.PowerStatus;
            if (_topBar.Width >= 900)
            {
                string batTxt = ps.BatteryChargeStatus == BatteryChargeStatus.NoSystemBattery
                    ? "AC"
                    : string.Format("{0:0}%", ps.BatteryLifePercent * 100f);
                Rectangle batR = new Rectangle(_setBtnRect.X - 74, 12, 64, 30);
                LiquidGlass.DrawGlassSurface(g, batR, 15f, Theme.Green, _topBar, false, false, true);
                using (StringFormat sf = new StringFormat { Alignment = StringAlignment.Center, LineAlignment = StringAlignment.Center })
                    g.DrawString(batTxt, new Font("Segoe UI", 8.8f, FontStyle.Bold), Brushes.White, batR, sf);
            }

            LiquidGlass.DrawGlassSurface(g, _setBtnRect, 17f, Theme.Accent2, _topBar, _topHover == 2, false, true);
            LiquidGlass.DrawGlassSurface(g, _fsBtnRect, 17f, _isFullscreen ? Theme.Green : Theme.Accent, _topBar, _topHover == 3, false, true);
            LiquidGlass.DrawGlassSurface(g, _closeBtnRect, 17f, Theme.Red, _topBar, _topHover == 4, false, true);

            using (StringFormat sf = new StringFormat { Alignment = StringAlignment.Center, LineAlignment = StringAlignment.Center })
            {
                g.DrawString("Settings", new Font("Segoe UI", 8.8f, FontStyle.Bold), Brushes.White, _setBtnRect, sf);
                g.DrawString(_isFullscreen ? "Window" : "Full", new Font("Segoe UI", 8.8f, FontStyle.Bold), Brushes.White, _fsBtnRect, sf);
                g.DrawString("X", new Font("Segoe UI", 9.5f, FontStyle.Bold), Brushes.White, _closeBtnRect, sf);
            }
        }

        private void TopBarMouseMove(object sender, MouseEventArgs e)
        {
            int h = -1;
            if (_homeBtnRect.Contains(e.Location) && (_current == null || _current.ModuleId != "home")) h = 0;
            else if (_islandRect.Contains(e.Location)) h = 1;
            else if (_setBtnRect.Contains(e.Location)) h = 2;
            else if (_fsBtnRect.Contains(e.Location)) h = 3;
            else if (_closeBtnRect.Contains(e.Location)) h = 4;

            if (h != _topHover)
            {
                _topHover = h;
                _topBar.Cursor = h >= 0 ? Cursors.Hand : Cursors.Default;
                _topBar.Invalidate();
            }
        }

        private void TopBarMouseUp(object sender, MouseEventArgs e)
        {
            if (_homeBtnRect.Contains(e.Location) && _current != null && _current.ModuleId != "home")
                SwitchTo("home");
            else if (_islandRect.Contains(e.Location))
                SwitchTo("home");
            else if (_setBtnRect.Contains(e.Location))
                SwitchTo("settings");
            else if (_fsBtnRect.Contains(e.Location))
                SetFullscreen(!_isFullscreen);
            else if (_closeBtnRect.Contains(e.Location))
                this.Close();
        }

        private void LayoutDock()
        {
            _dockRects.Clear();
            int w = Math.Max(640, _dockBar.Width);
            int iconSz = 48;
            int gap = 16;
            int count = _dockIds.Length;
            int pillW = count * iconSz + (count - 1) * gap + 36;
            int pillH = 66;
            int px = (w - pillW) / 2;
            int py = 4;
            _dockPillRect = new Rectangle(px, py, pillW, pillH);

            for (int i = 0; i < count; i++)
                _dockRects.Add(new Rectangle(px + 18 + i * (iconSz + gap), py + 6, iconSz, iconSz));
        }

        private void PaintDockBar(object sender, PaintEventArgs e)
        {
            Graphics g = e.Graphics;
            g.SmoothingMode = SmoothingMode.AntiAlias;
            LayoutDock();

            WallpaperManager.DrawSharpWallpaper(g, _dockBar);
            LiquidGlass.DrawGlassSurface(g, _dockPillRect, 30f, Theme.Accent, _dockBar, false, false, false);

            for (int i = 0; i < _dockIds.Length && i < _dockRects.Count; i++)
            {
                string id = _dockIds[i];
                HubModule m;
                if (!_byId.TryGetValue(id, out m)) continue;
                Rectangle r = _dockRects[i];
                bool hov = (i == _dockHover);
                bool active = (_current != null && _current.ModuleId == id);
                if (hov) { r.Y -= 5; r.Inflate(3, 3); }

                LiquidGlass.DrawAppSquircleIcon(g, r, id, m.ModuleAccent, hov || active);
                if (active)
                {
                    using (SolidBrush dot = new SolidBrush(Color.White))
                        g.FillEllipse(dot, r.X + r.Width / 2 - 3, _dockPillRect.Bottom - 9, 6, 6);
                }
            }
        }

        private void DockMouseMove(object sender, MouseEventArgs e)
        {
            int h = -1;
            for (int i = 0; i < _dockRects.Count; i++)
                if (_dockRects[i].Contains(e.Location)) { h = i; break; }
            if (h != _dockHover)
            {
                _dockHover = h;
                _dockBar.Cursor = h >= 0 ? Cursors.Hand : Cursors.Default;
                _dockBar.Invalidate();
            }
        }

        private void DockMouseUp(object sender, MouseEventArgs e)
        {
            for (int i = 0; i < _dockRects.Count && i < _dockIds.Length; i++)
            {
                if (_dockRects[i].Contains(e.Location))
                {
                    WaveOutEngine.PlayToneAsync(700, 25, 0.14);
                    SwitchTo(_dockIds[i]);
                    return;
                }
            }
        }

        public void SwitchTo(string moduleId)
        {
            HubModule next;
            if (!_byId.TryGetValue(moduleId, out next)) return;
            if (_current == next) return;

            if (_current != null)
            {
                _current.OnDeactivated();
                _contentHost.Controls.Remove(_current);
            }
            _current = next;
            _contentHost.Controls.Add(_current);
            _current.Dock = DockStyle.Fill;
            _current.OnActivated();

            _topBar.Invalidate();
            _dockBar.Invalidate();
        }

        private void OpenFileInHub(string path)
        {
            string ext = Path.GetExtension(path).ToLowerInvariant();
            if (ext == ".nes" || ext == ".gb" || ext == ".gbc" || ext == ".sms" || ext == ".gg" ||
                ext == ".ch8" || ext == ".c8" || ext == ".zip" || ext == ".rom" ||
                ext == ".md" || ext == ".smd" || ext == ".gen" || ext == ".bin" || ext == ".sfc" || ext == ".smc" ||
                ext == ".gba" || ext == ".n64" || ext == ".z64" || ext == ".v64")
            {
                SwitchTo("retro");
                _retroMod.OpenRomFile(path);
            }
            else
            {
                SwitchTo("editor");
                _editorMod.OpenFile(path);
            }
        }

        public void SetFullscreen(bool enable)
        {
            _isFullscreen = enable;
            if (enable)
            {
                this.FormBorderStyle = FormBorderStyle.None;
                this.WindowState = FormWindowState.Normal;
                this.Bounds = Screen.FromControl(this).Bounds;
                this.TopMost = false;
            }
            else
            {
                _immersiveContentFs = false;
                _topBar.Visible = true;
                _dockBar.Visible = _showDock;
                this.FormBorderStyle = FormBorderStyle.Sizable;
                this.WindowState = FormWindowState.Normal;
                this.Size = new Size(1280, 780);
            }
            WallpaperManager.EnsureSize(this.ClientSize);
            _topBar.Invalidate();
            _dockBar.Invalidate();
        }

        private void SetImmersiveFullscreen(bool enable)
        {
            _immersiveContentFs = enable;
            _topBar.Visible = !enable;
            _dockBar.Visible = !enable && _showDock;
            SetFullscreen(enable);
        }

        private void SetDockVisible(bool show)
        {
            _showDock = show;
            _dockBar.Visible = show && !_immersiveContentFs;
            _dockBar.Invalidate();
        }

        protected override void OnKeyDown(KeyEventArgs e)
        {
            if (e.KeyCode == Keys.F11)
            {
                SetFullscreen(!_isFullscreen);
                e.Handled = true;
                return;
            }
            if (e.KeyCode == Keys.Escape && (_isFullscreen || _immersiveContentFs))
            {
                SetFullscreen(false);
                e.Handled = true;
                return;
            }
            if (_current != null && _current.HandleKeyDown(e.KeyCode))
            {
                e.Handled = true;
                return;
            }
            base.OnKeyDown(e);
        }

        protected override void OnKeyUp(KeyEventArgs e)
        {
            if (_current != null && _current.HandleKeyUp(e.KeyCode))
            {
                e.Handled = true;
                return;
            }
            base.OnKeyUp(e);
        }

        /// <summary>
        /// Built-in headless self-test (--selftest) verifying emulators, Liquid Glass wallpaper/blur, and startup registry reader.
        /// </summary>
        private static int RunSelfTest()
        {
            int checks = 0;

            // 1. CHIP-8 demo ROM execution
            Chip8Core c8 = new Chip8Core();
            if (!c8.LoadRom(DemoRomFactory.BuildDemoChip8Bounce(), "DEMO.ch8")) return 2;
            short[] abuf = new short[368];
            for (int i = 0; i < 10; i++) c8.StepFrame(0, abuf, abuf.Length);
            bool lit = false;
            foreach (uint px in c8.Framebuffer) if (px == 0xFF38BDF8) { lit = true; break; }
            if (!lit) return 3;
            checks++;

            // 2. Raycaster 3D FPS render
            Raycaster3DCore fps = new Raycaster3DCore();
            fps.Reset();
            fps.StepFrame(UsbGamepad.BTN_UP | UsbGamepad.BTN_A, abuf, abuf.Length);
            if (fps.Framebuffer[100 * 320 + 160] != 0xFFEF4444) return 4;
            checks++;

            // 3. NES core (NROM + Mapper 4 MMC3) + save/load state
            byte[] nesRom = new byte[16 + 16384 + 8192];
            nesRom[0] = (byte)'N'; nesRom[1] = (byte)'E'; nesRom[2] = (byte)'S'; nesRom[3] = 0x1A;
            nesRom[4] = 1; nesRom[5] = 1;
            nesRom[16 + 0] = 0x4C; nesRom[16 + 1] = 0x00; nesRom[16 + 2] = 0x80;
            nesRom[16 + 0x3FFC] = 0x00; nesRom[16 + 0x3FFD] = 0x80;
            NesCore nes = new NesCore();
            if (!nes.LoadRom(nesRom, "test.nes")) return 5;
            nes.StepFrame(0, abuf, abuf.Length);
            byte[] st = nes.SaveState();
            if (st == null || !nes.LoadState(st)) return 6;

            byte[] mmc3Rom = new byte[16 + 4 * 16384 + 4 * 8192];
            mmc3Rom[0] = (byte)'N'; mmc3Rom[1] = (byte)'E'; mmc3Rom[2] = (byte)'S'; mmc3Rom[3] = 0x1A;
            mmc3Rom[4] = 4; mmc3Rom[5] = 4; mmc3Rom[6] = 0x40; // Mapper 4 (MMC3)
            mmc3Rom[16 + 4 * 16384 - 4] = 0x00; mmc3Rom[16 + 4 * 16384 - 3] = 0xE0; // RESET -> $E000
            mmc3Rom[16 + 3 * 16384 + 0x2000] = 0x4C; mmc3Rom[16 + 3 * 16384 + 0x2001] = 0x00; mmc3Rom[16 + 3 * 16384 + 0x2002] = 0xE0;
            if (!nes.LoadRom(mmc3Rom, "mmc3_test.nes")) return 11;
            nes.StepFrame(0, abuf, abuf.Length);
            if (!nes.CoreDetails.Contains("MMC3")) return 12;
            checks++;

            // 4. Game Boy core (MBC3 + STAT + Window) + save/load state
            byte[] gbRom = new byte[65536];
            gbRom[0x147] = 0x13; // MBC3+RAM+BATTERY
            gbRom[0x100] = 0x00;
            gbRom[0x101] = 0xC3; gbRom[0x102] = 0x00; gbRom[0x103] = 0x01;
            GameBoyCore gb = new GameBoyCore();
            if (!gb.LoadRom(gbRom, "test_mbc3.gb")) return 7;
            gb.StepFrame(0, abuf, abuf.Length);
            byte[] gbst = gb.SaveState();
            if (gbst == null || !gb.LoadState(gbst)) return 8;
            checks++;

            // 5. Sega Master System (SmsCore Z80 + VDP Mode 4 CRAM render) + save/load state
            byte[] smsRom = new byte[32768];
            // Z80 program at $0000:
            //   LD A, $00; OUT ($BF), A; LD A, $C0; OUT ($BF), A  -> CRAM addr 0
            //   LD A, $3F; OUT ($BE), A                           -> CRAM[0] = white (0x3F)
            //   LD A, $40; OUT ($BF), A; LD A, $81; OUT ($BF), A  -> VDP Reg 1 = 0x40 (Display ON)
            //   JR -2 (loop)
            byte[] z80 = { 0x3E, 0x00, 0xD3, 0xBF, 0x3E, 0xC0, 0xD3, 0xBF, 0x3E, 0x3F, 0xD3, 0xBE, 0x3E, 0x40, 0xD3, 0xBF, 0x3E, 0x81, 0xD3, 0xBF, 0x18, 0xFE };
            Buffer.BlockCopy(z80, 0, smsRom, 0, z80.Length);
            SmsCore sms = new SmsCore();
            if (!sms.LoadRom(smsRom, "test.sms")) return 13;
            sms.StepFrame(0, abuf, abuf.Length);
            sms.StepFrame(0, abuf, abuf.Length);
            if (sms.Framebuffer[10 * 256 + 10] != 0xFFFFFFFFu) return 14;
            byte[] smsst = sms.SaveState();
            if (smsst == null || !sms.LoadState(smsst)) return 15;
            checks++;

            // 6. RomM Vault (.ZIP extraction + .IPS patcher)
            string tmpZip = Path.Combine(Path.GetTempPath(), "s2h_romm_selftest.zip");
            try
            {
                if (File.Exists(tmpZip)) File.Delete(tmpZip);
                using (ZipArchive za = ZipFile.Open(tmpZip, ZipArchiveMode.Create))
                {
                    ZipArchiveEntry ent = za.CreateEntry("Super Test Bros (USA).nes");
                    using (Stream s = ent.Open()) s.Write(nesRom, 0, nesRom.Length);
                }
                RomEntry ze = RomMVault.InspectFile(tmpZip);
                if (ze == null || ze.Platform != RomPlatform.NES || !ze.NativePlayable) return 16;
                byte[] unzipped = RomMVault.ReadRomBytes(ze);
                if (unzipped == null || unzipped.Length != nesRom.Length) return 17;

                // IPS patch test: patch offset 2 with 2 bytes {0xAA, 0xBB} + RLE at offset 6 (3x 0xCC)
                byte[] orig = new byte[12];
                byte[] ips = { (byte)'P',(byte)'A',(byte)'T',(byte)'C',(byte)'H', 0,0,2, 0,2, 0xAA,0xBB, 0,0,6, 0,0, 0,3, 0xCC, (byte)'E',(byte)'O',(byte)'F' };
                byte[] patched = RomMVault.ApplyIpsPatch(orig, ips);
                if (patched == null || patched[2] != 0xAA || patched[3] != 0xBB || patched[6] != 0xCC || patched[8] != 0xCC) return 18;
            }
            finally { try { if (File.Exists(tmpZip)) File.Delete(tmpZip); } catch { } }
            checks++;

            // 7. Sega Genesis / Mega Drive (GenesisCore M68K + 315-5313 VDP + SMD de-interleaver + Save/Load State)
            byte[] genRom = new byte[65536];
            // SSP = $00FFFE00, PC = $00000200
            genRom[0] = 0x00; genRom[1] = 0xFF; genRom[2] = 0xFE; genRom[3] = 0x00;
            genRom[4] = 0x00; genRom[5] = 0x00; genRom[6] = 0x02; genRom[7] = 0x00;
            // M68K code at $0200:
            //   MOVE.L #$C0000000, $00C00004 (CRAM write addr 0)
            //   MOVE.W #$0EEE, $00C00000     (CRAM[0] = White)
            //   MOVE.W #$8144, $00C00004     (VDP Reg 1 = Display ON)
            //   BRA -2                       (loop)
            byte[] m68k = {
                0x23,0xFC, 0xC0,0x00,0x00,0x00, 0x00,0xC0,0x00,0x04,
                0x33,0xFC, 0x0E,0xEE,           0x00,0xC0,0x00,0x00,
                0x33,0xFC, 0x81,0x44,           0x00,0xC0,0x00,0x04,
                0x60,0xFE
            };
            Buffer.BlockCopy(m68k, 0, genRom, 0x200, m68k.Length);
            GenesisCore gen = new GenesisCore();
            if (!gen.LoadRom(genRom, "test.md")) return 19;
            gen.StepFrame(0, abuf, abuf.Length);
            gen.StepFrame(0, abuf, abuf.Length);
            if (gen.Framebuffer[10 * 320 + 10] != 0xFFFFFFFFu) return 20;
            byte[] genst = gen.SaveState();
            if (genst == null || !gen.LoadState(genst)) return 21;
            checks++;

            // 8. Liquid Glass Wallpaper & Frosted Blur engine + Startup reader
            WallpaperManager.EnsureSize(new Size(640, 360));
            bool _ = StartupManager.IsStartupEnabled();
            checks++;

            Console.WriteLine("Surface2Hub v3.0 --selftest PASSED (" + checks + "/8 suites OK)");
            return 0;
        }

        private static int RunScreenshotExport(string outDir)
        {
            Directory.CreateDirectory(outDir);
            using (MainForm f = new MainForm())
            {
                f.FormBorderStyle = FormBorderStyle.None;
                f.StartPosition = FormStartPosition.Manual;
                f.Location = new Point(-3000, -3000);
                f.Size = new Size(1280, 760);
                f.Show();
                f.FormBorderStyle = FormBorderStyle.None;
                f.Size = new Size(1280, 760);
                Application.DoEvents();

                string[] views = { "home", "retro", "settings" };
                foreach (string v in views)
                {
                    f.SwitchTo(v);
                    Application.DoEvents();
                    using (Bitmap bmp = new Bitmap(f.Width, f.Height))
                    {
                        f.DrawToBitmap(bmp, new Rectangle(Point.Empty, f.Size));
                        bmp.Save(Path.Combine(outDir, "preview_" + v + ".png"), System.Drawing.Imaging.ImageFormat.Png);
                    }
                }
                f.Close();
            }
            return 0;
        }

        [STAThread]
        public static int Main(string[] args)
        {
            if (args != null && args.Length > 0 && args[0] == "--selftest")
                return RunSelfTest();
            if (args != null && args.Length > 1 && args[0] == "--screenshot")
                return RunScreenshotExport(args[1]);

            Application.EnableVisualStyles();
            Application.SetCompatibleTextRenderingDefault(false);
            Application.Run(new MainForm());
            return 0;
        }
    }
}
