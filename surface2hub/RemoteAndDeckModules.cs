using System;
using System.Collections.Generic;
using System.Drawing;
using System.Drawing.Drawing2D;
using System.IO;
using System.Net.Sockets;
using System.Text;
using System.Threading;
using System.Windows.Forms;

namespace Surface2Hub
{
    /// <summary>
    /// Shared lightweight TCP client for Surface2Hub_PCAgent (default port 8765).
    /// Supports 2nd Monitor JPEG frames, Touch/Mouse/Keyboard/Pen control,
    /// Stream Deck macros, Universal Clipboard sync, and live PC SensorPanel telemetry!
    /// </summary>
    public class PcAgentClient : IDisposable
    {
        private TcpClient _tcp;
        private NetworkStream _ns;
        private BinaryReader _br;
        private BinaryWriter _bw;
        private readonly object _txLock = new object();
        private volatile bool _running;
        private Thread _rxThread;

        public bool Connected { get { return _running && _tcp != null && _tcp.Connected; } }
        public string Host { get; private set; }
        public int Port { get; private set; }

        public event Action<Image> FrameReceived;
        public event Action<string> StatsReceived;
        public event Action<string> ClipboardReceived;
        public event Action<string> MonitorsReceived;
        public event Action<string> StatusChanged;

        public bool Connect(string host, int port, out string error)
        {
            error = "";
            Disconnect();
            try
            {
                Host = host;
                Port = port;
                _tcp = new TcpClient();
                _tcp.NoDelay = true;
                IAsyncResult ar = _tcp.BeginConnect(host, port, null, null);
                if (!ar.AsyncWaitHandle.WaitOne(2500, false) || !_tcp.Connected)
                {
                    error = "Connection timed out to " + host + ":" + port;
                    Disconnect();
                    return false;
                }
                _tcp.EndConnect(ar);
                _ns = _tcp.GetStream();
                _br = new BinaryReader(_ns, Encoding.UTF8);
                _bw = new BinaryWriter(_ns, Encoding.UTF8);
                _running = true;
                _rxThread = new Thread(RxLoop);
                _rxThread.IsBackground = true;
                _rxThread.Start();
                if (StatusChanged != null) StatusChanged("Connected to " + host + ":" + port);
                return true;
            }
            catch (Exception ex)
            {
                error = ex.Message;
                Disconnect();
                return false;
            }
        }

        public void Disconnect()
        {
            _running = false;
            try { if (_tcp != null) _tcp.Close(); } catch { }
            _tcp = null; _ns = null; _br = null; _bw = null;
            if (StatusChanged != null) StatusChanged("Disconnected");
        }

        public void SendCommand(string cmd)
        {
            if (!Connected) return;
            lock (_txLock)
            {
                try
                {
                    byte[] payload = Encoding.UTF8.GetBytes(cmd);
                    _bw.Write((byte)'C');
                    _bw.Write(payload.Length);
                    _bw.Write(payload);
                    _bw.Flush();
                }
                catch { Disconnect(); }
            }
        }

        private void RxLoop()
        {
            try
            {
                while (_running && _br != null)
                {
                    byte kind = _br.ReadByte();
                    int len = _br.ReadInt32();
                    if (len < 0 || len > 8 * 1024 * 1024) break;
                    byte[] data = _br.ReadBytes(len);
                    if (data.Length < len) break;

                    if (kind == (byte)'F') // JPEG screen frame
                    {
                        try
                        {
                            using (MemoryStream ms = new MemoryStream(data))
                            {
                                Image img = Image.FromStream(ms);
                                if (FrameReceived != null) FrameReceived(img);
                                else img.Dispose();
                            }
                        }
                        catch { }
                    }
                    else if (kind == (byte)'S') // Telemetry stats line
                    {
                        string s = Encoding.UTF8.GetString(data);
                        if (StatsReceived != null) StatsReceived(s);
                    }
                    else if (kind == (byte)'B') // Clipboard text from PC
                    {
                        string s = Encoding.UTF8.GetString(data);
                        if (ClipboardReceived != null) ClipboardReceived(s);
                    }
                    else if (kind == (byte)'M') // Monitor list from PC
                    {
                        string s = Encoding.UTF8.GetString(data);
                        if (MonitorsReceived != null) MonitorsReceived(s);
                    }
                }
            }
            catch { }
            Disconnect();
        }

