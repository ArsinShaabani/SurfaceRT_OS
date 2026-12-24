using System;
using System.Collections.Generic;
using System.Drawing;
using System.Drawing.Drawing2D;
using System.IO;
using System.Windows.Forms;
using Microsoft.Win32;

namespace Surface2Hub
{
    // =========================================================================
    // APPLE iOS 27 LIQUID GLASS HOME SPRINGBOARD (Widgets + Water-Drop App Grid)
    // =========================================================================
    public class LiquidHomeModule : HubModule
    {
        public override string ModuleId { get { return "home"; } }
        public override string ModuleTitle { get { return "Home"; } }
        public override string ModuleIcon { get { return "H"; } }
        public override string ModuleDescription { get { return "Liquid Glass SpringBoard"; } }
        public override Color ModuleAccent { get { return Theme.Accent; } }

        private readonly List<HubModule> _apps;
        private readonly Action<string> _navigate;
        private readonly Action<bool> _setFullscreen;
        private readonly Func<bool> _getFullscreen;
        private readonly PcAgentClient _pcClient;

        private DoubleBufferedPanel _board;
        private System.Windows.Forms.Timer _clockTimer;
        private System.Windows.Forms.Timer _rippleTimer;
        private Bitmap _staticCache;
        private Size _cacheSize = Size.Empty;
        private string _cachedIp = "127.0.0.1";
        private bool _cachedStartup = false;
        private DateTime _metaStamp = DateTime.MinValue;
        private int _hoverIdx = -1;
        private int _pressIdx = -1;
        private int _hoverQuick = -1;

        private readonly List<Rectangle> _tileRects = new List<Rectangle>();
        private readonly List<Rectangle> _quickRects = new List<Rectangle>();
        private Rectangle _clockWidgetRect;
        private Rectangle _ctrlWidgetRect;
        private Point _ripplePt = Point.Empty;
        private float _rippleRad = 0f;

        public LiquidHomeModule(
            List<HubModule> apps,
            PcAgentClient pcClient,
            Action<string> navigate,
            Action<bool> setFullscreen,
            Func<bool> getFullscreen)
        {
            _apps = apps;
            _pcClient = pcClient;
            _navigate = navigate;
            _setFullscreen = setFullscreen;
            _getFullscreen = getFullscreen;

            _board = new DoubleBufferedPanel();
            _board.Dock = DockStyle.Fill;
            _board.Resize += delegate { LayoutBoard(); InvalidateStaticCache(); _board.Invalidate(); };
            _board.Paint += PaintBoard;
            _board.MouseMove += OnBoardMouseMove;
            _board.MouseDown += OnBoardMouseDown;
            _board.MouseUp += OnBoardMouseUp;
            _board.MouseLeave += delegate { _hoverIdx = -1; _hoverQuick = -1; _pressIdx = -1; _board.Invalidate(); };

            this.Controls.Add(_board);

            WallpaperManager.ThemeChanged += delegate
            {
                InvalidateStaticCache();
                if (!this.IsDisposed) _board.Invalidate();
            };

            // 1 Hz low-CPU clock update (ONLY invalidates clock widget, NOT the entire 12-tile screen!)
            _clockTimer = new System.Windows.Forms.Timer { Interval = 1000 };
            _clockTimer.Tick += delegate
            {
                if (!this.Visible || this.IsDisposed) return;
                RefreshCachedMeta(false);
                _board.Invalidate(_clockWidgetRect);
            };

            // Short burst timer ONLY during 200ms tap ripple (0% idle CPU!)
            _rippleTimer = new System.Windows.Forms.Timer { Interval = 30 };
            _rippleTimer.Tick += delegate
            {
                if (_rippleRad > 0f)
                {
                    _rippleRad += 22f;
                    if (_rippleRad > 140f) { _rippleRad = 0f; _rippleTimer.Stop(); }
                    _board.Invalidate();
                }
                else _rippleTimer.Stop();
            };
        }

        private void InvalidateStaticCache()
        {
            if (_staticCache != null) { _staticCache.Dispose(); _staticCache = null; }
            _cacheSize = Size.Empty;
        }

