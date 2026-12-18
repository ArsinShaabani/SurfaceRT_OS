using System;
using System.Collections.Generic;
using System.Drawing;
using System.Drawing.Drawing2D;
using System.IO;
using System.Windows.Forms;

namespace Surface2Hub
{
    // =========================================================================
    // 6. POLYPHONIC MUSIC SYNTH PIANO (Real PCM Synthesis + 4 Waveforms)
    // =========================================================================
    public class PianoSynthModule : HubModule
    {
        public override string ModuleId { get { return "piano"; } }
        public override string ModuleTitle { get { return "Synth Piano"; } }
        public override string ModuleIcon { get { return "P"; } }
        public override string ModuleDescription { get { return "Touch & Keyboard Synthesizer (Sine/Square/Saw/Triangle)"; } }
        public override Color ModuleAccent { get { return Color.FromArgb(20, 184, 166); } }

        private DoubleBufferedPanel _keysPanel;
        private int _waveform = 0; // 0=Sine, 1=Square, 2=Saw, 3=Triangle
        private int _octave = 4;
        private int _activeMidi = -1;
        private Label _infoLbl;
        private readonly List<PianoKey> _keys = new List<PianoKey>();

        private class PianoKey
        {
            public Rectangle Rect;
            public int Midi;
            public bool IsBlack;
            public string Label;
        }

        public PianoSynthModule()
        {
            FlowLayoutPanel top = new FlowLayoutPanel();
            top.Dock = DockStyle.Top;
            top.Height = 48;
            top.BackColor = Theme.Panel;
            top.Padding = new Padding(8);

            string[] waves = { "Sine", "Square", "Sawtooth", "Triangle" };
            for (int i = 0; i < waves.Length; i++)
            {
                int wi = i;
                Button wb = Theme.MakeButton(waves[i], ModuleAccent, 94, 32);
                wb.Click += delegate { _waveform = wi; UpdateInfo(); };
                top.Controls.Add(wb);
            }

            Button octDn = Theme.MakeButton("Octave -", Theme.Amber, 88, 32);
            octDn.Click += delegate { if (_octave > 2) _octave--; LayoutKeys(); UpdateInfo(); };
            Button octUp = Theme.MakeButton("Octave +", Theme.Green, 88, 32);
            octUp.Click += delegate { if (_octave < 6) _octave++; LayoutKeys(); UpdateInfo(); };

            Button demoBtn = Theme.MakePrimaryButton("Play Demo Riff", Theme.Accent2, 130, 32);
            demoBtn.Click += delegate { PlayDemoRiff(); };

            _infoLbl = Theme.MakeLabel("", Theme.SubFont, Theme.Text);
            _infoLbl.Padding = new Padding(12, 6, 0, 0);

            top.Controls.AddRange(new Control[] { octDn, octUp, demoBtn, _infoLbl });

            _keysPanel = new DoubleBufferedPanel();
            _keysPanel.Dock = DockStyle.Fill;
            _keysPanel.BackColor = Theme.Bg;
            _keysPanel.Resize += delegate { LayoutKeys(); };
            _keysPanel.Paint += PaintKeys;
            _keysPanel.MouseDown += OnKeyDownMouse;
            _keysPanel.MouseUp += delegate { _activeMidi = -1; _keysPanel.Invalidate(); };

            this.Controls.Add(_keysPanel);
            this.Controls.Add(top);
            LayoutKeys();
            UpdateInfo();
        }

        private void UpdateInfo()
        {
            string[] waves = { "Sine", "Square", "Sawtooth", "Triangle" };
            _infoLbl.Text = string.Format("Wave: {0}  |  Octave: C{1}–C{2}  |  Tap keys or use A..K on keyboard",
                waves[_waveform], _octave, _octave + 2);
        }