        public void Dispose() { Disconnect(); }
    }

    // =========================================================================
    // 4. WIRELESS 2ND MONITOR, TOUCH REMOTE, WACOM PEN TABLET & CLIPBOARD SYNC
    // =========================================================================
    public class RemoteDisplayModule : HubModule
    {
        public override string ModuleId { get { return "remote"; } }
        public override string ModuleTitle { get { return "2nd Monitor & PC"; } }
        public override string ModuleIcon { get { return "M"; } }
        public override string ModuleDescription { get { return "Wireless 2nd Monitor, Touch Control, Pen Tablet & Clipboard"; } }
        public override Color ModuleAccent { get { return Theme.Accent; } }

        private readonly PcAgentClient _client;
        private TextBox _ipBox;
        private TextBox _portBox;
        private ComboBox _monBox;
        private Button _connBtn;
        private Button _streamBtn;
        private Button _modeBtn;
        private Button _qualBtn;
        private Button _fsBtn;
        private Label _infoLbl;
        private DoubleBufferedPanel _canvas;
        private Image _frame;
        private readonly object _frameLock = new object();
        private readonly List<int> _monIndices = new List<int>();
        private bool _updatingMonBox = false;
        private bool _streaming = false;
        private int _inputMode = 0; // 0=Touch Mouse, 1=Wacom Pen, 2=Trackpad (Relative)
        private bool _hdMode = false;
        private bool _fullscreen = false;
        private bool _dragging = false;
        private Point _lastTrackPt = Point.Empty;
        private Point _downPt = Point.Empty;
        private int _fpsCount = 0;
        private DateTime _fpsStamp = DateTime.UtcNow;
        private Action<bool> _toggleFs;

