using System;
using System.Collections.Generic;
using System.Diagnostics;
using System.Drawing;
using System.Drawing.Drawing2D;
using System.Drawing.Imaging;
using System.IO;
using System.Runtime.InteropServices;
using System.Threading;
using System.Windows.Forms;

namespace Surface2Hub
{
    /// <summary>
    /// RomM-Inspired Liquid Glass Game Vault + Pro Multi-Console Emulator Player.
    /// Supports real commercial ROMs & .ZIP archives for:
    ///   - Nintendo NES (Mappers 0/1/2/3/4 MMC3/7/11/66, scanline PPU + real Sprite-0 Hit + APU)
    ///   - Game Boy / GBC (MBC0/1/2/3/5, Window layer, STAT modes, Battery SRAM + APU)
    ///   - Sega Master System & Game Gear (Z80 + VDP + SN76489 PSG + Battery SRAM)
    ///   - CHIP-8 & Built-in Raycaster 3D FPS
    /// Plus .IPS ROM Patching, Libretro Box Art Fetching, RomM Server API Sync & External Emulator Launcher!
    /// </summary>
    public class RetroConsoleModule : HubModule
    {
        public override string ModuleId { get { return "retro"; } }
        public override string ModuleTitle { get { return "RomM Game Vault"; } }
        public override string ModuleIcon { get { return "G"; } }
        public override string ModuleDescription { get { return "RomM Library, ZIP/IPS, Sega Genesis/MD, SMS/GG, NES & GB"; } }
        public override Color ModuleAccent { get { return Theme.Pink; } }

        // Two switched views: Library View vs Active Player View
        private Panel _libraryView;
        private Panel _playerView;

        // Library controls
        private TextBox _searchBox;
        private Label _libStatsLbl;
        private DoubleBufferedPanel _gridCanvas;
        private DoubleBufferedPanel _detailPanel;
        private VScrollBar _gridScroll;
        private string _activeFilter = "ALL";
        private readonly List<RomEntry> _allRoms = new List<RomEntry>();
        private readonly List<RomEntry> _filtered = new List<RomEntry>();
        private readonly List<Rectangle> _cardRects = new List<Rectangle>();
        private readonly Dictionary<string, Image> _coverCache = new Dictionary<string, Image>(StringComparer.OrdinalIgnoreCase);
        private int _hoverCard = -1;
        private RomEntry _selectedRom;

        // Detail panel buttons
        private GlassButton _playBigBtn;
        private GlassButton _favBtn;
        private GlassButton _patchBtn;
        private GlassButton _coverBtn;
        private GlassButton _delRomBtn;

        // Player controls
        private DoubleBufferedPanel _viewport;
        private DoubleBufferedPanel _padPanel;
        private Label _hudLbl;
        private Button _modeBtn;
        private Button _speedBtn;
        private Button _muteBtn;
        private Button _crtBtn;
        private Button _fsBtn;
        private int _saveSlot = 1;
        private Button _slotBtn;

        // Emulation runtime
        private IRetroCore _core;
        private RomEntry _playingEntry;
        private Bitmap _bmp;
        private int[] _signedFb;
        private System.Windows.Forms.Timer _frameTimer;
        private WaveOutEngine _audio;
        private readonly short[] _audioBuf = new short[735];
        private int _keyMask = 0;
        private int _touchMask = 0;
        private bool _turboA = false;
        private int _frameCounter = 0;
        private int _fpsMeasured = 60;
        private DateTime _fpsStamp = DateTime.UtcNow;
        private bool _showGamepad = true;
        private bool _fast2x = false;
        private bool _muted = false;
        private bool _crtScanlines = false;
        private bool _paused = true;
        private bool _fullscreen = false;
        private readonly Action<bool> _toggleFullscreen;

        private class PadButtonInfo
        {
            public Rectangle Rect;
            public int Mask;
            public string Label;
            public Color Color;
            public bool Round;
            public bool IsTurboA;
        }
        private readonly List<PadButtonInfo> _padButtons = new List<PadButtonInfo>();

        public RetroConsoleModule(Action<bool> toggleFullscreen)
        {
            _toggleFullscreen = toggleFullscreen;
            DemoRomFactory.EnsureDemoRoms();

            BuildLibraryView();
            BuildPlayerView();

            this.Controls.Add(_playerView);
            this.Controls.Add(_libraryView);
            _playerView.Visible = false;
            _libraryView.Visible = true;

            _audio = new WaveOutEngine(22050, 368);
            _frameTimer = new System.Windows.Forms.Timer { Interval = 16 };
            _frameTimer.Tick += OnFrameTick;

            WallpaperManager.ThemeChanged += delegate
            {
                if (!this.IsDisposed) { _gridCanvas.Invalidate(); _detailPanel.Invalidate(); }
            };

            ScanAndRefresh();
        }