        private void RefreshCachedMeta(bool force)
        {
            if (!force && (DateTime.UtcNow - _metaStamp).TotalSeconds < 6.0) return;
            _metaStamp = DateTime.UtcNow;
            try { _cachedIp = NetHelper.GetLocalIPv4(); } catch { }
            try { _cachedStartup = StartupManager.IsStartupEnabled(); } catch { }
        }

        public override void OnActivated()
        {
            RefreshCachedMeta(true);
            LayoutBoard();
            InvalidateStaticCache();
            _clockTimer.Start();
            _board.Invalidate();
        }

        public override void OnDeactivated()
        {
            _clockTimer.Stop();
            _rippleTimer.Stop();
        }

        private void LayoutBoard()
        {
            _tileRects.Clear();
            _quickRects.Clear();
            int w = Math.Max(640, _board.Width);
            int h = Math.Max(420, _board.Height);

            int padX = Math.Max(24, w / 26);
            int contentW = w - padX * 2;
            int topY = 18;
            int widgetH = Math.Min(156, Math.Max(124, h / 4));

            // Top row: Clock Liquid Glass Widget (left 54%) + Quick Control Center Widget (right 44%)
            int gap = 18;
            int leftW = (int)(contentW * 0.52);
            int rightW = contentW - leftW - gap;
            _clockWidgetRect = new Rectangle(padX, topY, leftW, widgetH);
            _ctrlWidgetRect = new Rectangle(padX + leftW + gap, topY, rightW, widgetH);

            // 4 Quick Control pills inside right widget
            int qPad = 14;
            int qGap = 10;
            int qTop = _ctrlWidgetRect.Y + 42;
            int qH = (_ctrlWidgetRect.Height - 56 - qGap) / 2;
            int qW = (_ctrlWidgetRect.Width - qPad * 2 - qGap) / 2;
            for (int i = 0; i < 4; i++)
            {
                int col = i % 2;
                int row = i / 2;
                _quickRects.Add(new Rectangle(
                    _ctrlWidgetRect.X + qPad + col * (qW + qGap),
                    qTop + row * (qH + qGap),
                    Math.Max(60, qW),
                    Math.Max(34, qH)));
            }

            // SpringBoard Glass App Grid below widgets (leaves room for bottom floating dock)
            int gridTop = topY + widgetH + 22;
            int gridBot = h - 18;
            int availH = Math.Max(200, gridBot - gridTop);

            int cols = w >= 1200 ? 6 : (w >= 920 ? 4 : 3);
            int rows = (int)Math.Ceiling((double)_apps.Count / cols);
            int tileGap = 16;
            int tileW = (contentW - tileGap * (cols - 1)) / cols;
            int tileH = Math.Min(148, Math.Max(104, (availH - tileGap * Math.Max(0, rows - 1)) / Math.Max(1, rows)));

            for (int i = 0; i < _apps.Count; i++)
            {
                int r = i / cols;
                int c = i % cols;
                _tileRects.Add(new Rectangle(
                    padX + c * (tileW + tileGap),
                    gridTop + r * (tileH + tileGap),
                    tileW,
                    tileH));
            }
        }

        private void EnsureStaticCache()
        {
            if (_board.Width < 64 || _board.Height < 64) return;
            if (_staticCache != null && _cacheSize == _board.ClientSize) return;
            InvalidateStaticCache();
            if (_tileRects.Count != _apps.Count) LayoutBoard();

            _cacheSize = _board.ClientSize;
            _staticCache = new Bitmap(_cacheSize.Width, _cacheSize.Height, System.Drawing.Imaging.PixelFormat.Format32bppRgb);
            using (Graphics g = Graphics.FromImage(_staticCache))
            {
                g.SmoothingMode = SmoothingMode.AntiAlias;
                g.TextRenderingHint = System.Drawing.Text.TextRenderingHint.ClearTypeGridFit;
                WallpaperManager.DrawSharpWallpaper(g, _board);

                LiquidGlass.DrawGlassSurface(g, _clockWidgetRect, 26f, Theme.Accent, _board, false, false, false);
                LiquidGlass.DrawGlassSurface(g, _ctrlWidgetRect, 26f, Theme.Accent2, _board, false, false, false);
                DrawControlWidgetContent(g, _ctrlWidgetRect);

                for (int i = 0; i < _apps.Count; i++)
                {
                    HubModule m = _apps[i];
                    Rectangle r = _tileRects[i];
                    LiquidGlass.DrawGlassSurface(g, r, 24f, m.ModuleAccent, _board, false, false, false);
                    int iconSz = Math.Min(54, Math.Max(42, r.Height / 2 - 8));
                    Rectangle iconR = new Rectangle(r.X + (r.Width - iconSz) / 2, r.Y + 14, iconSz, iconSz);
                    LiquidGlass.DrawAppSquircleIcon(g, iconR, m.ModuleId, m.ModuleAccent, false);

                    Rectangle titleR = new Rectangle(r.X + 8, iconR.Bottom + 8, r.Width - 16, 22);
                    g.DrawString(m.ModuleTitle, Theme.SubFont, Brushes.White, titleR, Theme.CenterSf);
                    if (r.Height >= 122)
                    {
                        Rectangle subR = new Rectangle(r.X + 10, titleR.Bottom + 1, r.Width - 20, 26);
                        using (SolidBrush sb = new SolidBrush(Color.FromArgb(205, 226, 232, 240)))
                            g.DrawString(m.ModuleDescription, Theme.SmallFont, sb, subR, Theme.WrapCenterSf);
                    }
                }
            }
        }