        public RemoteDisplayModule(PcAgentClient sharedClient, Action<bool> toggleFs)
        {
            _client = sharedClient;
            _toggleFs = toggleFs;

            FlowLayoutPanel top = new FlowLayoutPanel();
            top.Dock = DockStyle.Top;
            top.Height = 48;
            top.BackColor = Theme.Panel;
            top.Padding = new Padding(6);

            top.Controls.Add(Theme.MakeLabel("PC:", Theme.BodyFont, Theme.Muted));
            _ipBox = Theme.MakeTextBox(AppConfig.Get("pc_ip", "192.168.1.100"), 120);
            top.Controls.Add(_ipBox);

            _portBox = Theme.MakeTextBox(AppConfig.Get("pc_port", "8765"), 48);
            top.Controls.Add(_portBox);

            _connBtn = Theme.MakePrimaryButton("Connect", Theme.Green, 86, 32);
            _connBtn.Click += delegate { ToggleConnect(); };
            top.Controls.Add(_connBtn);

            _monBox = new ComboBox
            {
                Width = 175,
                DropDownStyle = ComboBoxStyle.DropDownList,
                BackColor = Theme.Bg,
                ForeColor = Theme.Text,
                Font = Theme.BodyFont
            };
            _monBox.Items.Add("Monitor 1 (Auto)");
            _monBox.SelectedIndex = 0;
            _monBox.SelectedIndexChanged += delegate
            {
                if (_updatingMonBox || !_client.Connected) return;
                if (_monBox.SelectedIndex >= 0 && _monBox.SelectedIndex < _monIndices.Count)
                    _client.SendCommand("SETMON:" + _monIndices[_monBox.SelectedIndex]);
            };
            top.Controls.Add(_monBox);

            _streamBtn = Theme.MakeButton("Stream: OFF", Theme.Accent, 96, 32);
            _streamBtn.Click += delegate
            {
                _streaming = !_streaming;
                _streamBtn.Text = _streaming ? "Stream: ON" : "Stream: OFF";
                SendStreamParams();
            };
            top.Controls.Add(_streamBtn);

            _qualBtn = Theme.MakeButton("Fast 45FPS", Theme.Green, 86, 32);
            _qualBtn.Click += delegate
            {
                _hdMode = !_hdMode;
                _qualBtn.Text = _hdMode ? "Crisp HD" : "Fast 45FPS";
                if (_streaming) SendStreamParams();
            };
            top.Controls.Add(_qualBtn);

            _modeBtn = Theme.MakeButton("Touch Mouse", Theme.Accent2, 108, 32);
            _modeBtn.Click += delegate
            {
                _inputMode = (_inputMode + 1) % 3;
                _modeBtn.Text = _inputMode == 0 ? "Touch Mouse" : (_inputMode == 1 ? "Wacom Pen" : "Trackpad");
                _canvas.Invalidate();
            };
            top.Controls.Add(_modeBtn);

            Button rclickBtn = Theme.MakeButton("R-Click", Theme.Amber, 72, 32);
            rclickBtn.Click += delegate { _client.SendCommand("RCLICK"); };
            top.Controls.Add(rclickBtn);

            Button clipPush = Theme.MakeButton("Clip ->", Theme.Green, 68, 32);
            clipPush.Click += delegate
            {
                try
                {
                    if (Clipboard.ContainsText())
                        _client.SendCommand("CLIP:" + Convert.ToBase64String(Encoding.UTF8.GetBytes(Clipboard.GetText())));
                }
                catch { }
            };
            top.Controls.Add(clipPush);

            Button clipPull = Theme.MakeButton("<- Clip", Theme.Accent, 68, 32);
            clipPull.Click += delegate { _client.SendCommand("GETCLIP"); };
            top.Controls.Add(clipPull);

            _fsBtn = Theme.MakeButton("Full", Theme.Pink, 60, 32);
            _fsBtn.Click += delegate
            {
                _fullscreen = !_fullscreen;
                _fsBtn.Text = _fullscreen ? "Exit" : "Full";
                if (_toggleFs != null) _toggleFs(_fullscreen);
            };
            top.Controls.Add(_fsBtn);

            _infoLbl = new Label();
            _infoLbl.Dock = DockStyle.Bottom;
            _infoLbl.Height = 26;
            _infoLbl.BackColor = Theme.Panel;
            _infoLbl.ForeColor = Theme.Muted;
            _infoLbl.Font = Theme.MonoFont;
            _infoLbl.TextAlign = ContentAlignment.MiddleLeft;
            _infoLbl.Text = "  Run Surface2Hub_PCAgent.exe on your PC, choose your Monitor, enter IP above & tap Connect!";

            _canvas = new DoubleBufferedPanel();
            _canvas.Dock = DockStyle.Fill;
            _canvas.BackColor = Color.FromArgb(10, 12, 18);
            _canvas.Paint += PaintCanvas;
            _canvas.MouseDown += OnCanvasDown;
            _canvas.MouseMove += OnCanvasMove;
            _canvas.MouseUp += OnCanvasUp;
            _canvas.MouseWheel += delegate(object s, MouseEventArgs e)
            {
                _client.SendCommand("WHEEL:" + e.Delta);
            };

            this.Controls.Add(_canvas);
            this.Controls.Add(_infoLbl);
            this.Controls.Add(top);

            _client.FrameReceived += OnFrameReceived;
            _client.StatusChanged += OnStatusChanged;
            _client.ClipboardReceived += OnClipboardReceived;
            _client.MonitorsReceived += OnMonitorsReceived;
        }

        private void SendStreamParams()
        {
            if (!_streaming) _client.SendCommand("STREAM:0");
            else _client.SendCommand(_hdMode ? "STREAM:1:78:1600" : "STREAM:1:62:1152");
        }

        private void OnMonitorsReceived(string payload)
        {
            if (this.IsDisposed) return;
            try
            {
                this.BeginInvoke((Action)delegate
                {
                    _updatingMonBox = true;
                    _monBox.Items.Clear();
                    _monIndices.Clear();
                    int activeIdx = 0;
                    foreach (string raw in payload.Split('\n'))
                    {
                        string line = raw.Trim();
                        if (line.Length == 0) continue;
                        string[] p = line.Split('|');
                        if (p.Length < 2) continue;
                        if (p[0] == "ACTIVE") { int.TryParse(p[1], out activeIdx); continue; }
                        int idx;
                        if (int.TryParse(p[0], out idx))
                        {
                            _monIndices.Add(idx);
                            _monBox.Items.Add(p[1]);
                        }
                    }
                    int sel = 0;
                    for (int i = 0; i < _monIndices.Count; i++)
                        if (_monIndices[i] == activeIdx) { sel = i; break; }
                    if (_monBox.Items.Count > 0) _monBox.SelectedIndex = sel;
                    _updatingMonBox = false;
                });
            }
            catch { }
        }