        // =====================================================================
        // VIEW 1: ROMM LIQUID GLASS LIBRARY GALLERY
        // =====================================================================
        private void BuildLibraryView()
        {
            _libraryView = new Panel { Dock = DockStyle.Fill, BackColor = Theme.Bg };

            // Header bar: Search + Add ROM/ZIP + Scan + Fetch Box Art + RomM Server Sync
            FlowLayoutPanel hdr = new FlowLayoutPanel
            {
                Dock = DockStyle.Top,
                Height = 50,
                BackColor = Theme.Panel,
                Padding = new Padding(10, 8, 10, 6)
            };

            _searchBox = Theme.MakeTextBox("", 200);
            _searchBox.Height = 30;
            _searchBox.TextChanged += delegate { ApplyFilter(); };

            Button addBtn = Theme.MakePrimaryButton("+ Add ROM / ZIP", Theme.Green, 134, 32);
            addBtn.Click += delegate { AddOrOpenRomDialog(); };

            Button scanBtn = Theme.MakeButton("Rescan ROMS\\", Theme.Accent, 114, 32);
            scanBtn.Click += delegate { ScanAndRefresh(); };

            Button artBtn = Theme.MakeButton("Fetch Box Art", Theme.Accent2, 116, 32);
            artBtn.Click += delegate { FetchAllMissingCoversAsync(); };

            Button rommBtn = Theme.MakeButton("RomM Server", Theme.Pink, 112, 32);
            rommBtn.Click += delegate { PromptRomMServerSync(); };

            Button folderBtn = Theme.MakeButton("Open ROMS\\", Theme.Muted, 102, 32);
            folderBtn.Click += delegate { try { Process.Start("explorer.exe", AppPaths.RomsDir); } catch { } };

            _libStatsLbl = Theme.MakeLabel("Search:", Theme.BodyFont, Theme.Muted);
            _libStatsLbl.Padding = new Padding(6, 7, 4, 0);

            hdr.Controls.AddRange(new Control[] { _libStatsLbl, _searchBox, addBtn, scanBtn, artBtn, rommBtn, folderBtn });

            // Platform Filter Pills bar (just like RomM's platform switcher!)
            FlowLayoutPanel filterBar = new FlowLayoutPanel
            {
                Dock = DockStyle.Top,
                Height = 44,
                BackColor = Color.FromArgb(14, 24, 46),
                Padding = new Padding(10, 6, 10, 4)
            };

            string[,] filters = {
                { "ALL", "All Games" },
                { "SEGA", "Sega MD/GG" },
                { "NES", "NES" },
                { "GB", "Game Boy" },
                { "CHIP8", "CHIP-8 / 3D" },
                { "EXT", "External" },
                { "FAV", "Favorites *" },
                { "RECENT", "Recent" }
            };
            for (int i = 0; i < filters.GetLength(0); i++)
            {
                string fid = filters[i, 0];
                string flbl = filters[i, 1];
                Button fb = Theme.MakeButton(flbl, fid == "ALL" ? Theme.Pink : Theme.Accent, 104, 30);
                fb.Click += delegate { _activeFilter = fid; ApplyFilter(); };
                filterBar.Controls.Add(fb);
            }

            // Right-side RomM Game Detail Inspector Panel
            _detailPanel = new DoubleBufferedPanel
            {
                Dock = DockStyle.Right,
                Width = 300,
                BackColor = Theme.Bg
            };
            _detailPanel.Paint += PaintDetailPanel;
            BuildDetailButtons();

            // Center Scrollable Liquid Glass Cover Grid
            Panel gridHost = new Panel { Dock = DockStyle.Fill, BackColor = Theme.Bg };
            _gridScroll = new VScrollBar { Dock = DockStyle.Right, Minimum = 0, Maximum = 100, SmallChange = 30, LargeChange = 120 };
            _gridScroll.Scroll += delegate { _gridCanvas.Invalidate(); };

            _gridCanvas = new DoubleBufferedPanel { Dock = DockStyle.Fill, BackColor = Theme.Bg };
            _gridCanvas.Resize += delegate { LayoutCards(); _gridCanvas.Invalidate(); };
            _gridCanvas.Paint += PaintLibraryGrid;
            _gridCanvas.MouseMove += GridMouseMove;
            _gridCanvas.MouseDown += GridMouseDown;
            _gridCanvas.DoubleClick += delegate { if (_selectedRom != null) LaunchRom(_selectedRom); };
            _gridCanvas.MouseWheel += delegate(object s, MouseEventArgs e)
            {
                int nv = _gridScroll.Value - e.Delta / 2;
                nv = Math.Max(_gridScroll.Minimum, Math.Min(Math.Max(0, _gridScroll.Maximum - _gridScroll.LargeChange), nv));
                _gridScroll.Value = nv;
                _gridCanvas.Invalidate();
            };

            gridHost.Controls.Add(_gridCanvas);
            gridHost.Controls.Add(_gridScroll);

            _libraryView.Controls.Add(gridHost);
            _libraryView.Controls.Add(_detailPanel);
            _libraryView.Controls.Add(filterBar);
            _libraryView.Controls.Add(hdr);
        }

        private void BuildDetailButtons()
        {
            _playBigBtn = new GlassButton("PLAY NOW", Theme.Green, 256, 46) { Location = new Point(22, 336), StrongFrost = true };
            _playBigBtn.Font = new Font("Segoe UI", 12f, FontStyle.Bold);
            _playBigBtn.Click += delegate { if (_selectedRom != null) LaunchRom(_selectedRom); };

            _favBtn = new GlassButton("Favorite *", Theme.Amber, 122, 36) { Location = new Point(22, 392), StrongFrost = true };
            _favBtn.Click += delegate
            {
                if (_selectedRom == null) return;
                RomMVault.ToggleFavorite(_selectedRom);
                _detailPanel.Invalidate();
                _gridCanvas.Invalidate();
            };

            _patchBtn = new GlassButton("IPS Patch...", Theme.Accent2, 126, 36) { Location = new Point(152, 392), StrongFrost = true };
            _patchBtn.Click += delegate { ApplyIpsPatchToSelected(); };

            _coverBtn = new GlassButton("Fetch Cover", Theme.Accent, 122, 34) { Location = new Point(22, 436), StrongFrost = true };
            _coverBtn.Click += delegate { FetchSingleCoverAsync(_selectedRom); };

            _delRomBtn = new GlassButton("Remove", Theme.Red, 126, 34) { Location = new Point(152, 436), StrongFrost = true };
            _delRomBtn.Click += delegate { DeleteSelectedRom(); };

            _detailPanel.Controls.AddRange(new Control[] { _playBigBtn, _favBtn, _patchBtn, _coverBtn, _delRomBtn });
        }

        private void ScanAndRefresh()
        {
            _allRoms.Clear();
            _allRoms.AddRange(RomMVault.ScanLibrary());
            ApplyFilter();
            if (_selectedRom == null && _filtered.Count > 0) _selectedRom = _filtered[0];
            _detailPanel.Invalidate();
        }