        private void PaintBoard(object sender, PaintEventArgs e)
        {
            Graphics g = e.Graphics;
            EnsureStaticCache();
            if (_staticCache != null)
            {
                g.CompositingMode = CompositingMode.SourceCopy;
                g.InterpolationMode = InterpolationMode.NearestNeighbor;
                g.DrawImageUnscaled(_staticCache, 0, 0);
                g.CompositingMode = CompositingMode.SourceOver;
            }
            g.SmoothingMode = SmoothingMode.AntiAlias;
            g.TextRenderingHint = System.Drawing.Text.TextRenderingHint.ClearTypeGridFit;

            // Live clock digits & status pills (fast overlay over cached clock glass)
            DrawClockWidgetContent(g, _clockWidgetRect);

            // Lightweight luminous highlight ring ONLY on hovered/pressed tile (<0.5ms on ARM32!)
            if (_hoverIdx >= 0 && _hoverIdx < _tileRects.Count)
            {
                Rectangle r = _tileRects[_hoverIdx];
                if (_pressIdx == _hoverIdx) r.Inflate(-2, -2);
                using (GraphicsPath gp = LiquidGlass.RoundedRect(r, 24f))
                using (SolidBrush hi = new SolidBrush(Color.FromArgb(_pressIdx == _hoverIdx ? 58 : 34, 255, 255, 255)))
                using (Pen hp = new Pen(Color.FromArgb(230, 255, 255, 255), 2.2f))
                {
                    g.FillPath(hi, gp);
                    g.DrawPath(hp, gp);
                }
            }
            if (_hoverQuick >= 0 && _hoverQuick < _quickRects.Count)
            {
                using (GraphicsPath gp = LiquidGlass.RoundedRect(_quickRects[_hoverQuick], 14f))
                using (Pen hp = new Pen(Color.FromArgb(235, 255, 255, 255), 2.0f))
                    g.DrawPath(hp, gp);
            }

            // Interactive Liquid Water Ripple Ring on Tap
            if (_rippleRad > 0f)
            {
                int alpha = Math.Max(0, Math.Min(180, (int)(180 * (1.0f - _rippleRad / 140f))));
                using (Pen rp = new Pen(Color.FromArgb(alpha, 255, 255, 255), 2.5f))
                    g.DrawEllipse(rp, _ripplePt.X - _rippleRad, _ripplePt.Y - _rippleRad, _rippleRad * 2, _rippleRad * 2);
            }
        }