        private void ToggleConnect()
        {
            if (_client.Connected)
            {
                _streaming = false;
                _client.Disconnect();
                return;
            }
            string ip = _ipBox.Text.Trim();
            int port = 8765;
            int.TryParse(_portBox.Text.Trim(), out port);
            AppConfig.Set("pc_ip", ip);
            AppConfig.Set("pc_port", port.ToString());
            string err;
            if (_client.Connect(ip, port, out err))
            {
                _client.SendCommand("LISTMON");
                _streaming = true;
                _streamBtn.Text = "Stream: ON";
                SendStreamParams();
            }
            else
            {
                MessageBox.Show("Could not connect to PC Agent:\n" + err + "\n\nMake sure Surface2Hub_PCAgent.exe is running on your PC and Windows Firewall allows port " + port + ".", "PC Connection");
            }
        }

        private void OnStatusChanged(string msg)
        {
            if (this.IsDisposed) return;
            try
            {
                this.BeginInvoke((Action)delegate
                {
                    _infoLbl.Text = "  PC Agent: " + msg;
                    _connBtn.Text = _client.Connected ? "Disconnect" : "Connect PC";
                    _connBtn.BackColor = _client.Connected ? Theme.Red : Theme.Green;
                });
            }
            catch { }
        }

        private void OnClipboardReceived(string text)
        {
            if (this.IsDisposed) return;
            try
            {
                this.BeginInvoke((Action)delegate
                {
                    try { Clipboard.SetText(text); _infoLbl.Text = "  Clipboard synced from PC (" + text.Length + " chars)"; } catch { }
                });
            }
            catch { }
        }

        private void OnFrameReceived(Image img)
        {
            lock (_frameLock)
            {
                if (_frame != null) _frame.Dispose();
                _frame = img;
            }
            _fpsCount++;
            double sec = (DateTime.UtcNow - _fpsStamp).TotalSeconds;
            if (sec >= 1.0)
            {
                int fps = (int)(_fpsCount / sec);
                _fpsCount = 0;
                _fpsStamp = DateTime.UtcNow;
                try { this.BeginInvoke((Action)delegate { _infoLbl.Text = string.Format("  LIVE 2nd Monitor ({0}:{1}) | {2} FPS | Mode: {3}", _client.Host, _client.Port, fps, _inputMode == 0 ? "Touch Mouse" : (_inputMode == 1 ? "Wacom Pen" : "Trackpad")); }); }
                catch { }
            }
            if (!this.IsDisposed) _canvas.Invalidate();
        }

        private Rectangle GetVideoRect()
        {
            lock (_frameLock)
            {
                if (_frame == null) return _canvas.ClientRectangle;
                float aspect = (float)_frame.Width / Math.Max(1, _frame.Height);
                int cw = _canvas.Width, ch = _canvas.Height;
                int dw = cw, dh = (int)(cw / aspect);
                if (dh > ch) { dh = ch; dw = (int)(ch * aspect); }
                return new Rectangle((cw - dw) / 2, (ch - dh) / 2, Math.Max(1, dw), Math.Max(1, dh));
            }
        }

        private void PaintCanvas(object sender, PaintEventArgs e)
        {
            Graphics g = e.Graphics;
            lock (_frameLock)
            {
                if (_frame != null && _inputMode != 2)
                {
                    g.CompositingMode = CompositingMode.SourceCopy;
                    g.CompositingQuality = CompositingQuality.HighSpeed;
                    g.InterpolationMode = _hdMode ? InterpolationMode.Bilinear : InterpolationMode.Low;
                    g.DrawImage(_frame, GetVideoRect());
                    return;
                }
            }
            using (StringFormat sf = new StringFormat { Alignment = StringAlignment.Center, LineAlignment = StringAlignment.Center })
            using (SolidBrush sb = new SolidBrush(Theme.Muted))
            {
                if (_inputMode == 2)
                {
                    g.DrawString(
                        "WIRELESS PRECISION TRACKPAD MODE\n\n" +
                        "Slide finger anywhere to move PC cursor smoothly (zero video bandwidth!)\n" +
                        "Tap = Left Click   |   [R-Click] = Right Click   |   Mouse Wheel = Scroll",
                        Theme.SubFont, sb, _canvas.ClientRectangle, sf);
                }
                else
                {
                    g.DrawString(
                        "Wireless Multi-Monitor 2nd Display & Touch Control\n\n" +
                        "1. Run Surface2Hub_PCAgent.exe on your Windows PC\n" +
                        "2. Choose which Monitor to share (on PC or from the Monitor dropdown above!)\n" +
                        "3. Switch between Touch Mouse, Wacom Pen, or Wireless Trackpad anytime!",
                        Theme.SubFont, sb, _canvas.ClientRectangle, sf);
                }
            }
        }