        private void ApplyFilter()
        {
            string q = (_searchBox != null ? _searchBox.Text.Trim() : "").ToLowerInvariant();
            _filtered.Clear();
            foreach (RomEntry r in _allRoms)
            {
                if (_activeFilter == "NES" && r.Platform != RomPlatform.NES) continue;
                if (_activeFilter == "GB" && r.Platform != RomPlatform.GameBoy && r.Platform != RomPlatform.GameBoyColor) continue;
                if (_activeFilter == "SEGA" && r.Platform != RomPlatform.Genesis && r.Platform != RomPlatform.MasterSystem && r.Platform != RomPlatform.GameGear) continue;
                if (_activeFilter == "CHIP8" && r.Platform != RomPlatform.Chip8 && r.Platform != RomPlatform.Builtin3D) continue;
                if (_activeFilter == "EXT" && r.NativePlayable) continue;
                if (_activeFilter == "FAV" && !r.IsFavorite) continue;
                if (_activeFilter == "RECENT" && r.LastPlayed == DateTime.MinValue) continue;
                if (q.Length > 0 && !r.DisplayTitle.ToLowerInvariant().Contains(q) && !r.PlatformShort.ToLowerInvariant().Contains(q)) continue;
                _filtered.Add(r);
            }
            if (_activeFilter == "RECENT")
                _filtered.Sort(delegate(RomEntry a, RomEntry b) { return b.LastPlayed.CompareTo(a.LastPlayed); });
            else
                _filtered.Sort(delegate(RomEntry a, RomEntry b)
                {
                    int fav = b.IsFavorite.CompareTo(a.IsFavorite);
                    if (fav != 0) return fav;
                    int nat = b.NativePlayable.CompareTo(a.NativePlayable);
                    if (nat != 0) return nat;
                    return string.Compare(a.DisplayTitle, b.DisplayTitle, StringComparison.OrdinalIgnoreCase);
                });

            if (_filtered.Count > 0 && (_selectedRom == null || !_filtered.Contains(_selectedRom)))
                _selectedRom = _filtered[0];

            _gridScroll.Value = 0;
            LayoutCards();
            _gridCanvas.Invalidate();
            _detailPanel.Invalidate();
        }

        private void LayoutCards()
        {
            _cardRects.Clear();
            int w = Math.Max(300, _gridCanvas.Width - 28);
            int cardW = 166;
            int cardH = 216;
            int gap = 16;
            int cols = Math.Max(1, (w + gap) / (cardW + gap));
            int padX = 16;
            int padY = 16;

            for (int i = 0; i < _filtered.Count; i++)
            {
                int r = i / cols;
                int c = i % cols;
                _cardRects.Add(new Rectangle(padX + c * (cardW + gap), padY + r * (cardH + gap), cardW, cardH));
            }
            int totalRows = (int)Math.Ceiling((double)_filtered.Count / cols);
            int totalH = padY * 2 + totalRows * (cardH + gap);
            _gridScroll.Maximum = Math.Max(100, totalH);
            _gridScroll.LargeChange = Math.Max(40, _gridCanvas.Height);
            _gridScroll.Visible = totalH > _gridCanvas.Height;
        }

        private Image GetCoverImage(RomEntry e)
        {
            if (e == null || string.IsNullOrEmpty(e.CoverPath) || !File.Exists(e.CoverPath)) return null;
            Image img;
            if (_coverCache.TryGetValue(e.CoverPath, out img)) return img;
            try
            {
                using (FileStream fs = new FileStream(e.CoverPath, FileMode.Open, FileAccess.Read, FileShare.ReadWrite))
                {
                    img = Image.FromStream(fs);
                    _coverCache[e.CoverPath] = img;
                    return img;
                }
            }
            catch { return null; }
        }

        private void PaintLibraryGrid(object sender, PaintEventArgs e)
        {
            Graphics g = e.Graphics;
            g.SmoothingMode = SmoothingMode.AntiAlias;
            g.TextRenderingHint = System.Drawing.Text.TextRenderingHint.ClearTypeGridFit;
            WallpaperManager.DrawSharpWallpaper(g, _gridCanvas);

            if (_cardRects.Count != _filtered.Count) LayoutCards();
            int scrollY = _gridScroll.Visible ? _gridScroll.Value : 0;

            if (_filtered.Count == 0)
            {
                using (StringFormat sf = new StringFormat { Alignment = StringAlignment.Center, LineAlignment = StringAlignment.Center })
                    g.DrawString("No ROMs match this filter.\n\nClick [+ Add ROM / ZIP] or drop .nes / .gb / .gbc / .sms / .gg / .zip files into ROMS\\",
                        Theme.SubFont, Brushes.White, _gridCanvas.ClientRectangle, sf);
                return;
            }

            for (int i = 0; i < _filtered.Count; i++)
            {
                RomEntry rom = _filtered[i];
                Rectangle r = _cardRects[i];
                r.Y -= scrollY;
                if (r.Bottom < -20 || r.Top > _gridCanvas.Height + 20) continue;

                bool sel = (_selectedRom == rom);
                bool hov = (i == _hoverCard);
                if (hov) r.Inflate(2, 2);

                LiquidGlass.DrawGlassSurface(g, r, 18f, sel ? Theme.Pink : rom.PlatformColor, _gridCanvas, hov || sel, false, sel);

                Rectangle coverR = new Rectangle(r.X + 8, r.Y + 8, r.Width - 16, 148);
                Image cov = GetCoverImage(rom);
                if (cov != null)
                {
                    using (GraphicsPath cp = LiquidGlass.RoundedRect(coverR, 12f))
                    {
                        Region prev = g.Clip;
                        g.SetClip(cp, CombineMode.Intersect);
                        g.DrawImage(cov, coverR);
                        g.Clip = prev;
                    }
                }
                else
                {
                    RomMVault.DrawProceduralCover(g, coverR, rom);
                }

                if (rom.IsFavorite)
                {
                    g.DrawString("*", new Font("Segoe UI", 16f, FontStyle.Bold), new SolidBrush(Theme.Amber), coverR.Right - 22, coverR.Bottom - 26);
                }

                Rectangle titleR = new Rectangle(r.X + 8, coverR.Bottom + 6, r.Width - 16, 22);
                Rectangle subR = new Rectangle(r.X + 8, titleR.Bottom + 2, r.Width - 16, 18);
                using (StringFormat sf = new StringFormat { Alignment = StringAlignment.Center, LineAlignment = StringAlignment.Center, Trimming = StringTrimming.EllipsisCharacter, FormatFlags = StringFormatFlags.NoWrap })
                {
                    g.DrawString(rom.DisplayTitle, new Font("Segoe UI", 9.2f, FontStyle.Bold), Brushes.White, titleR, sf);
                    using (SolidBrush sb = new SolidBrush(Color.FromArgb(200, 226, 232, 240)))
                        g.DrawString(rom.PlatformShort + (rom.NativePlayable ? " • Native" : " • External"),
                            new Font("Segoe UI", 7.8f), sb, subR, sf);
                }
            }
        }