        private void DrawClockWidgetContent(Graphics g, Rectangle r)
        {
            DateTime now = DateTime.Now;
            using (Font timeF = new Font("Segoe UI Light", Math.Min(46f, r.Height * 0.36f), FontStyle.Bold))
            using (Font secF = new Font("Segoe UI", 16f, FontStyle.Bold))
            using (Font dateF = new Font("Segoe UI", 11f, FontStyle.Regular))
            using (Font statF = new Font("Segoe UI", 9f, FontStyle.Bold))
            {
                string hm = now.ToString("HH:mm");
                g.DrawString(hm, timeF, Brushes.White, r.X + 20, r.Y + 12);
                SizeF hmSz = g.MeasureString(hm, timeF);
                using (SolidBrush sb = new SolidBrush(Color.FromArgb(200, 186, 230, 253)))
                    g.DrawString(now.ToString(":ss"), secF, sb, r.X + 14 + hmSz.Width, r.Y + 28);

                using (SolidBrush db = new SolidBrush(Color.FromArgb(225, 241, 245, 249)))
                    g.DrawString(now.ToString("dddd, dd MMMM yyyy"), dateF, db, r.X + 24, r.Bottom - 44);

                PowerStatus ps = SystemInformation.PowerStatus;
                string bat = ps.BatteryChargeStatus == BatteryChargeStatus.NoSystemBattery
                    ? "AC Power"
                    : string.Format("{0:0}% {1}", ps.BatteryLifePercent * 100f, ps.PowerLineStatus == PowerLineStatus.Online ? "Charging" : "Battery");
                string pc = _pcClient != null && _pcClient.Connected ? ("PC: " + _pcClient.Host) : "PC: Standby";
                string ip = _cachedIp;

                // Right-side translucent info pills inside clock widget
                int px = r.Right - 196;
                if (px > r.X + 220)
                {
                    DrawMiniPill(g, new Rectangle(px, r.Y + 18, 176, 30), "IP  " + ip, Theme.Accent);
                    DrawMiniPill(g, new Rectangle(px, r.Y + 56, 176, 30), "PWR " + bat, Theme.Green);
                    DrawMiniPill(g, new Rectangle(px, r.Y + 94, 176, 30), pc, _pcClient != null && _pcClient.Connected ? Theme.Green : Theme.Accent2);
                }
            }
        }

        private void DrawMiniPill(Graphics g, Rectangle r, string text, Color accent)
        {
            using (GraphicsPath p = LiquidGlass.RoundedRect(r, r.Height / 2f))
            using (SolidBrush br = new SolidBrush(Color.FromArgb(62, 10, 18, 36)))
            using (Pen pen = new Pen(Color.FromArgb(120, accent), 1.2f))
            using (StringFormat sf = new StringFormat { Alignment = StringAlignment.Center, LineAlignment = StringAlignment.Center, Trimming = StringTrimming.EllipsisCharacter })
            {
                g.FillPath(br, p);
                g.DrawPath(pen, p);
                g.DrawString(text, new Font("Segoe UI", 8.5f, FontStyle.Bold), Brushes.White, r, sf);
            }
        }

        private void DrawControlWidgetContent(Graphics g, Rectangle r)
        {
            g.DrawString("LIQUID CONTROL CENTER", new Font("Segoe UI", 9.5f, FontStyle.Bold),
                new SolidBrush(Color.FromArgb(215, 226, 232, 240)), r.X + 16, r.Y + 14);

            bool isFs = _getFullscreen != null && _getFullscreen();
            bool isStart = _cachedStartup;
            string[] labels = {
                isFs ? "Fullscreen: ON" : "Fullscreen: OFF",
                isStart ? "Auto-Start: ON" : "Auto-Start: OFF",
                "Theme: " + WallpaperManager.Preset.ToString(),
                "Settings & Glass"
            };
            Color[] cols = {
                isFs ? Theme.Green : Theme.Accent,
                isStart ? Theme.Green : Theme.Amber,
                Theme.Pink,
                Theme.Accent2
            };

            for (int i = 0; i < _quickRects.Count && i < 4; i++)
            {
                Rectangle qr = _quickRects[i];
                bool hov = (i == _hoverQuick);
                LiquidGlass.DrawGlassSurface(g, qr, 14f, cols[i], _board, hov, false, true);
                using (StringFormat sf = new StringFormat { Alignment = StringAlignment.Center, LineAlignment = StringAlignment.Center, Trimming = StringTrimming.EllipsisCharacter })
                    g.DrawString(labels[i], new Font("Segoe UI", 9.0f, FontStyle.Bold), Brushes.White, qr, sf);
            }
        }

        private void OnBoardMouseMove(object sender, MouseEventArgs e)
        {
            int ni = -1, nq = -1;
            for (int i = 0; i < _tileRects.Count; i++)
                if (_tileRects[i].Contains(e.Location)) { ni = i; break; }
            for (int i = 0; i < _quickRects.Count; i++)
                if (_quickRects[i].Contains(e.Location)) { nq = i; break; }

            if (ni != _hoverIdx || nq != _hoverQuick)
            {
                _hoverIdx = ni;
                _hoverQuick = nq;
                _board.Cursor = (ni >= 0 || nq >= 0) ? Cursors.Hand : Cursors.Default;
                _board.Invalidate();
            }
        }