        private void SendPointer(string action, Point pt)
        {
            if (!_client.Connected) return;
            Rectangle r = GetVideoRect();
            double nx = Math.Max(0.0, Math.Min(1.0, (double)(pt.X - r.X) / Math.Max(1, r.Width)));
            double ny = Math.Max(0.0, Math.Min(1.0, (double)(pt.Y - r.Y) / Math.Max(1, r.Height)));
            _client.SendCommand(string.Format(System.Globalization.CultureInfo.InvariantCulture, "{0}:{1:0.0000}:{2:0.0000}", action, nx, ny));
        }

        private void OnCanvasDown(object sender, MouseEventArgs e)
        {
            _dragging = true;
            _downPt = e.Location;
            _lastTrackPt = e.Location;
            if (_inputMode == 2) return;
            if (e.Button == MouseButtons.Right) SendPointer("RDOWN", e.Location);
            else SendPointer("MDOWN", e.Location);
        }

        private void OnCanvasMove(object sender, MouseEventArgs e)
        {
            if (_inputMode == 2)
            {
                if (!_dragging || !_client.Connected) return;
                int dx = (int)((e.X - _lastTrackPt.X) * 1.65);
                int dy = (int)((e.Y - _lastTrackPt.Y) * 1.65);
                _lastTrackPt = e.Location;
                if (dx != 0 || dy != 0) _client.SendCommand("MREL:" + dx + ":" + dy);
                return;
            }
            if (!_dragging && _inputMode != 1) return;
            SendPointer("MMOVE", e.Location);
        }

        private void OnCanvasUp(object sender, MouseEventArgs e)
        {
            if (!_dragging) return;
            _dragging = false;
            if (_inputMode == 2)
            {
                if (Math.Abs(e.X - _downPt.X) <= 6 && Math.Abs(e.Y - _downPt.Y) <= 6)
                    _client.SendCommand(e.Button == MouseButtons.Right ? "RCLICK" : "LCLICK");
                return;
            }
            if (e.Button == MouseButtons.Right) SendPointer("RUP", e.Location);
            else SendPointer("MUP", e.Location);
        }
    }

    // =========================================================================
    // 5. STREAM DECK + LIVE PC SENSORPANEL HUD + SMART DESK HUB
    // =========================================================================
    public class StreamDeckHudModule : HubModule
    {
        public override string ModuleId { get { return "deck"; } }
        public override string ModuleTitle { get { return "Stream Deck & HUD"; } }
        public override string ModuleIcon { get { return "D"; } }
        public override string ModuleDescription { get { return "Touch Stream Deck Macros + PC CPU/RAM SensorPanel + Clock"; } }
        public override Color ModuleAccent { get { return Theme.Accent2; } }

        private readonly PcAgentClient _client;
        private Label _clockLbl;
        private Label _dateLbl;
        private DoubleBufferedPanel _hudPanel;
        private double _cpuPct = 0, _ramPct = 0, _ramUsedGb = 0, _ramTotalGb = 0;
        private string _pcHost = "Not connected (Connect in 2nd Monitor tab)";
        private readonly Queue<double> _cpuHist = new Queue<double>();
        private System.Windows.Forms.Timer _timer;