        private void PaintDetailPanel(object sender, PaintEventArgs e)
        {
            Graphics g = e.Graphics;
            g.SmoothingMode = SmoothingMode.AntiAlias;
            g.TextRenderingHint = System.Drawing.Text.TextRenderingHint.ClearTypeGridFit;
            WallpaperManager.DrawSharpWallpaper(g, _detailPanel);

            Rectangle card = new Rectangle(10, 12, _detailPanel.Width - 20, _detailPanel.Height - 24);
            LiquidGlass.DrawGlassSurface(g, card, 22f, _selectedRom != null ? _selectedRom.PlatformColor : Theme.Accent, _detailPanel, false, false, true);

            if (_selectedRom == null) return;

            Rectangle covR = new Rectangle(30, 26, _detailPanel.Width - 60, 188);
            Image cov = GetCoverImage(_selectedRom);
            if (cov != null)
            {
                using (GraphicsPath cp = LiquidGlass.RoundedRect(covR, 14f))
                {
                    Region prev = g.Clip;
                    g.SetClip(cp, CombineMode.Intersect);
                    g.DrawImage(cov, covR);
                    g.Clip = prev;
                }
            }
            else
            {
                RomMVault.DrawProceduralCover(g, covR, _selectedRom);
            }

            Rectangle tr = new Rectangle(22, covR.Bottom + 10, _detailPanel.Width - 44, 38);
            using (StringFormat sf = new StringFormat { Alignment = StringAlignment.Center, LineAlignment = StringAlignment.Center, Trimming = StringTrimming.EllipsisCharacter })
                g.DrawString(_selectedRom.DisplayTitle, new Font("Segoe UI", 12.5f, FontStyle.Bold), Brushes.White, tr, sf);

            Rectangle ir = new Rectangle(24, tr.Bottom + 4, _detailPanel.Width - 48, 56);
            string info = _selectedRom.HeaderInfo + "\n" +
                          (_selectedRom.NativePlayable
                              ? "Built-in 60 FPS Core • Sound + Save States"
                              : "External Emulator / PC Stream Core");
            using (SolidBrush sb = new SolidBrush(Color.FromArgb(215, 226, 232, 240)))
            using (StringFormat sf = new StringFormat { Alignment = StringAlignment.Center, LineAlignment = StringAlignment.Near })
                g.DrawString(info, new Font("Segoe UI", 8.8f), sb, ir, sf);

            _playBigBtn.Text = _selectedRom.NativePlayable ? "PLAY NOW (60 FPS)" : "LAUNCH EXTERNAL";
            _favBtn.Text = _selectedRom.IsFavorite ? "Unfavorite *" : "Favorite *";
        }

        private void GridMouseMove(object sender, MouseEventArgs e)
        {
            int scrollY = _gridScroll.Visible ? _gridScroll.Value : 0;
            int h = -1;
            for (int i = 0; i < _cardRects.Count; i++)
            {
                Rectangle r = _cardRects[i];
                r.Y -= scrollY;
                if (r.Contains(e.Location)) { h = i; break; }
            }
            if (h != _hoverCard)
            {
                _hoverCard = h;
                _gridCanvas.Cursor = h >= 0 ? Cursors.Hand : Cursors.Default;
                _gridCanvas.Invalidate();
            }
        }

        private void GridMouseDown(object sender, MouseEventArgs e)
        {
            int scrollY = _gridScroll.Visible ? _gridScroll.Value : 0;
            for (int i = 0; i < _cardRects.Count; i++)
            {
                Rectangle r = _cardRects[i];
                r.Y -= scrollY;
                if (r.Contains(e.Location))
                {
                    _selectedRom = _filtered[i];
                    _gridCanvas.Invalidate();
                    _detailPanel.Invalidate();
                    return;
                }
            }
        }

        private void AddOrOpenRomDialog()
        {
            using (OpenFileDialog ofd = new OpenFileDialog())
            {
                ofd.Multiselect = true;
                ofd.Filter = "All Retro ROMs & ZIPs|*.zip;*.md;*.bin;*.smd;*.gen;*.nes;*.gb;*.gbc;*.sms;*.gg;*.ch8;*.c8;*.sfc;*.smc;*.gba;*.n64;*.rom|All Files|*.*";
                if (ofd.ShowDialog() != DialogResult.OK) return;
                RomEntry last = null;
                foreach (string src in ofd.FileNames)
                {
                    try
                    {
                        string dst = Path.Combine(AppPaths.RomsDir, Path.GetFileName(src));
                        if (!string.Equals(Path.GetFullPath(src), Path.GetFullPath(dst), StringComparison.OrdinalIgnoreCase))
                            File.Copy(src, dst, true);
                        last = RomMVault.InspectFile(dst);
                    }
                    catch (Exception ex) { MessageBox.Show("Import error: " + ex.Message); }
                }
                ScanAndRefresh();
                if (last != null)
                {
                    foreach (RomEntry r in _allRoms)
                        if (r.Id.Equals(last.Id, StringComparison.OrdinalIgnoreCase)) { _selectedRom = r; break; }
                    if (ofd.FileNames.Length == 1 && _selectedRom != null && _selectedRom.NativePlayable)
                        LaunchRom(_selectedRom);
                }
            }
        }