        private void OnBoardMouseDown(object sender, MouseEventArgs e)
        {
            _ripplePt = e.Location;
            _rippleRad = 12f;
            _rippleTimer.Start();
            for (int i = 0; i < _tileRects.Count; i++)
                if (_tileRects[i].Contains(e.Location)) { _pressIdx = i; _board.Invalidate(_tileRects[i]); return; }
        }

        private void OnBoardMouseUp(object sender, MouseEventArgs e)
        {
            int pressed = _pressIdx;
            _pressIdx = -1;
            _board.Invalidate();

            if (pressed >= 0 && pressed < _apps.Count && _tileRects[pressed].Contains(e.Location))
            {
                WaveOutEngine.PlayToneAsync(720, 28, 0.16);
                _navigate(_apps[pressed].ModuleId);
                return;
            }

            for (int i = 0; i < _quickRects.Count; i++)
            {
                if (_quickRects[i].Contains(e.Location))
                {
                    WaveOutEngine.PlayToneAsync(660, 28, 0.16);
                    if (i == 0 && _setFullscreen != null && _getFullscreen != null)
                    {
                        bool next = !_getFullscreen();
                        _setFullscreen(next);
                        AppConfig.Set("start_fullscreen", next ? "1" : "0");
                    }
                    else if (i == 1)
                    {
                        string err;
                        bool next = !_cachedStartup;
                        if (!StartupManager.SetStartupEnabled(next, out err))
                            MessageBox.Show("Startup error: " + err);
                        RefreshCachedMeta(true);
                    }
                    else if (i == 2)
                    {
                        int nextP = (((int)WallpaperManager.Preset) + 1) % 5;
                        WallpaperManager.SetPreset((GlassThemePreset)nextP, null);
                    }
                    else if (i == 3)
                    {
                        _navigate("settings");
                    }
                    InvalidateStaticCache();
                    _board.Invalidate();
                    return;
                }
            }
        }
    }

    // =========================================================================
    // LIQUID GLASS SETTINGS MODULE (Auto-Startup, Fullscreen, Glass & Themes)
    // =========================================================================
    public class SettingsModule : HubModule
    {
        public override string ModuleId { get { return "settings"; } }
        public override string ModuleTitle { get { return "Settings & Glass"; } }
        public override string ModuleIcon { get { return "O"; } }
        public override string ModuleDescription { get { return "Startup, Fullscreen, Liquid Glass Themes & Transparency"; } }
        public override Color ModuleAccent { get { return Color.FromArgb(100, 116, 139); } }

        private DoubleBufferedPanel _bg;
        private GlassToggle _tgStartup;
        private GlassToggle _tgFullscreenBoot;
        private GlassToggle _tgDock;
        private GlassToggle _tgOrbs;
        private GlassSlider _opSlider;
        private Label _opLbl;
        private Label _statusLbl;
        private readonly Action<bool> _setFullscreen;
        private readonly Action<bool> _setDockVisible;

        public SettingsModule(Action<bool> setFullscreen, Action<bool> setDockVisible)
        {
            _setFullscreen = setFullscreen;
            _setDockVisible = setDockVisible;

            _bg = new DoubleBufferedPanel();
            _bg.Dock = DockStyle.Fill;
            _bg.AutoScroll = true;
            _bg.Paint += delegate(object s, PaintEventArgs e)
            {
                WallpaperManager.DrawSharpWallpaper(e.Graphics, _bg);
                DrawSettingsBackdropCards(e.Graphics);
            };
            this.Controls.Add(_bg);

            BuildControls();
            WallpaperManager.ThemeChanged += delegate
            {
                if (!this.IsDisposed) _bg.Invalidate(true);
            };
        }