        private void LayoutKeys()
        {
            _keys.Clear();
            int w = Math.Max(400, _keysPanel.Width - 40);
            int h = Math.Max(200, _keysPanel.Height - 40);
            int whiteCount = 15; // 2 octaves + C
            int kw = w / whiteCount;
            int x0 = (_keysPanel.Width - kw * whiteCount) / 2;
            int y0 = 20;

            int[] whiteOffsets = { 0, 2, 4, 5, 7, 9, 11 };
            string[] whiteNames = { "C", "D", "E", "F", "G", "A", "B" };
            int baseMidi = (_octave + 1) * 12;

            for (int i = 0; i < whiteCount; i++)
            {
                int oct = i / 7;
                int note = i % 7;
                int midi = baseMidi + oct * 12 + whiteOffsets[note];
                _keys.Add(new PianoKey
                {
                    Rect = new Rectangle(x0 + i * kw, y0, kw - 2, h),
                    Midi = midi,
                    IsBlack = false,
                    Label = whiteNames[note] + (_octave + oct)
                });
            }

            // Black keys overlay
            int bw = (int)(kw * 0.62);
            int bh = (int)(h * 0.60);
            for (int i = 0; i < whiteCount - 1; i++)
            {
                int note = i % 7;
                if (note == 2 || note == 6) continue; // no E# or B#
                int oct = i / 7;
                int midi = baseMidi + oct * 12 + whiteOffsets[note] + 1;
                _keys.Add(new PianoKey
                {
                    Rect = new Rectangle(x0 + (i + 1) * kw - bw / 2, y0, bw, bh),
                    Midi = midi,
                    IsBlack = true,
                    Label = "#"
                });
            }
            _keysPanel.Invalidate();
        }

        private void PaintKeys(object sender, PaintEventArgs e)
        {
            Graphics g = e.Graphics;
            foreach (PianoKey k in _keys)
            {
                if (k.IsBlack) continue;
                bool active = k.Midi == _activeMidi;
                g.FillRectangle(new SolidBrush(active ? Theme.Accent : Color.FromArgb(240, 244, 248)), k.Rect);
                g.DrawRectangle(new Pen(Color.FromArgb(40, 48, 66), 1.5f), k.Rect);
                g.DrawString(k.Label, Theme.BodyFont, Brushes.Black, k.Rect.X + 6, k.Rect.Bottom - 26);
            }
            foreach (PianoKey k in _keys)
            {
                if (!k.IsBlack) continue;
                bool active = k.Midi == _activeMidi;
                g.FillRectangle(new SolidBrush(active ? Theme.Pink : Color.FromArgb(20, 24, 34)), k.Rect);
                g.DrawRectangle(Pens.Black, k.Rect);
            }
        }

        private void OnKeyDownMouse(object sender, MouseEventArgs e)
        {
            // Check black keys first (on top)
            for (int i = _keys.Count - 1; i >= 0; i--)
            {
                if (_keys[i].Rect.Contains(e.Location))
                {
                    PlayNote(_keys[i].Midi, 260);
                    return;
                }
            }
        }

        private void PlayNote(int midi, int ms)
        {
            _activeMidi = midi;
            _keysPanel.Invalidate();
            double freq = 440.0 * Math.Pow(2.0, (midi - 69) / 12.0);
            int wf = _waveform;
            System.Threading.ThreadPool.QueueUserWorkItem(delegate
            {
                try
                {
                    int sr = 22050;
                    int count = Math.Max(256, sr * ms / 1000);
                    short[] pcm = new short[count];
                    for (int i = 0; i < count; i++)
                    {
                        double ph = (i * freq / sr) % 1.0;
                        double v = 0;
                        if (wf == 0) v = Math.Sin(2.0 * Math.PI * ph);
                        else if (wf == 1) v = ph < 0.5 ? 0.7 : -0.7;
                        else if (wf == 2) v = (2.0 * ph - 1.0) * 0.7;
                        else v = (Math.Abs(4.0 * ph - 2.0) - 1.0) * 0.85;
                        double env = Math.Exp(-3.5 * i / count);
                        if (i < 150) env *= (i / 150.0);
                        pcm[i] = (short)(v * env * 24000.0);
                    }
                    using (WaveOutEngine w = new WaveOutEngine(sr, count))
                    {
                        if (w.IsOpen) { w.WriteSamples(pcm, count); System.Threading.Thread.Sleep(ms + 40); }
                    }
                }
                catch { }
            });
        }

        private void PlayDemoRiff()
        {
            int[] notes = { 60, 64, 67, 72, 71, 67, 64, 60 };
            System.Threading.ThreadPool.QueueUserWorkItem(delegate
            {
                foreach (int n in notes)
                {
                    try { this.BeginInvoke((Action)delegate { PlayNote(n, 200); }); } catch { }
                    System.Threading.Thread.Sleep(180);
                }
            });
        }