        private void FetchSingleCoverAsync(RomEntry rom)
        {
            if (rom == null) return;
            ThreadPool.QueueUserWorkItem(delegate
            {
                bool ok = RomMVault.TryFetchOnlineCover(rom);
                try
                {
                    this.BeginInvoke((Action)delegate
                    {
                        _gridCanvas.Invalidate();
                        _detailPanel.Invalidate();
                        if (!ok) MessageBox.Show("No online box art matched '" + rom.DisplayTitle + "'.\nYou can also place any PNG in ROMS\\COVERS\\.", "Box Art");
                    });
                }
                catch { }
            });
        }

        private void FetchAllMissingCoversAsync()
        {
            List<RomEntry> todo = new List<RomEntry>();
            foreach (RomEntry r in _allRoms)
                if (string.IsNullOrEmpty(r.CoverPath) && r.Platform != RomPlatform.Builtin3D && r.Platform != RomPlatform.Chip8)
                    todo.Add(r);
            if (todo.Count == 0) { MessageBox.Show("All eligible games already have covers!", "RomM Box Art"); return; }

            ThreadPool.QueueUserWorkItem(delegate
            {
                int fetched = 0;
                foreach (RomEntry r in todo)
                {
                    if (RomMVault.TryFetchOnlineCover(r))
                    {
                        fetched++;
                        try { this.BeginInvoke((Action)delegate { _gridCanvas.Invalidate(); _detailPanel.Invalidate(); }); } catch { }
                    }
                }
                try { this.BeginInvoke((Action)delegate { MessageBox.Show("Downloaded " + fetched + " box art cover(s) into ROMS\\COVERS\\!", "RomM Box Art"); }); } catch { }
            });
        }

        private void PromptRomMServerSync()
        {
            string saved = AppConfig.Get("romm_url", "http://192.168.1.100:8080");
            string url = WinSuiteModule.PromptInput("RomM Server URL (e.g. http://192.168.1.10:8080)", saved);
            if (string.IsNullOrEmpty(url)) return;
            AppConfig.Set("romm_url", url);

            ThreadPool.QueueUserWorkItem(delegate
            {
                try
                {
                    int n = RomMVault.SyncFromRomMServer(url, "", null);
                    this.BeginInvoke((Action)delegate
                    {
                        ScanAndRefresh();
                        MessageBox.Show("Synced " + n + " new ROM(s) from RomM server:\n" + url, "RomM Server Sync");
                    });
                }
                catch (Exception ex)
                {
                    try { this.BeginInvoke((Action)delegate { MessageBox.Show("RomM Sync failed:\n" + ex.Message + "\n\nTip: Make sure your RomM server is reachable on LAN.", "RomM Server"); }); } catch { }
                }
            });
        }

        private void ApplyIpsPatchToSelected()
        {
            if (_selectedRom == null || string.IsNullOrEmpty(_selectedRom.FilePath)) return;
            using (OpenFileDialog ofd = new OpenFileDialog { Filter = "IPS Patch|*.ips|All Files|*.*" })
            {
                if (ofd.ShowDialog() != DialogResult.OK) return;
                try
                {
                    byte[] raw = RomMVault.ReadRomBytes(_selectedRom);
                    byte[] ips = File.ReadAllBytes(ofd.FileName);
                    byte[] patched = RomMVault.ApplyIpsPatch(raw, ips);
                    if (patched == null) { MessageBox.Show("Invalid .IPS patch file."); return; }
                    string ext = Path.GetExtension(string.IsNullOrEmpty(_selectedRom.ZipEntryName) ? _selectedRom.FilePath : _selectedRom.ZipEntryName);
                    string outPath = Path.Combine(AppPaths.RomsDir, _selectedRom.DisplayTitle + " [Patched]" + ext);
                    File.WriteAllBytes(outPath, patched);
                    ScanAndRefresh();
                    MessageBox.Show("Patched ROM created!\n" + Path.GetFileName(outPath), "IPS Patcher");
                }
                catch (Exception ex) { MessageBox.Show("Patch error: " + ex.Message); }
            }
        }

        private void DeleteSelectedRom()
        {
            if (_selectedRom == null || string.IsNullOrEmpty(_selectedRom.FilePath)) return;
            if (MessageBox.Show("Delete ROM file:\n" + _selectedRom.FilePath + " ?", "RomM Vault", MessageBoxButtons.YesNo, MessageBoxIcon.Warning) != DialogResult.Yes)
                return;
            try { File.Delete(_selectedRom.FilePath); _selectedRom = null; ScanAndRefresh(); }
            catch (Exception ex) { MessageBox.Show(ex.Message); }
        }