        private void DrawSettingsBackdropCards(Graphics g)
        {
            int w = Math.Max(680, _bg.ClientSize.Width - 64);
            LiquidGlass.DrawGlassSurface(g, new Rectangle(32, 14, w, 214), 24f, Theme.Accent, _bg, false, false, true);
            LiquidGlass.DrawGlassSurface(g, new Rectangle(32, 242, w, 212), 24f, Theme.Pink, _bg, false, false, true);
            LiquidGlass.DrawGlassSurface(g, new Rectangle(32, 468, w, 86), 24f, Theme.Green, _bg, false, false, true);
        }

        private void BuildControls()
        {
            int lx = 56;
            int tx = 540;

            // Section 1: Startup & Display Mode
            AddHeader("Startup & Display Mode (User Choice)", lx, 26);

            AddSettingRow("Launch Surface2Hub Automatically at Windows Startup",
                "Registers in HKCU\\Run (no admin needed). Turn ON/OFF anytime.", lx, 62);
            _tgStartup = new GlassToggle(StartupManager.IsStartupEnabled());
            _tgStartup.Location = new Point(tx, 64);
            _tgStartup.CheckedChanged += delegate
            {
                string err;
                if (!StartupManager.SetStartupEnabled(_tgStartup.Checked, out err))
                    MessageBox.Show("Could not update Windows Startup: " + err);
                RefreshStatus();
            };
            _bg.Controls.Add(_tgStartup);

            AddSettingRow("Open in Fullscreen Tablet Mode on Launch",
                "Hides window frame & Windows taskbar for pure iOS 27 full-screen feel (F11 or Esc exits).", lx, 114);
            _tgFullscreenBoot = new GlassToggle(AppConfig.Get("start_fullscreen", "1") == "1");
            _tgFullscreenBoot.Location = new Point(tx, 116);
            _tgFullscreenBoot.CheckedChanged += delegate
            {
                AppConfig.Set("start_fullscreen", _tgFullscreenBoot.Checked ? "1" : "0");
                if (_setFullscreen != null) _setFullscreen(_tgFullscreenBoot.Checked);
                RefreshStatus();
            };
            _bg.Controls.Add(_tgFullscreenBoot);

            AddSettingRow("Show Floating Liquid Glass Dock at Bottom",
                "Quick 1-tap switcher dock floating above the bottom edge.", lx, 166);
            _tgDock = new GlassToggle(AppConfig.Get("show_dock", "1") == "1");
            _tgDock.Location = new Point(tx, 168);
            _tgDock.CheckedChanged += delegate
            {
                AppConfig.Set("show_dock", _tgDock.Checked ? "1" : "0");
                if (_setDockVisible != null) _setDockVisible(_tgDock.Checked);
            };
            _bg.Controls.Add(_tgDock);

            // Section 2: Apple iOS 27 Liquid Glass Appearance
            AddHeader("iOS 27 Liquid Glass Appearance & Wallpaper", lx, 254);

            _opLbl = Theme.MakeLabel("Glass Frost / Transparency: " + WallpaperManager.GlassOpacity + "%", Theme.SubFont, Color.White);
            _opLbl.Location = new Point(lx, 294);
            _bg.Controls.Add(_opLbl);

            _opSlider = new GlassSlider(18, 88, WallpaperManager.GlassOpacity, 280);
            _opSlider.Location = new Point(tx - 150, 290);
            _opSlider.ValueChanged += delegate
            {
                _opLbl.Text = "Glass Frost / Transparency: " + _opSlider.Value + "%";
                WallpaperManager.SetGlassOpacity(_opSlider.Value);
            };
            _bg.Controls.Add(_opSlider);

            AddSettingRow("Turbo 60FPS Performance Mode (Recommended on Surface 2)",
                "Uses pre-cached glass & fast blits to eliminate UI lag on Tegra 4 ARM32.", lx, 338);
            _tgOrbs = new GlassToggle(WallpaperManager.FastPerformanceMode);
            _tgOrbs.Location = new Point(tx, 340);
            _tgOrbs.CheckedChanged += delegate { WallpaperManager.SetFastPerformance(_tgOrbs.Checked); RefreshStatus(); };
            _bg.Controls.Add(_tgOrbs);

            // Wallpaper Preset Buttons
            string[] names = { "Ocean Drop", "Aurora Glass", "Sunset Liquid", "Midnight Prism", "Crystal Frost", "Custom / Desktop" };
            Color[] cols = { Theme.Accent, Theme.Green, Color.FromArgb(249, 115, 22), Theme.Accent2, Color.FromArgb(125, 211, 252), Theme.Pink };
            int bx = lx;
            for (int i = 0; i < names.Length; i++)
            {
                int idx = i;
                GlassButton b = new GlassButton(names[i], cols[i], 122, 38);
                b.Location = new Point(bx, 396);
                b.StrongFrost = true;
                b.Click += delegate
                {
                    if (idx == 5)
                    {
                        using (OpenFileDialog ofd = new OpenFileDialog { Filter = "Images|*.jpg;*.jpeg;*.png;*.bmp" })
                        {
                            if (ofd.ShowDialog() == DialogResult.OK)
                                WallpaperManager.SetPreset(GlassThemePreset.CustomWallpaper, ofd.FileName);
                            else
                                WallpaperManager.SetPreset(GlassThemePreset.CustomWallpaper, "");
                        }
                    }
                    else
                    {
                        WallpaperManager.SetPreset((GlassThemePreset)idx, null);
                    }
                    RefreshStatus();
                };
                _bg.Controls.Add(b);
                bx += 130;
            }

            // Section 3: Diagnostics & Quick Actions
            AddHeader("Surface 2 / Windows RT Status & Booster", lx, 478);
            _statusLbl = Theme.MakeLabel("", Theme.MonoFont, Color.FromArgb(226, 232, 240));
            _statusLbl.Location = new Point(lx, 512);
            _bg.Controls.Add(_statusLbl);

            GlassButton boostBtn = new GlassButton("Boost RAM", Theme.Green, 118, 32) { Location = new Point(tx + 340, 474), StrongFrost = true };
            boostBtn.Click += delegate
            {
                long freed = SystemBooster.BoostMemory();
                MessageBox.Show("Memory optimized! Freed ~" + (freed / 1024) + " KB working set.", "Surface 2 Booster");
            };
            GlassButton scrOffBtn = new GlassButton("Screen Off", Theme.Amber, 118, 32) { Location = new Point(tx + 466, 474), StrongFrost = true };
            scrOffBtn.Click += delegate
            {
                Form f = this.FindForm();
                SystemBooster.TurnOffDisplay(f != null ? f.Handle : IntPtr.Zero);
            };
            _bg.Controls.Add(boostBtn);
            _bg.Controls.Add(scrOffBtn);

            RefreshStatus();
        }