        public override bool HandleKeyDown(Keys key)
        {
            int baseMidi = (_octave + 1) * 12;
            int off = -1;
            switch (key)
            {
                case Keys.A: off = 0; break; case Keys.W: off = 1; break; case Keys.S: off = 2; break;
                case Keys.E: off = 3; break; case Keys.D: off = 4; break; case Keys.F: off = 5; break;
                case Keys.T: off = 6; break; case Keys.G: off = 7; break; case Keys.Y: off = 8; break;
                case Keys.H: off = 9; break; case Keys.U: off = 10; break; case Keys.J: off = 11; break;
                case Keys.K: off = 12; break;
            }
            if (off >= 0) { PlayNote(baseMidi + off, 240); return true; }
            return false;
        }
    }

    // =========================================================================
    // 7. TOUCH SKETCH & WHITEBOARD PAD (Draw & Save PNG)
    // =========================================================================
    public class SketchPadModule : HubModule
    {
        public override string ModuleId { get { return "sketch"; } }
        public override string ModuleTitle { get { return "Touch Sketch Pad"; } }
        public override string ModuleIcon { get { return "S"; } }
        public override string ModuleDescription { get { return "Finger/Pen Whiteboard, Drawing & Save PNG"; } }
        public override Color ModuleAccent { get { return Color.FromArgb(249, 115, 22); } }

        private DoubleBufferedPanel _canvas;
        private Bitmap _bmp;
        private Color _penColor = Color.FromArgb(56, 189, 248);
        private float _penWidth = 5f;
        private bool _drawing = false;
        private Point _lastPt;

        public SketchPadModule()
        {
            FlowLayoutPanel top = new FlowLayoutPanel();
            top.Dock = DockStyle.Top;
            top.Height = 48;
            top.BackColor = Theme.Panel;
            top.Padding = new Padding(6);

            Color[] swatches = { Color.White, Theme.Accent, Theme.Green, Theme.Amber, Theme.Pink, Theme.Red, Theme.Accent2, Color.Black };
            foreach (Color c in swatches)
            {
                Color cc = c;
                Button sb = new Button { Width = 32, Height = 32, BackColor = cc, FlatStyle = FlatStyle.Flat };
                sb.FlatAppearance.BorderColor = Theme.Border;
                sb.Click += delegate { _penColor = cc; };
                top.Controls.Add(sb);
            }

            int[] sizes = { 3, 6, 12, 24 };
            foreach (int sz in sizes)
            {
                int s = sz;
                Button b = Theme.MakeButton(s + "px", Theme.Muted, 54, 32);
                b.Click += delegate { _penWidth = s; };
                top.Controls.Add(b);
            }

            Button clrBtn = Theme.MakeButton("Clear", Theme.Red, 72, 32);
            clrBtn.Click += delegate { ClearCanvas(); };
            Button saveBtn = Theme.MakePrimaryButton("Save PNG", Theme.Green, 98, 32);
            saveBtn.Click += delegate { SavePng(); };

            top.Controls.AddRange(new Control[] { clrBtn, saveBtn });

            _canvas = new DoubleBufferedPanel();
            _canvas.Dock = DockStyle.Fill;
            _canvas.BackColor = Color.FromArgb(18, 22, 30);
            _canvas.Resize += delegate { EnsureBitmap(); };
            _canvas.Paint += delegate(object s, PaintEventArgs e) { if (_bmp != null) e.Graphics.DrawImageUnscaled(_bmp, 0, 0); };
            _canvas.MouseDown += delegate(object s, MouseEventArgs e) { EnsureBitmap(); _drawing = true; _lastPt = e.Location; };
            _canvas.MouseMove += delegate(object s, MouseEventArgs e)
            {
                if (!_drawing || _bmp == null) return;
                using (Graphics g = Graphics.FromImage(_bmp))
                using (Pen p = new Pen(_penColor, _penWidth) { StartCap = LineCap.Round, EndCap = LineCap.Round })
                {
                    g.SmoothingMode = SmoothingMode.AntiAlias;
                    g.DrawLine(p, _lastPt, e.Location);
                }
                _lastPt = e.Location;
                _canvas.Invalidate();
            };
            _canvas.MouseUp += delegate { _drawing = false; };

            this.Controls.Add(_canvas);
            this.Controls.Add(top);
        }