        // =====================================================================
        // VIEW 2: PRO IN-GAME 60 FPS PLAYER + LIQUID GLASS GAMEPAD
        // =====================================================================
        private void BuildPlayerView()
        {
            _playerView = new Panel { Dock = DockStyle.Fill, BackColor = Color.Black };

            FlowLayoutPanel top = new FlowLayoutPanel
            {
                Dock = DockStyle.Top,
                Height = 46,
                BackColor = Theme.Panel,
                Padding = new Padding(6)
            };

            Button backBtn = Theme.MakePrimaryButton("< RomM Vault", Theme.Pink, 118, 32);
            backBtn.Click += delegate { ExitPlayerToLibrary(); };

            Button saveBtn = Theme.MakeButton("Save State", Theme.Green, 90, 32);
            saveBtn.Click += delegate { DoSaveState(); };

            Button loadBtn = Theme.MakeButton("Load State", Theme.Amber, 90, 32);
            loadBtn.Click += delegate { DoLoadState(); };

            _slotBtn = Theme.MakeButton("Slot 1", Theme.Accent2, 68, 32);
            _slotBtn.Click += delegate { _saveSlot = (_saveSlot % 3) + 1; _slotBtn.Text = "Slot " + _saveSlot; };

            _crtBtn = Theme.MakeButton("CRT: OFF", Theme.Accent, 84, 32);
            _crtBtn.Click += delegate { _crtScanlines = !_crtScanlines; _crtBtn.Text = _crtScanlines ? "CRT: ON" : "CRT: OFF"; };

            _speedBtn = Theme.MakeButton("1x", Theme.Accent, 48, 32);
            _speedBtn.Click += delegate { _fast2x = !_fast2x; _speedBtn.Text = _fast2x ? "2x" : "1x"; };

            _muteBtn = Theme.MakeButton("Sound", Theme.Green, 68, 32);
            _muteBtn.Click += delegate { _muted = !_muted; _muteBtn.Text = _muted ? "Muted" : "Sound"; };

            _modeBtn = Theme.MakeButton("Pad: ON", Theme.Pink, 76, 32);
            _modeBtn.Click += delegate
            {
                _showGamepad = !_showGamepad;
                _padPanel.Visible = _showGamepad;
                _modeBtn.Text = _showGamepad ? "Pad: ON" : "Pad: OFF";
            };

            Button palBtn = Theme.MakeButton("Palette", Theme.Muted, 72, 32);
            palBtn.Click += delegate
            {
                GameBoyCore gb = _core as GameBoyCore;
                if (gb != null) gb.PaletteIndex = (gb.PaletteIndex + 1) % 4;
            };

            Button rstBtn = Theme.MakeButton("Reset", Theme.Amber, 62, 32);
            rstBtn.Click += delegate { if (_core != null) _core.Reset(); };

            _fsBtn = Theme.MakeButton("Full", Theme.Accent, 56, 32);
            _fsBtn.Click += delegate
            {
                _fullscreen = !_fullscreen;
                _fsBtn.Text = _fullscreen ? "Exit" : "Full";
                if (_toggleFullscreen != null) _toggleFullscreen(_fullscreen);
            };

            top.Controls.AddRange(new Control[] { backBtn, saveBtn, loadBtn, _slotBtn, _crtBtn, _speedBtn, _muteBtn, _modeBtn, palBtn, rstBtn, _fsBtn });

            _hudLbl = new Label
            {
                Dock = DockStyle.Top,
                Height = 24,
                BackColor = Color.FromArgb(14, 18, 28),
                ForeColor = Theme.Muted,
                Font = Theme.MonoFont,
                TextAlign = ContentAlignment.MiddleLeft
            };

            _padPanel = new DoubleBufferedPanel
            {
                Dock = DockStyle.Bottom,
                Height = 220,
                BackColor = Color.FromArgb(14, 20, 36)
            };
            _padPanel.Resize += delegate { LayoutGamepad(); _padPanel.Invalidate(); };
            _padPanel.Paint += PaintGamepad;
            _padPanel.MouseDown += PadMouseUpdate;
            _padPanel.MouseMove += PadMouseUpdate;
            _padPanel.MouseUp += delegate { _touchMask = 0; _turboA = false; _padPanel.Invalidate(); };

            _viewport = new DoubleBufferedPanel { Dock = DockStyle.Fill, BackColor = Color.Black };
            _viewport.Paint += PaintViewport;

            _playerView.Controls.Add(_viewport);
            _playerView.Controls.Add(_padPanel);
            _playerView.Controls.Add(_hudLbl);
            _playerView.Controls.Add(top);

            LayoutGamepad();
        }

        public void OpenRomFile(string path)
        {
            RomEntry e = RomMVault.InspectFile(path);
            if (e != null) LaunchRom(e);
            else MessageBox.Show("Unsupported or unreadable ROM file:\n" + path);
        }

        private void LaunchRom(RomEntry entry)
        {
            if (entry == null) return;
            if (!entry.NativePlayable)
            {
                LaunchExternalEmulator(entry);
                return;
            }

            SaveBatteryRamIfAny();

            IRetroCore core = null;
            byte[] romBytes = null;
            try
            {
                if (entry.Platform == RomPlatform.Builtin3D) core = new Raycaster3DCore();
                else
                {
                    romBytes = RomMVault.ReadRomBytes(entry);
                    if (romBytes == null || romBytes.Length == 0)
                    {
                        MessageBox.Show("Could not read ROM bytes from:\n" + entry.FilePath);
                        return;
                    }
                    if (entry.Platform == RomPlatform.NES) core = new NesCore();
                    else if (entry.Platform == RomPlatform.GameBoy || entry.Platform == RomPlatform.GameBoyColor) core = new GameBoyCore();
                    else if (entry.Platform == RomPlatform.MasterSystem || entry.Platform == RomPlatform.GameGear) core = new SmsCore();
                    else if (entry.Platform == RomPlatform.Genesis) core = new GenesisCore();
                    else if (entry.Platform == RomPlatform.Chip8) core = new Chip8Core();
                }

                string romName = string.IsNullOrEmpty(entry.ZipEntryName) ? Path.GetFileName(entry.FilePath) : entry.ZipEntryName;
                if (core == null || (romBytes != null && !core.LoadRom(romBytes, romName)))
                {
                    MessageBox.Show("Failed to initialize emulator core for:\n" + entry.DisplayTitle + "\n\nHeader: " + entry.HeaderInfo);
                    return;
                }
                if (romBytes == null) core.Reset();

                // Load Battery SRAM (.srm) automatically if present!
                string srmPath = GetSramPath(entry);
                if (File.Exists(srmPath))
                {
                    try { core.LoadBatteryRam(File.ReadAllBytes(srmPath)); } catch { }
                }

                _core = core;
                _playingEntry = entry;
                RomMVault.MarkPlayed(entry);

                if (_bmp != null) _bmp.Dispose();
                _bmp = new Bitmap(core.Width, core.Height, PixelFormat.Format32bppArgb);
                _signedFb = new int[core.Width * core.Height];

                _libraryView.Visible = false;
                _playerView.Visible = true;
                _paused = false;
                _frameCounter = 0;
                _fpsStamp = DateTime.UtcNow;
                UpdateHud();
                _frameTimer.Start();
            }
            catch (Exception ex)
            {
                MessageBox.Show("Error launching ROM:\n" + ex.Message);
            }
        }