        private void AddHeader(string title, int x, int y)
        {
            Label h = Theme.MakeLabel(title, new Font("Segoe UI", 13.5f, FontStyle.Bold), Color.White);
            h.Location = new Point(x, y);
            _bg.Controls.Add(h);
        }

        private void AddSettingRow(string title, string sub, int x, int y)
        {
            Label l1 = Theme.MakeLabel(title, new Font("Segoe UI", 10.5f, FontStyle.Bold), Color.White);
            l1.Location = new Point(x, y);
            Label l2 = Theme.MakeLabel(sub, new Font("Segoe UI", 8.8f), Color.FromArgb(200, 226, 232, 240));
            l2.Location = new Point(x, y + 22);
            _bg.Controls.Add(l1);
            _bg.Controls.Add(l2);
        }

        public override void OnActivated()
        {
            _tgStartup.Checked = StartupManager.IsStartupEnabled();
            _tgFullscreenBoot.Checked = AppConfig.Get("start_fullscreen", "1") == "1";
            RefreshStatus();
            _bg.Invalidate(true);
        }

        private void RefreshStatus()
        {
            string umci = "Unknown";
            try
            {
                using (RegistryKey k = Registry.LocalMachine.OpenSubKey(@"SYSTEM\CurrentControlSet\Control\CI", false))
                    if (k != null && k.GetValue("UMCIAuditMode") != null)
                        umci = k.GetValue("UMCIAuditMode").ToString() == "1" ? "Enabled" : "Off";
            }
            catch { }
            _statusLbl.Text = string.Format("Auto-Startup: {0}  |  Start Fullscreen: {1}  |  Theme: {2} ({3}% Frost)  |  UMCI Audit: {4}",
                StartupManager.IsStartupEnabled() ? "ON" : "OFF",
                AppConfig.Get("start_fullscreen", "1") == "1" ? "ON" : "OFF",
                WallpaperManager.Preset, WallpaperManager.GlassOpacity, umci);
        }
    }
}