        private void EnsureBitmap()
        {
            if (_canvas.Width < 10 || _canvas.Height < 10) return;
            if (_bmp != null && _bmp.Width >= _canvas.Width && _bmp.Height >= _canvas.Height) return;
            Bitmap nb = new Bitmap(Math.Max(_canvas.Width, _bmp != null ? _bmp.Width : 1280),
                                   Math.Max(_canvas.Height, _bmp != null ? _bmp.Height : 720));
            using (Graphics g = Graphics.FromImage(nb))
            {
                g.Clear(Color.FromArgb(18, 22, 30));
                if (_bmp != null) g.DrawImageUnscaled(_bmp, 0, 0);
            }
            if (_bmp != null) _bmp.Dispose();
            _bmp = nb;
        }

        private void ClearCanvas()
        {
            EnsureBitmap();
            if (_bmp == null) return;
            using (Graphics g = Graphics.FromImage(_bmp)) g.Clear(Color.FromArgb(18, 22, 30));
            _canvas.Invalidate();
        }

        private void SavePng()
        {
            if (_bmp == null) return;
            string p = Path.Combine(AppPaths.NotesDir, "Sketch_" + DateTime.Now.ToString("yyyyMMdd_HHmmss") + ".png");
            _bmp.Save(p, System.Drawing.Imaging.ImageFormat.Png);
            MessageBox.Show("Saved drawing to:\n" + p, "Sketch Pad");
        }
    }

    // =========================================================================
    // 8. GALLERY, IMAGE VIEWER & CODE / NOTES EDITOR
    // =========================================================================
    public class EditorGalleryModule : HubModule
    {
        public override string ModuleId { get { return "editor"; } }
        public override string ModuleTitle { get { return "Editor & Gallery"; } }
        public override string ModuleIcon { get { return "E"; } }
        public override string ModuleDescription { get { return "Code/Notes Editor + Image Viewer & Touch Reader"; } }
        public override Color ModuleAccent { get { return Theme.Accent; } }

        private TabControl _tabs;
        private TextBox _editor;
        private Label _edPathLbl;
        private string _edFile = "";
        private PictureBox _picBox;
        private Label _imgLbl;
        private string[] _imgList = new string[0];
        private int _imgIdx = 0;

        public EditorGalleryModule()
        {
            _tabs = new TabControl { Dock = DockStyle.Fill, Font = Theme.SubFont };

            // Tab 1: Code & Notes Editor
            TabPage tpEd = new TabPage("Code & Notes Editor");
            tpEd.BackColor = Theme.Bg;

            FlowLayoutPanel edBar = new FlowLayoutPanel { Dock = DockStyle.Top, Height = 44, BackColor = Theme.Panel, Padding = new Padding(6) };
            Button newBtn = Theme.MakeButton("New", Theme.Accent, 68, 30);
            newBtn.Click += delegate { _edFile = ""; _editor.Clear(); _edPathLbl.Text = "Untitled"; };
            Button openBtn = Theme.MakeButton("Open...", Theme.Green, 82, 30);
            openBtn.Click += delegate { BrowseText(); };
            Button saveBtn = Theme.MakePrimaryButton("Save", Theme.Accent, 78, 30);
            saveBtn.Click += delegate { SaveText(); };
            Button zoomIn = Theme.MakeButton("A+", Theme.Muted, 44, 30);
            zoomIn.Click += delegate { _editor.Font = new Font("Consolas", Math.Min(28f, _editor.Font.Size + 2f)); };
            Button zoomOut = Theme.MakeButton("A-", Theme.Muted, 44, 30);
            zoomOut.Click += delegate { _editor.Font = new Font("Consolas", Math.Max(8f, _editor.Font.Size - 2f)); };
            _edPathLbl = Theme.MakeLabel("Ready — Open any text/code file or write notes", Theme.BodyFont, Theme.Muted);
            _edPathLbl.Padding = new Padding(8, 6, 0, 0);
            edBar.Controls.AddRange(new Control[] { newBtn, openBtn, saveBtn, zoomIn, zoomOut, _edPathLbl });

            _editor = new TextBox
            {
                Dock = DockStyle.Fill,
                Multiline = true,
                AcceptsTab = true,
                ScrollBars = ScrollBars.Both,
                WordWrap = false,
                BackColor = Theme.Bg,
                ForeColor = Theme.Text,
                Font = new Font("Consolas", 11f)
            };
            tpEd.Controls.Add(_editor);
            tpEd.Controls.Add(edBar);

            // Tab 2: Image Gallery & Reader
            TabPage tpGal = new TabPage("Image Gallery");
            tpGal.BackColor = Color.Black;

            FlowLayoutPanel gBar = new FlowLayoutPanel { Dock = DockStyle.Top, Height = 44, BackColor = Theme.Panel, Padding = new Padding(6) };
            Button openImg = Theme.MakePrimaryButton("Open Image...", Theme.Accent, 118, 30);
            openImg.Click += delegate { BrowseImage(); };
            Button prevBtn = Theme.MakeButton("< Prev", Theme.Green, 78, 30);
            prevBtn.Click += delegate { StepImage(-1); };
            Button nextBtn = Theme.MakeButton("Next >", Theme.Green, 78, 30);
            nextBtn.Click += delegate { StepImage(1); };
            _imgLbl = Theme.MakeLabel("No image loaded", Theme.BodyFont, Theme.Muted);
            _imgLbl.Padding = new Padding(8, 6, 0, 0);
            gBar.Controls.AddRange(new Control[] { openImg, prevBtn, nextBtn, _imgLbl });

            _picBox = new PictureBox { Dock = DockStyle.Fill, SizeMode = PictureBoxSizeMode.Zoom, BackColor = Color.Black };
            tpGal.Controls.Add(_picBox);
            tpGal.Controls.Add(gBar);

            _tabs.TabPages.Add(tpEd);
            _tabs.TabPages.Add(tpGal);
            this.Controls.Add(_tabs);
        }