        private void LaunchExternalEmulator(RomEntry entry)
        {
            string key = "ext_emu_" + entry.PlatformShort.ToLowerInvariant();
            string exe = AppConfig.Get(key, "");
            if (string.IsNullOrEmpty(exe) || !File.Exists(exe))
            {
                DialogResult dr = MessageBox.Show(
                    entry.DisplayTitle + " (" + entry.PlatformShort + ")\n" + entry.HeaderInfo + "\n\n" +
                    "Built-in 60 FPS cores run: Sega Genesis/Mega Drive (.md/.bin/.smd), Master System (.sms), Game Gear (.gg), NES, Game Boy/GBC, CHIP-8 & 3D FPS.\n\n" +
                    "Would you like to pick an external emulator executable (e.g. RetroArch / Snes9x / Gens) for " + entry.PlatformShort + " ROMs?",
                    "External Console Core", MessageBoxButtons.YesNo, MessageBoxIcon.Information);
                if (dr != DialogResult.Yes) return;
                using (OpenFileDialog ofd = new OpenFileDialog { Filter = "Emulator Executable|*.exe" })
                {
                    if (ofd.ShowDialog() != DialogResult.OK) return;
                    exe = ofd.FileName;
                    AppConfig.Set(key, exe);
                }
            }
            try { Process.Start(exe, "\"" + entry.FilePath + "\""); }
            catch (Exception ex) { MessageBox.Show("Could not launch external emulator:\n" + ex.Message); }
        }

        private void ExitPlayerToLibrary()
        {
            _paused = true;
            _frameTimer.Stop();
            SaveBatteryRamIfAny();
            if (_fullscreen) { _fullscreen = false; if (_toggleFullscreen != null) _toggleFullscreen(false); }
            _playerView.Visible = false;
            _libraryView.Visible = true;
            _gridCanvas.Invalidate();
            _detailPanel.Invalidate();
        }

        private string GetSramPath(RomEntry e)
        {
            string safe = e.DisplayTitle;
            foreach (char c in Path.GetInvalidFileNameChars()) safe = safe.Replace(c, '_');
            return Path.Combine(AppPaths.SavesDir, safe + "_" + e.PlatformShort + ".srm");
        }

        private void SaveBatteryRamIfAny()
        {
            if (_core == null || _playingEntry == null) return;
            try
            {
                byte[] ram = _core.GetBatteryRam();
                if (ram != null && ram.Length > 0)
                    File.WriteAllBytes(GetSramPath(_playingEntry), ram);
            }
            catch { }
        }

        private string GetStatePath()
        {
            string safe = _playingEntry != null ? _playingEntry.DisplayTitle : "game";
            foreach (char c in Path.GetInvalidFileNameChars()) safe = safe.Replace(c, '_');
            return Path.Combine(AppPaths.SavesDir, safe + "_slot" + _saveSlot + ".state");
        }

        private void DoSaveState()
        {
            if (_core == null) return;
            byte[] st = _core.SaveState();
            if (st == null) { MessageBox.Show("Save states supported for Sega Genesis/MD, SMS/GG, NES, and Game Boy."); return; }
            File.WriteAllBytes(GetStatePath(), st);
            SaveBatteryRamIfAny();
            _hudLbl.Text = "  Saved Slot " + _saveSlot + " -> " + Path.GetFileName(GetStatePath());
        }

        private void DoLoadState()
        {
            if (_core == null) return;
            string p = GetStatePath();
            if (!File.Exists(p)) { MessageBox.Show("Slot " + _saveSlot + " is empty."); return; }
            if (_core.LoadState(File.ReadAllBytes(p)))
                _hudLbl.Text = "  Loaded Slot " + _saveSlot + " <- " + Path.GetFileName(p);
        }

        private void UpdateHud()
        {
            if (_core == null || _playingEntry == null) return;
            _hudLbl.Text = string.Format("  {0}  |  {1}  |  {2} FPS  |  Slot {3}  |  WASD/Arrows + Z(A) X(B) C(C/Sel) Enter(Start)",
                _playingEntry.DisplayTitle, _core.CoreDetails, _fpsMeasured, _saveSlot);
        }

        private void OnFrameTick(object sender, EventArgs e)
        {
            if (_paused || _core == null || _bmp == null) return;
            bool padConn;
            int usbMask = UsbGamepad.Poll(0, out padConn);
            int joy = _keyMask | _touchMask | usbMask;
            if (_turboA && (_frameCounter & 2) == 0) joy |= UsbGamepad.BTN_A;

            int steps = _fast2x ? 2 : 1;
            for (int s = 0; s < steps; s++)
            {
                bool wantAudio = !_muted && s == steps - 1 && _audio != null && _audio.IsOpen;
                _core.StepFrame(joy, wantAudio ? _audioBuf : null, wantAudio ? 368 : 0);
                if (wantAudio) _audio.WriteSamples(_audioBuf, 368);
            }

            BitmapData bd = _bmp.LockBits(new Rectangle(0, 0, _bmp.Width, _bmp.Height), ImageLockMode.WriteOnly, PixelFormat.Format32bppArgb);
            uint[] fb = _core.Framebuffer;
            Buffer.BlockCopy(fb, 0, _signedFb, 0, fb.Length * 4);
            Marshal.Copy(_signedFb, 0, bd.Scan0, _signedFb.Length);
            _bmp.UnlockBits(bd);
            _viewport.Invalidate();

            _frameCounter++;
            double sec = (DateTime.UtcNow - _fpsStamp).TotalSeconds;
            if (sec >= 1.0)
            {
                _fpsMeasured = (int)Math.Round(_frameCounter / sec);
                _frameCounter = 0;
                _fpsStamp = DateTime.UtcNow;
                UpdateHud();
            }
        }

        private void PaintViewport(object sender, PaintEventArgs e)
        {
            if (_bmp == null) return;
            Graphics g = e.Graphics;
            g.InterpolationMode = InterpolationMode.NearestNeighbor;
            g.PixelOffsetMode = PixelOffsetMode.Half;
            float aspect = (float)_bmp.Width / Math.Max(1, _bmp.Height);
            int vw = _viewport.Width, vh = _viewport.Height;
            int dw = vw, dh = (int)(vw / aspect);
            if (dh > vh) { dh = vh; dw = (int)(vh * aspect); }
            Rectangle dst = new Rectangle((vw - dw) / 2, (vh - dh) / 2, Math.Max(1, dw), Math.Max(1, dh));
            g.DrawImage(_bmp, dst);

            if (_crtScanlines)
            {
                using (Pen sp = new Pen(Color.FromArgb(65, 0, 0, 0), 1f))
                {
                    for (int y = dst.Y; y < dst.Bottom; y += 3)
                        g.DrawLine(sp, dst.X, y, dst.Right, y);
                }
            }
        }