        public StreamDeckHudModule(PcAgentClient sharedClient)
        {
            _client = sharedClient;
            _client.StatsReceived += OnStats;

            // Top Smart Desk Clock + PC SensorPanel HUD
            Panel topHud = new Panel();
            topHud.Dock = DockStyle.Top;
            topHud.Height = 195;
            topHud.BackColor = Theme.Panel;
            topHud.Padding = new Padding(14);

            Panel clockCard = new Panel();
            clockCard.Dock = DockStyle.Left;
            clockCard.Width = 290;
            clockCard.BackColor = Theme.Card;
            clockCard.Padding = new Padding(14);

            _clockLbl = new Label();
            _clockLbl.Text = DateTime.Now.ToString("HH:mm:ss");
            _clockLbl.Font = new Font("Segoe UI", 34f, FontStyle.Bold);
            _clockLbl.ForeColor = Theme.Accent;
            _clockLbl.Dock = DockStyle.Top;
            _clockLbl.Height = 68;

            _dateLbl = new Label();
            _dateLbl.Text = DateTime.Now.ToString("dddd, dd MMM yyyy");
            _dateLbl.Font = Theme.SubFont;
            _dateLbl.ForeColor = Theme.Muted;
            _dateLbl.Dock = DockStyle.Top;
            _dateLbl.Height = 28;

            Label batLbl = new Label();
            batLbl.Font = Theme.BodyFont;
            batLbl.ForeColor = Theme.Green;
            batLbl.Dock = DockStyle.Bottom;
            batLbl.Height = 26;

            clockCard.Controls.Add(batLbl);
            clockCard.Controls.Add(_dateLbl);
            clockCard.Controls.Add(_clockLbl);

            _hudPanel = new DoubleBufferedPanel();
            _hudPanel.Dock = DockStyle.Fill;
            _hudPanel.BackColor = Theme.Bg;
            _hudPanel.Paint += PaintHud;

            topHud.Controls.Add(_hudPanel);
            topHud.Controls.Add(clockCard);

            // Stream Deck 4x4 Touch Macro Grid
            TableLayoutPanel deck = new TableLayoutPanel();
            deck.Dock = DockStyle.Fill;
            deck.ColumnCount = 4;
            deck.RowCount = 4;
            deck.Padding = new Padding(12);
            deck.BackColor = Theme.Bg;
            for (int c = 0; c < 4; c++) deck.ColumnStyles.Add(new ColumnStyle(SizeType.Percent, 25f));
            for (int r = 0; r < 4; r++) deck.RowStyles.Add(new RowStyle(SizeType.Percent, 25f));

            string[,] macros = {
                { "Play / Pause",  "MEDIA:PLAY",    "Accent" },
                { "Next Track",    "MEDIA:NEXT",    "Accent" },
                { "Prev Track",    "MEDIA:PREV",    "Accent" },
                { "Mute Audio",    "MEDIA:MUTE",    "Red"    },
                { "Vol +",         "MEDIA:VOLUP",   "Green"  },
                { "Vol -",         "MEDIA:VOLDN",   "Green"  },
                { "Copy (Ctrl+C)", "KEY:^c",        "Accent2"},
                { "Paste (Ctrl+V)","KEY:^v",        "Accent2"},
                { "Undo (Ctrl+Z)", "KEY:^z",        "Amber"  },
                { "Save (Ctrl+S)", "KEY:^s",        "Amber"  },
                { "Alt + Tab",     "KEY:%{TAB}",    "Pink"   },
                { "Win + D (Desk)","WINKEY:D",      "Pink"   },
                { "Screenshot",    "KEY:{PRTSC}",   "Accent" },
                { "Task Manager",  "RUN:taskmgr",   "Amber"  },
                { "Open Browser",  "RUN:https://google.com", "Green" },
                { "Lock PC",       "LOCKPC",        "Red"    },
            };

            for (int i = 0; i < 16; i++)
            {
                string label = macros[i, 0];
                string cmd = macros[i, 1];
                Color col = PickColor(macros[i, 2]);
                Button b = Theme.MakeButton(label, col, 160, 70);
                b.Dock = DockStyle.Fill;
                b.Margin = new Padding(8);
                b.Font = new Font("Segoe UI", 12f, FontStyle.Bold);
                b.Click += delegate
                {
                    WaveOutEngine.PlayToneAsync(660, 45, 0.25);
                    if (_client.Connected) _client.SendCommand(cmd);
                    else MessageBox.Show("Connect to your PC first in [2nd Monitor & PC] tab to send macro: " + label, "Stream Deck");
                };
                deck.Controls.Add(b, i % 4, i / 4);
            }

            this.Controls.Add(deck);
            this.Controls.Add(topHud);

            _timer = new System.Windows.Forms.Timer();
            _timer.Interval = 1000;
            _timer.Tick += delegate
            {
                _clockLbl.Text = DateTime.Now.ToString("HH:mm:ss");
                _dateLbl.Text = DateTime.Now.ToString("dddd, dd MMM yyyy");
                PowerStatus ps = SystemInformation.PowerStatus;
                batLbl.Text = ps.BatteryChargeStatus == BatteryChargeStatus.NoSystemBattery
                    ? "Surface 2: AC Power"
                    : string.Format("Surface 2 Battery: {0:0}%", ps.BatteryLifePercent * 100f);
                if (_client.Connected) _client.SendCommand("STATS");
            };
            _timer.Start();
        }