        public void OpenFile(string path)
        {
            if (string.IsNullOrEmpty(path) || !File.Exists(path)) return;
            string ext = Path.GetExtension(path).ToLowerInvariant();
            if (ext == ".png" || ext == ".jpg" || ext == ".jpeg" || ext == ".bmp" || ext == ".gif")
            {
                LoadImagePath(path);
                _tabs.SelectedIndex = 1;
            }
            else
            {
                _edFile = path;
                _editor.Text = File.ReadAllText(path);
                _edPathLbl.Text = path;
                _tabs.SelectedIndex = 0;
            }
        }

        private void BrowseText()
        {
            using (OpenFileDialog ofd = new OpenFileDialog { InitialDirectory = AppPaths.NotesDir })
            {
                if (ofd.ShowDialog() == DialogResult.OK) OpenFile(ofd.FileName);
            }
        }

        private void SaveText()
        {
            if (string.IsNullOrEmpty(_edFile))
            {
                using (SaveFileDialog sfd = new SaveFileDialog { InitialDirectory = AppPaths.NotesDir, Filter = "Text/Code|*.txt;*.cs;*.py;*.md;*.cmd|All|*.*" })
                {
                    if (sfd.ShowDialog() != DialogResult.OK) return;
                    _edFile = sfd.FileName;
                }
            }
            File.WriteAllText(_edFile, _editor.Text);
            _edPathLbl.Text = "Saved: " + _edFile;
        }

        private void BrowseImage()
        {
            using (OpenFileDialog ofd = new OpenFileDialog { Filter = "Images|*.png;*.jpg;*.jpeg;*.bmp;*.gif" })
            {
                if (ofd.ShowDialog() == DialogResult.OK) LoadImagePath(ofd.FileName);
            }
        }

        private void LoadImagePath(string path)
        {
            try
            {
                string dir = Path.GetDirectoryName(path);
                List<string> imgs = new List<string>();
                foreach (string f in Directory.GetFiles(dir))
                {
                    string e = Path.GetExtension(f).ToLowerInvariant();
                    if (e == ".png" || e == ".jpg" || e == ".jpeg" || e == ".bmp" || e == ".gif") imgs.Add(f);
                }
                _imgList = imgs.ToArray();
                _imgIdx = Math.Max(0, Array.IndexOf(_imgList, path));
                ShowImageAt(_imgIdx);
            }
            catch (Exception ex) { MessageBox.Show(ex.Message); }
        }

        private void StepImage(int delta)
        {
            if (_imgList.Length == 0) return;
            _imgIdx = (_imgIdx + delta + _imgList.Length) % _imgList.Length;
            ShowImageAt(_imgIdx);
        }

        private void ShowImageAt(int idx)
        {
            if (idx < 0 || idx >= _imgList.Length) return;
            if (_picBox.Image != null) { _picBox.Image.Dispose(); _picBox.Image = null; }
            using (FileStream fs = new FileStream(_imgList[idx], FileMode.Open, FileAccess.Read))
                _picBox.Image = Image.FromStream(fs);
            _imgLbl.Text = string.Format("({0}/{1}) {2}", idx + 1, _imgList.Length, Path.GetFileName(_imgList[idx]));
        }
    }