        private void LayoutGamepad()
        {
            _padButtons.Clear();
            int w = Math.Max(420, _padPanel.Width), h = _padPanel.Height;
            int dpadCx = 122, dpadCy = h / 2;
            int sz = 56;
            _padButtons.Add(new PadButtonInfo { Rect = new Rectangle(dpadCx - sz / 2, dpadCy - sz - 22, sz, sz), Mask = UsbGamepad.BTN_UP, Label = "UP", Color = Theme.Accent });
            _padButtons.Add(new PadButtonInfo { Rect = new Rectangle(dpadCx - sz / 2, dpadCy + 22, sz, sz), Mask = UsbGamepad.BTN_DOWN, Label = "DN", Color = Theme.Accent });
            _padButtons.Add(new PadButtonInfo { Rect = new Rectangle(dpadCx - sz - 22, dpadCy - sz / 2, sz, sz), Mask = UsbGamepad.BTN_LEFT, Label = "LT", Color = Theme.Accent });
            _padButtons.Add(new PadButtonInfo { Rect = new Rectangle(dpadCx + 22, dpadCy - sz / 2, sz, sz), Mask = UsbGamepad.BTN_RIGHT, Label = "RT", Color = Theme.Accent });

            int midX = w / 2;
            _padButtons.Add(new PadButtonInfo { Rect = new Rectangle(midX - 96, h - 54, 86, 36), Mask = UsbGamepad.BTN_SELECT, Label = "SELECT", Color = Theme.Muted });
            _padButtons.Add(new PadButtonInfo { Rect = new Rectangle(midX + 10, h - 54, 86, 36), Mask = UsbGamepad.BTN_START, Label = "START", Color = Theme.Green });

            int abCx = Math.Max(midX + 160, w - 165);
            _padButtons.Add(new PadButtonInfo { Rect = new Rectangle(abCx - 86, dpadCy + 4, 66, 66), Mask = UsbGamepad.BTN_B, Label = "B", Color = Theme.Amber, Round = true });
            _padButtons.Add(new PadButtonInfo { Rect = new Rectangle(abCx - 6, dpadCy - 16, 68, 68), Mask = UsbGamepad.BTN_A, Label = "A", Color = Theme.Pink, Round = true });
            _padButtons.Add(new PadButtonInfo { Rect = new Rectangle(abCx + 72, dpadCy - 46, 66, 66), Mask = UsbGamepad.BTN_SELECT, Label = "C", Color = Theme.Accent, Round = true });
            _padButtons.Add(new PadButtonInfo { Rect = new Rectangle(abCx - 80, dpadCy - 72, 62, 40), Mask = 0, Label = "TURBO", Color = Theme.Accent2, IsTurboA = true });
        }

        private void PaintGamepad(object sender, PaintEventArgs e)
        {
            Graphics g = e.Graphics;
            g.SmoothingMode = SmoothingMode.AntiAlias;
            WallpaperManager.DrawSharpWallpaper(g, _padPanel);
            using (SolidBrush dim = new SolidBrush(Color.FromArgb(145, 8, 12, 24)))
                g.FillRectangle(dim, _padPanel.ClientRectangle);

            foreach (PadButtonInfo b in _padButtons)
            {
                bool active = b.IsTurboA ? _turboA : (((_touchMask & b.Mask) != 0) || ((_keyMask & b.Mask) != 0));
                float rad = b.Round ? b.Rect.Width / 2f : 14f;
                LiquidGlass.DrawGlassSurface(g, b.Rect, rad, b.Color, _padPanel, active, active, true);
                using (StringFormat sf = new StringFormat { Alignment = StringAlignment.Center, LineAlignment = StringAlignment.Center })
                    g.DrawString(b.Label, Theme.SubFont, Brushes.White, b.Rect, sf);
            }
        }

        private void PadMouseUpdate(object sender, MouseEventArgs e)
        {
            if (e.Button != MouseButtons.Left) return;
            int m = 0;
            bool turbo = false;
            foreach (PadButtonInfo b in _padButtons)
            {
                Rectangle hit = b.Rect;
                hit.Inflate(10, 10); // generous touch zone including D-pad diagonals!
                if (hit.Contains(e.Location))
                {
                    if (b.IsTurboA) turbo = true;
                    else m |= b.Mask;
                }
            }
            if (m != _touchMask || turbo != _turboA) { _touchMask = m; _turboA = turbo; _padPanel.Invalidate(); }
        }

        public override void OnActivated()
        {
            if (_playerView.Visible) { _paused = false; _frameTimer.Start(); }
            else ScanAndRefresh();
        }

        public override void OnDeactivated()
        {
            _paused = true;
            _frameTimer.Stop();
            SaveBatteryRamIfAny();
            _keyMask = 0;
            _touchMask = 0;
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
                case Keys.ShiftKey: case Keys.RShiftKey: case Keys.LShiftKey: case Keys.C: case Keys.L: return UsbGamepad.BTN_SELECT;
                default: return 0;
            }
        }

        public override bool HandleKeyDown(Keys key)
        {
            if (!_playerView.Visible) return false;
            int m = MapKey(key);
            if (m != 0) { _keyMask |= m; _padPanel.Invalidate(); return true; }
            return false;
        }

        public override bool HandleKeyUp(Keys key)
        {
            if (!_playerView.Visible) return false;
            int m = MapKey(key);
            if (m != 0) { _keyMask &= ~m; _padPanel.Invalidate(); return true; }
            return false;
        }

        protected override void Dispose(bool disposing)
        {
            if (disposing)
            {
                SaveBatteryRamIfAny();
                if (_frameTimer != null) _frameTimer.Dispose();
                if (_audio != null) _audio.Dispose();
                if (_bmp != null) _bmp.Dispose();
                foreach (Image im in _coverCache.Values) try { im.Dispose(); } catch { }
                _coverCache.Clear();
            }
            base.Dispose(disposing);
        }
    }
}