        private Color PickColor(string name)
        {
            if (name == "Green") return Theme.Green;
            if (name == "Amber") return Theme.Amber;
            if (name == "Red") return Theme.Red;
            if (name == "Pink") return Theme.Pink;
            if (name == "Accent2") return Theme.Accent2;
            return Theme.Accent;
        }

        private void OnStats(string line)
        {
            // Format: HOST|CPU|RAMPCT|RAMUSED|RAMTOT
            string[] p = line.Split('|');
            if (p.Length >= 5)
            {
                _pcHost = p[0];
                double.TryParse(p[1], System.Globalization.NumberStyles.Any, System.Globalization.CultureInfo.InvariantCulture, out _cpuPct);
                double.TryParse(p[2], System.Globalization.NumberStyles.Any, System.Globalization.CultureInfo.InvariantCulture, out _ramPct);
                double.TryParse(p[3], System.Globalization.NumberStyles.Any, System.Globalization.CultureInfo.InvariantCulture, out _ramUsedGb);
                double.TryParse(p[4], System.Globalization.NumberStyles.Any, System.Globalization.CultureInfo.InvariantCulture, out _ramTotalGb);
                _cpuHist.Enqueue(_cpuPct);
                while (_cpuHist.Count > 40) _cpuHist.Dequeue();
                if (!this.IsDisposed) _hudPanel.Invalidate();
            }
        }

        private void PaintHud(object sender, PaintEventArgs e)
        {
            Graphics g = e.Graphics;
            g.SmoothingMode = SmoothingMode.AntiAlias;
            int w = _hudPanel.Width, h = _hudPanel.Height;
            g.DrawString("PC SENSORPANEL HUD — " + _pcHost, Theme.SubFont, new SolidBrush(Theme.Accent), 16, 10);

            DrawGauge(g, new Rectangle(24, 34, 108, 108), _cpuPct, "CPU", Theme.Accent);
            DrawGauge(g, new Rectangle(154, 34, 108, 108), _ramPct, "RAM", Theme.Green);

            g.DrawString(string.Format("RAM: {0:0.0} / {1:0.0} GB", _ramUsedGb, _ramTotalGb),
                Theme.BodyFont, new SolidBrush(Theme.Muted), 150, 144);

            // Live CPU history sparkline
            Rectangle gr = new Rectangle(290, 44, Math.Max(60, w - 310), h - 62);
            g.FillRectangle(new SolidBrush(Theme.Card), gr);
            g.DrawRectangle(new Pen(Theme.Border), gr);
            double[] pts = _cpuHist.ToArray();
            if (pts.Length > 1)
            {
                PointF[] poly = new PointF[pts.Length];
                for (int i = 0; i < pts.Length; i++)
                {
                    float x = gr.X + (float)i * gr.Width / (pts.Length - 1);
                    float y = gr.Bottom - (float)(Math.Min(100, Math.Max(0, pts[i])) / 100.0 * (gr.Height - 10)) - 4;
                    poly[i] = new PointF(x, y);
                }
                g.DrawLines(new Pen(Theme.Accent, 2.5f), poly);
            }
        }

        private void DrawGauge(Graphics g, Rectangle r, double pct, string label, Color col)
        {
            using (Pen bg = new Pen(Theme.Border, 10f))
            using (Pen fg = new Pen(col, 10f))
            {
                g.DrawArc(bg, r, 135, 270);
                g.DrawArc(fg, r, 135, (float)(270.0 * Math.Min(100, Math.Max(0, pct)) / 100.0));
            }
            using (StringFormat sf = new StringFormat { Alignment = StringAlignment.Center, LineAlignment = StringAlignment.Center })
            {
                g.DrawString(string.Format("{0:0}%\n{1}", pct, label), Theme.SubFont, Brushes.White, r, sf);
            }
        }
    }
}