    // =========================================================================
    // 9. SMART DESK NIGHT CLOCK, POMODORO TIMER & STOPWATCH
    // =========================================================================
    public class DeskClockModule : HubModule
    {
        public override string ModuleId { get { return "clock"; } }
        public override string ModuleTitle { get { return "Desk Clock"; } }
        public override string ModuleIcon { get { return "C"; } }
        public override string ModuleDescription { get { return "Fullscreen Smart Desk Clock, Pomodoro & Stopwatch"; } }
        public override Color ModuleAccent { get { return Color.FromArgb(250, 204, 21); } }

        private Label _bigTime;
        private Label _bigDate;
        private Label _timerLbl;
        private System.Windows.Forms.Timer _tick;
        private int _pomoSec = 25 * 60;
        private bool _pomoRun = false;
        private int _swSec = 0;
        private bool _swRun = false;
        private bool _fs = false;
        private Action<bool> _toggleFs;

        public DeskClockModule(Action<bool> toggleFs)
        {
            _toggleFs = toggleFs;

            FlowLayoutPanel top = new FlowLayoutPanel { Dock = DockStyle.Top, Height = 48, BackColor = Theme.Panel, Padding = new Padding(8) };
            Button pomoBtn = Theme.MakePrimaryButton("Pomodoro 25m", Theme.Pink, 130, 32);
            pomoBtn.Click += delegate { _swRun = false; _pomoSec = 25 * 60; _pomoRun = !_pomoRun; };
            Button brkBtn = Theme.MakeButton("Break 5m", Theme.Green, 96, 32);
            brkBtn.Click += delegate { _swRun = false; _pomoSec = 5 * 60; _pomoRun = true; };
            Button swBtn = Theme.MakeButton("Stopwatch", Theme.Accent, 102, 32);
            swBtn.Click += delegate { _pomoRun = false; _swRun = !_swRun; };
            Button rstBtn = Theme.MakeButton("Reset", Theme.Muted, 74, 32);
            rstBtn.Click += delegate { _pomoRun = false; _swRun = false; _pomoSec = 25 * 60; _swSec = 0; };
            Button fsBtn = Theme.MakeButton("Fullscreen Clock", Theme.Amber, 136, 32);
            fsBtn.Click += delegate { _fs = !_fs; if (_toggleFs != null) _toggleFs(_fs); };
            top.Controls.AddRange(new Control[] { pomoBtn, brkBtn, swBtn, rstBtn, fsBtn });

            Panel center = new Panel { Dock = DockStyle.Fill, BackColor = Color.FromArgb(8, 10, 16) };

            _bigTime = new Label
            {
                Dock = DockStyle.Top,
                Height = 220,
                TextAlign = ContentAlignment.BottomCenter,
                Font = new Font("Segoe UI", 96f, FontStyle.Bold),
                ForeColor = Theme.Accent,
                Text = DateTime.Now.ToString("HH:mm:ss")
            };

            _bigDate = new Label
            {
                Dock = DockStyle.Top,
                Height = 56,
                TextAlign = ContentAlignment.TopCenter,
                Font = new Font("Segoe UI", 22f, FontStyle.Regular),
                ForeColor = Theme.Muted,
                Text = DateTime.Now.ToString("dddd, dd MMMM yyyy")
            };

            _timerLbl = new Label
            {
                Dock = DockStyle.Top,
                Height = 80,
                TextAlign = ContentAlignment.MiddleCenter,
                Font = new Font("Consolas", 28f, FontStyle.Bold),
                ForeColor = Theme.Green,
                Text = "Pomodoro: 25:00  |  Stopwatch: 00:00"
            };

            center.Controls.Add(_timerLbl);
            center.Controls.Add(_bigDate);
            center.Controls.Add(_bigTime);

            this.Controls.Add(center);
            this.Controls.Add(top);

            _tick = new System.Windows.Forms.Timer { Interval = 1000 };
            _tick.Tick += delegate
            {
                _bigTime.Text = DateTime.Now.ToString("HH:mm:ss");
                _bigDate.Text = DateTime.Now.ToString("dddd, dd MMMM yyyy");
                if (_pomoRun && _pomoSec > 0)
                {
                    _pomoSec--;
                    if (_pomoSec == 0) { _pomoRun = false; WaveOutEngine.PlayToneAsync(880, 600, 0.5); }
                }
                if (_swRun) _swSec++;
                _timerLbl.Text = string.Format("Pomodoro: {0:00}:{1:00}{2}   |   Stopwatch: {3:00}:{4:00}{5}",
                    _pomoSec / 60, _pomoSec % 60, _pomoRun ? " [RUN]" : "",
                    _swSec / 60, _swSec % 60, _swRun ? " [RUN]" : "");
            };
            _tick.Start();
        }
    }

    // =========================================================================
    // 10. TOUCHSCREEN TESTER & CALIBRATOR + SCIENTIFIC CALCULATOR
    // =========================================================================
    public class TouchCalcModule : HubModule
    {
        public override string ModuleId { get { return "touchcalc"; } }
        public override string ModuleTitle { get { return "Touch & Calc"; } }
        public override string ModuleIcon { get { return "T"; } }
        public override string ModuleDescription { get { return "Touchscreen Test/Calibrate + Scientific Calculator"; } }
        public override Color ModuleAccent { get { return Theme.Red; } }

        private DoubleBufferedPanel _touchPad;
        private readonly List<Point> _trail = new List<Point>();
        private Label _touchStat;
        private TextBox _calcDisp;
        private double _acc = 0;
        private string _op = "";
        private bool _fresh = true;

        public TouchCalcModule()
        {
            TabControl tabs = new TabControl { Dock = DockStyle.Fill, Font = Theme.SubFont };

            // Tab 1: Touchscreen Test & Calibration
            TabPage tpTouch = new TabPage("Touchscreen Tester");
            tpTouch.BackColor = Theme.Bg;
            FlowLayoutPanel tb = new FlowLayoutPanel { Dock = DockStyle.Top, Height = 44, BackColor = Theme.Panel, Padding = new Padding(6) };
            Button clr = Theme.MakeButton("Clear Trail", Theme.Accent, 100, 30);
            clr.Click += delegate { _trail.Clear(); _touchPad.Invalidate(); };
            Button winCal = Theme.MakePrimaryButton("Windows Touch Calibration", Theme.Green, 210, 30);
            winCal.Click += delegate { try { System.Diagnostics.Process.Start("tabcal.exe"); } catch (Exception ex) { MessageBox.Show(ex.Message); } };
            _touchStat = Theme.MakeLabel("Touch anywhere below to verify coordinates & smoothness", Theme.BodyFont, Theme.Muted);
            _touchStat.Padding = new Padding(10, 6, 0, 0);
            tb.Controls.AddRange(new Control[] { clr, winCal, _touchStat });

            _touchPad = new DoubleBufferedPanel { Dock = DockStyle.Fill, BackColor = Color.FromArgb(12, 16, 24) };
            _touchPad.Paint += PaintTouchPad;
            _touchPad.MouseMove += delegate(object s, MouseEventArgs e)
            {
                if (e.Button != MouseButtons.Left) return;
                _trail.Add(e.Location);
                if (_trail.Count > 400) _trail.RemoveAt(0);
                _touchStat.Text = string.Format("Touch X={0} Y={1}  (Normalized {2:0.00}, {3:0.00})",
                    e.X, e.Y, (double)e.X / Math.Max(1, _touchPad.Width), (double)e.Y / Math.Max(1, _touchPad.Height));
                _touchPad.Invalidate();
            };
            _touchPad.MouseDown += delegate(object s, MouseEventArgs e)
            {
                _trail.Add(e.Location);
                WaveOutEngine.PlayToneAsync(740, 25, 0.15);
                _touchPad.Invalidate();
            };
            tpTouch.Controls.Add(_touchPad);
            tpTouch.Controls.Add(tb);

            // Tab 2: Touch Scientific Calculator
            TabPage tpCalc = new TabPage("Calculator");
            tpCalc.BackColor = Theme.Bg;
            tpCalc.Padding = new Padding(16);

            _calcDisp = new TextBox
            {
                Dock = DockStyle.Top,
                Height = 64,
                Text = "0",
                ReadOnly = true,
                TextAlign = HorizontalAlignment.Right,
                BackColor = Theme.Panel,
                ForeColor = Theme.Accent,
                Font = new Font("Consolas", 30f, FontStyle.Bold),
                BorderStyle = BorderStyle.FixedSingle
            };

            TableLayoutPanel keys = new TableLayoutPanel { Dock = DockStyle.Fill, ColumnCount = 5, RowCount = 5, Padding = new Padding(0, 12, 0, 0) };
            for (int c = 0; c < 5; c++) keys.ColumnStyles.Add(new ColumnStyle(SizeType.Percent, 20f));
            for (int r = 0; r < 5; r++) keys.RowStyles.Add(new RowStyle(SizeType.Percent, 20f));

            string[] btns = {
                "sin", "cos", "tan", "sqrt", "C",
                "7",   "8",   "9",   "/",    "x^2",
                "4",   "5",   "6",   "*",    "1/x",
                "1",   "2",   "3",   "-",    "pi",
                "0",   ".",   "+/-", "+",    "="
            };
            for (int i = 0; i < btns.Length; i++)
            {
                string lbl = btns[i];
                Color col = (lbl == "=") ? Theme.Green : (lbl == "C" ? Theme.Red : (char.IsDigit(lbl[0]) ? Theme.Accent : Theme.Accent2));
                Button b = Theme.MakeButton(lbl, col, 80, 50);
                b.Dock = DockStyle.Fill;
                b.Margin = new Padding(5);
                b.Font = new Font("Segoe UI", 14f, FontStyle.Bold);
                b.Click += delegate { CalcPress(lbl); };
                keys.Controls.Add(b, i % 5, i / 5);
            }

            tpCalc.Controls.Add(keys);
            tpCalc.Controls.Add(_calcDisp);

            tabs.TabPages.Add(tpTouch);
            tabs.TabPages.Add(tpCalc);
            this.Controls.Add(tabs);
        }

        private void PaintTouchPad(object sender, PaintEventArgs e)
        {
            Graphics g = e.Graphics;
            g.SmoothingMode = SmoothingMode.AntiAlias;
            int w = _touchPad.Width, h = _touchPad.Height;
            Point[] targets = { new Point(40, 40), new Point(w - 40, 40), new Point(40, h - 40), new Point(w - 40, h - 40), new Point(w / 2, h / 2) };
            foreach (Point t in targets)
            {
                g.DrawEllipse(new Pen(Theme.Amber, 2f), t.X - 18, t.Y - 18, 36, 36);
                g.DrawLine(new Pen(Theme.Amber, 1.5f), t.X - 24, t.Y, t.X + 24, t.Y);
                g.DrawLine(new Pen(Theme.Amber, 1.5f), t.X, t.Y - 24, t.X, t.Y + 24);
            }
            if (_trail.Count > 1)
                g.DrawLines(new Pen(Theme.Accent, 4f), _trail.ToArray());
        }

        private void CalcPress(string k)
        {
            double cur = 0;
            double.TryParse(_calcDisp.Text, out cur);
            if (char.IsDigit(k[0]) || k == ".")
            {
                if (_fresh) { _calcDisp.Text = (k == ".") ? "0." : k; _fresh = false; }
                else if (k != "." || !_calcDisp.Text.Contains(".")) _calcDisp.Text += k;
                return;
            }
            if (k == "C") { _acc = 0; _op = ""; _calcDisp.Text = "0"; _fresh = true; return; }
            if (k == "pi") { _calcDisp.Text = Math.PI.ToString("G12"); _fresh = true; return; }
            if (k == "+/-") { _calcDisp.Text = (-cur).ToString("G12"); return; }
            if (k == "sqrt") { _calcDisp.Text = Math.Sqrt(Math.Max(0, cur)).ToString("G12"); _fresh = true; return; }
            if (k == "x^2") { _calcDisp.Text = (cur * cur).ToString("G12"); _fresh = true; return; }
            if (k == "1/x") { _calcDisp.Text = (cur != 0 ? 1.0 / cur : 0).ToString("G12"); _fresh = true; return; }
            if (k == "sin") { _calcDisp.Text = Math.Sin(cur * Math.PI / 180.0).ToString("G12"); _fresh = true; return; }
            if (k == "cos") { _calcDisp.Text = Math.Cos(cur * Math.PI / 180.0).ToString("G12"); _fresh = true; return; }
            if (k == "tan") { _calcDisp.Text = Math.Tan(cur * Math.PI / 180.0).ToString("G12"); _fresh = true; return; }

            if (_op != "" && !_fresh)
            {
                if (_op == "+") _acc += cur;
                else if (_op == "-") _acc -= cur;
                else if (_op == "*") _acc *= cur;
                else if (_op == "/") _acc = cur != 0 ? _acc / cur : 0;
                _calcDisp.Text = _acc.ToString("G12");
            }
            else _acc = cur;

            _op = (k == "=") ? "" : k;
            _fresh = true;
        }
    }
}
