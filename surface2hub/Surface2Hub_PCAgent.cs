using System;
using System.Collections.Generic;
using System.Diagnostics;
using System.Drawing;
using System.Drawing.Drawing2D;
using System.Drawing.Imaging;
using System.IO;
using System.Net;
using System.Net.NetworkInformation;
using System.Net.Sockets;
using System.Runtime.InteropServices;
using System.Text;
using System.Threading;
using System.Windows.Forms;

namespace Surface2HubPCAgent
{
    internal static class Native
    {
        [StructLayout(LayoutKind.Sequential)]
        public struct POINT { public int X; public int Y; }

        [DllImport("user32.dll")]
        public static extern bool SetCursorPos(int X, int Y);
        [DllImport("user32.dll")]
        public static extern bool GetCursorPos(out POINT lpPoint);
        [DllImport("user32.dll")]
        public static extern void mouse_event(uint dwFlags, int dx, int dy, int dwData, UIntPtr dwExtraInfo);
        [DllImport("user32.dll")]
        public static extern void keybd_event(byte bVk, byte bScan, uint dwFlags, UIntPtr dwExtraInfo);
        [DllImport("user32.dll")]
        public static extern bool LockWorkStation();

        [StructLayout(LayoutKind.Sequential)]
        public struct MEMORYSTATUSEX
        {
            public uint dwLength;
            public uint dwMemoryLoad;
            public ulong ullTotalPhys;
            public ulong ullAvailPhys;
            public ulong ullTotalPageFile;
            public ulong ullAvailPageFile;
            public ulong ullTotalVirtual;
            public ulong ullAvailVirtual;
            public ulong ullAvailExtendedVirtual;
        }
        [DllImport("kernel32.dll", SetLastError = true)]
        public static extern bool GlobalMemoryStatusEx(ref MEMORYSTATUSEX lpBuffer);

        public const uint MOUSEEVENTF_LEFTDOWN = 0x02;
        public const uint MOUSEEVENTF_LEFTUP = 0x04;
        public const uint MOUSEEVENTF_RIGHTDOWN = 0x08;
        public const uint MOUSEEVENTF_RIGHTUP = 0x10;
        public const uint MOUSEEVENTF_WHEEL = 0x0800;
        public const uint KEYEVENTF_KEYUP = 0x02;

        public const byte VK_VOLUME_MUTE = 0xAD;
        public const byte VK_VOLUME_DOWN = 0xAE;
        public const byte VK_VOLUME_UP = 0xAF;
        public const byte VK_MEDIA_NEXT = 0xB0;
        public const byte VK_MEDIA_PREV = 0xB1;
        public const byte VK_MEDIA_PLAY_PAUSE = 0xB3;
        public const byte VK_LWIN = 0x5B;

        public static void PressVk(byte vk)
        {
            keybd_event(vk, 0, 0, UIntPtr.Zero);
            keybd_event(vk, 0, KEYEVENTF_KEYUP, UIntPtr.Zero);
        }
    }

    public class MonitorChoice
    {
        public int Index; // 0..N-1 for specific screen, -1 for All Monitors Virtual Desktop
        public string Label;
        public Rectangle Bounds;
        public override string ToString() { return Label; }
    }

    public class AgentForm : Form
    {
        private TextBox _log;
        private TextBox _portBox;
        private ComboBox _monBox;
        private ComboBox _presetBox;
        private Button _toggleBtn;
        private Label _ipLbl;
        private TcpListener _listener;
        private volatile bool _running;
        private PerformanceCounter _cpuCounter;

        // Shared monitor selection (thread-safe!)
        private readonly object _monLock = new object();
        private List<MonitorChoice> _monitors = new List<MonitorChoice>();
        private volatile int _selectedMonitorIdx = -99; // auto-picks Primary monitor on first scan, -1 = All
        private volatile int _presetFps = 35;
        private volatile int _presetQuality = 68;
        private volatile int _presetMaxW = 1280;

        public AgentForm()
        {
            this.Text = "Surface2Hub PC Agent v3.0 — Multi-Monitor Streamer & Remote";
            this.Size = new Size(640, 440);
            this.MinimumSize = new Size(580, 380);
            this.BackColor = Color.FromArgb(14, 17, 24);
            this.ForeColor = Color.FromArgb(241, 245, 249);
            this.StartPosition = FormStartPosition.CenterScreen;

            Panel top = new Panel();
            top.Dock = DockStyle.Top;
            top.Height = 142;
            top.BackColor = Color.FromArgb(22, 27, 38);
            top.Padding = new Padding(12);

            _ipLbl = new Label();
            _ipLbl.Text = "PC IP: " + GetLocalIPs() + "   |   Enter this IP in Surface2Hub.exe";
            _ipLbl.Font = new Font("Segoe UI", 10.5f, FontStyle.Bold);
            _ipLbl.ForeColor = Color.FromArgb(56, 189, 248);
            _ipLbl.Location = new Point(12, 10);
            _ipLbl.AutoSize = true;

            // Row 1: Port + Start/Stop
            Label pl = new Label { Text = "TCP Port:", Location = new Point(12, 46), AutoSize = true };
            _portBox = new TextBox { Text = "8765", Location = new Point(82, 43), Width = 68, BackColor = Color.FromArgb(14, 17, 24), ForeColor = Color.White };

            _toggleBtn = new Button
            {
                Text = "Stop Agent",
                Location = new Point(162, 40),
                Size = new Size(124, 28),
                FlatStyle = FlatStyle.Flat,
                BackColor = Color.FromArgb(239, 68, 68),
                ForeColor = Color.White
            };
            _toggleBtn.Click += delegate { if (_running) StopServer(); else StartServer(); };

            Label prLbl = new Label { Text = "Quality:", Location = new Point(304, 46), AutoSize = true };
            _presetBox = new ComboBox
            {
                Location = new Point(362, 43),
                Width = 240,
                DropDownStyle = ComboBoxStyle.DropDownList,
                BackColor = Color.FromArgb(14, 17, 24),
                ForeColor = Color.White
            };
            _presetBox.Items.AddRange(new object[] {
                "Smooth Gaming (45 FPS • 1024px • Q60)",
                "Balanced Desktop (35 FPS • 1280px • Q68)",
                "Crisp HD Text (24 FPS • 1600px • Q78)"
            });
            _presetBox.SelectedIndex = 1;
            _presetBox.SelectedIndexChanged += delegate
            {
                if (_presetBox.SelectedIndex == 0) { _presetFps = 45; _presetMaxW = 1024; _presetQuality = 60; }
                else if (_presetBox.SelectedIndex == 2) { _presetFps = 24; _presetMaxW = 1600; _presetQuality = 78; }
                else { _presetFps = 35; _presetMaxW = 1280; _presetQuality = 68; }
                Log("Stream preset updated -> " + _presetBox.SelectedItem);
            };

            // Row 2: Multi-Monitor / Multi-Desktop Selector
            Label ml = new Label { Text = "Share Monitor:", Location = new Point(12, 86), AutoSize = true, Font = new Font("Segoe UI", 9.5f, FontStyle.Bold), ForeColor = Color.FromArgb(56, 189, 248) };
            _monBox = new ComboBox
            {
                Location = new Point(122, 83),
                Width = 372,
                DropDownStyle = ComboBoxStyle.DropDownList,
                BackColor = Color.FromArgb(14, 17, 24),
                ForeColor = Color.White
            };
            _monBox.SelectedIndexChanged += delegate
            {
                MonitorChoice mc = _monBox.SelectedItem as MonitorChoice;
                if (mc != null)
                {
                    _selectedMonitorIdx = mc.Index;
                    Log("Active shared display -> " + mc.Label);
                }
            };

            Button refMonBtn = new Button
            {
                Text = "Refresh Displays",
                Location = new Point(502, 81),
                Size = new Size(106, 28),
                FlatStyle = FlatStyle.Flat,
                BackColor = Color.FromArgb(56, 189, 248),
                ForeColor = Color.Black
            };
            refMonBtn.Click += delegate { RefreshMonitors(); };

            Label tip = new Label
            {
                Text = "Tip: You can also switch monitors remotely directly from Surface2Hub -> 2nd Monitor!",
                Location = new Point(12, 116),
                AutoSize = true,
                ForeColor = Color.FromArgb(148, 163, 184),
                Font = new Font("Segoe UI", 8.5f)
            };

            top.Controls.AddRange(new Control[] { _ipLbl, pl, _portBox, _toggleBtn, prLbl, _presetBox, ml, _monBox, refMonBtn, tip });

            _log = new TextBox
            {
                Dock = DockStyle.Fill,
                Multiline = true,
                ReadOnly = true,
                ScrollBars = ScrollBars.Vertical,
                BackColor = Color.FromArgb(14, 17, 24),
                ForeColor = Color.FromArgb(167, 243, 208),
                Font = new Font("Consolas", 9.5f)
            };

            this.Controls.Add(_log);
            this.Controls.Add(top);

            RefreshMonitors();

            try { _cpuCounter = new PerformanceCounter("Processor", "% Processor Time", "_Total"); _cpuCounter.NextValue(); } catch { }
            this.Load += delegate { StartServer(); };
            this.FormClosing += delegate { StopServer(); };
        }

        private void RefreshMonitors()
        {
            List<MonitorChoice> list = new List<MonitorChoice>();
            Screen[] screens = Screen.AllScreens;
            int primaryIdx = 0;
            for (int i = 0; i < screens.Length; i++)
            {
                Screen s = screens[i];
                if (s.Primary) primaryIdx = i;
                string lbl = string.Format("Monitor {0}: {1}x{2} @ ({3},{4}){5}",
                    i + 1, s.Bounds.Width, s.Bounds.Height, s.Bounds.X, s.Bounds.Y, s.Primary ? " [Primary]" : "");
                list.Add(new MonitorChoice { Index = i, Label = lbl, Bounds = s.Bounds });
            }
            if (screens.Length > 1)
            {
                Rectangle vs = SystemInformation.VirtualScreen;
                list.Add(new MonitorChoice
                {
                    Index = -1,
                    Label = string.Format("All Monitors Combined ({0}x{1})", vs.Width, vs.Height),
                    Bounds = vs
                });
            }

            lock (_monLock) { _monitors = list; }

            if (_monBox != null && !_monBox.IsDisposed)
            {
                int prev = _selectedMonitorIdx;
                _monBox.Items.Clear();
                foreach (MonitorChoice mc in list) _monBox.Items.Add(mc);
                int sel = primaryIdx;
                for (int i = 0; i < list.Count; i++)
                    if (list[i].Index == prev) { sel = i; break; }
                if (_monBox.Items.Count > 0) _monBox.SelectedIndex = Math.Min(sel, _monBox.Items.Count - 1);
            }
            Log("Detected " + screens.Length + " monitor(s).");
        }

        private Rectangle GetActiveMonitorBounds()
        {
            int idx = _selectedMonitorIdx;
            lock (_monLock)
            {
                foreach (MonitorChoice mc in _monitors)
                    if (mc.Index == idx) return mc.Bounds;
                if (_monitors.Count > 0) return _monitors[0].Bounds;
            }
            return Screen.PrimaryScreen.Bounds;
        }

        private string SerializeMonitors()
        {
            StringBuilder sb = new StringBuilder();
            lock (_monLock)
            {
                foreach (MonitorChoice mc in _monitors)
                    sb.Append(mc.Index).Append('|').Append(mc.Label).Append('\n');
            }
            sb.Append("ACTIVE|").Append(_selectedMonitorIdx);
            return sb.ToString();
        }

        private void SelectMonitorFromRemote(int idx)
        {
            _selectedMonitorIdx = idx;
            try
            {
                this.BeginInvoke((Action)delegate
                {
                    for (int i = 0; i < _monBox.Items.Count; i++)
                    {
                        MonitorChoice mc = _monBox.Items[i] as MonitorChoice;
                        if (mc != null && mc.Index == idx)
                        {
                            _monBox.SelectedIndex = i;
                            break;
                        }
                    }
                });
            }
            catch { }
        }

        private void Log(string msg)
        {
            if (this.IsDisposed) return;
            if (this.InvokeRequired) { try { this.BeginInvoke((Action<string>)Log, msg); } catch { } return; }
            _log.AppendText(DateTime.Now.ToString("[HH:mm:ss] ") + msg + Environment.NewLine);
        }

        private string GetLocalIPs()
        {
            StringBuilder sb = new StringBuilder();
            try
            {
                foreach (NetworkInterface ni in NetworkInterface.GetAllNetworkInterfaces())
                {
                    if (ni.OperationalStatus != OperationalStatus.Up || ni.NetworkInterfaceType == NetworkInterfaceType.Loopback) continue;
                    foreach (UnicastIPAddressInformation ua in ni.GetIPProperties().UnicastAddresses)
                        if (ua.Address.AddressFamily == AddressFamily.InterNetwork && !ua.Address.ToString().StartsWith("169.254."))
                        {
                            if (sb.Length > 0) sb.Append(", ");
                            sb.Append(ua.Address);
                        }
                }
            }
            catch { }
            return sb.Length > 0 ? sb.ToString() : "127.0.0.1";
        }

        private void StartServer()
        {
            int port = 8765;
            int.TryParse(_portBox.Text.Trim(), out port);
            try
            {
                _listener = new TcpListener(IPAddress.Any, port);
                _listener.Start();
                _running = true;
                _toggleBtn.Text = "Stop Agent";
                _toggleBtn.BackColor = Color.FromArgb(239, 68, 68);
                Log("Listening on 0.0.0.0:" + port + " (Waiting for Surface 2...)");
                Thread t = new Thread(AcceptLoop);
                t.IsBackground = true;
                t.Start();
            }
            catch (Exception ex) { Log("ERROR: " + ex.Message); }
        }

        private void StopServer()
        {
            _running = false;
            try { if (_listener != null) _listener.Stop(); } catch { }
            _toggleBtn.Text = "Start Agent";
            _toggleBtn.BackColor = Color.FromArgb(34, 197, 94);
            Log("Stopped.");
        }

        private void AcceptLoop()
        {
            while (_running)
            {
                try
                {
                    TcpClient c = _listener.AcceptTcpClient();
                    c.NoDelay = true;
                    Log("Surface 2 connected from " + c.Client.RemoteEndPoint);
                    ThreadPool.QueueUserWorkItem(HandleClient, c);
                }
                catch { if (!_running) break; }
            }
        }

        private ImageCodecInfo GetJpegEncoder()
        {
            foreach (ImageCodecInfo ici in ImageCodecInfo.GetImageEncoders())
                if (ici.FormatID == ImageFormat.Jpeg.Guid) return ici;
            return null;
        }

        private void HandleClient(object state)
        {
            using (TcpClient client = (TcpClient)state)
            {
                bool streaming = false;
                int quality = _presetQuality;
                int maxWidth = _presetMaxW;
                bool alive = true;
                object txLock = new object();

                try
                {
                    NetworkStream ns = client.GetStream();
                    BinaryReader br = new BinaryReader(ns, Encoding.UTF8);
                    BinaryWriter bw = new BinaryWriter(ns, Encoding.UTF8);
                    ImageCodecInfo jpgEnc = GetJpegEncoder();

                    // Send available monitors immediately upon connect!
                    SendMonitorsPacket(bw, txLock);

                    // Zero-allocation reusable buffer frame streamer thread
                    Thread streamThread = new Thread(delegate()
                    {
                        Bitmap full = null;
                        Graphics gFull = null;
                        Bitmap scaled = null;
                        Graphics gScaled = null;
                        int lastBw = 0, lastBh = 0, lastTw = 0, lastTh = 0;
                        MemoryStream ms = new MemoryStream(128 * 1024);
                        EncoderParameters ep = new EncoderParameters(1);
                        Stopwatch sw = new Stopwatch();

                        try
                        {
                            while (alive && _running)
                            {
                                if (!streaming) { Thread.Sleep(35); continue; }
                                sw.Restart();
                                try
                                {
                                    Rectangle b = GetActiveMonitorBounds();
                                    int q = Math.Max(30, Math.Min(95, quality > 0 ? quality : _presetQuality));
                                    int mw = maxWidth > 0 ? maxWidth : _presetMaxW;
                                    int tw = Math.Min(mw, Math.Max(160, b.Width));
                                    int th = (int)((long)b.Height * tw / Math.Max(1, b.Width));

                                    if (full == null || b.Width != lastBw || b.Height != lastBh)
                                    {
                                        if (gFull != null) gFull.Dispose();
                                        if (full != null) full.Dispose();
                                        full = new Bitmap(b.Width, b.Height, PixelFormat.Format24bppRgb);
                                        gFull = Graphics.FromImage(full);
                                        lastBw = b.Width; lastBh = b.Height;
                                    }
                                    if (scaled == null || tw != lastTw || th != lastTh)
                                    {
                                        if (gScaled != null) gScaled.Dispose();
                                        if (scaled != null) scaled.Dispose();
                                        scaled = new Bitmap(tw, th, PixelFormat.Format24bppRgb);
                                        gScaled = Graphics.FromImage(scaled);
                                        gScaled.CompositingMode = CompositingMode.SourceCopy;
                                        gScaled.InterpolationMode = InterpolationMode.Bilinear;
                                        lastTw = tw; lastTh = th;
                                    }

                                    gFull.CopyFromScreen(b.Location, Point.Empty, b.Size, CopyPixelOperation.SourceCopy);
                                    gScaled.DrawImage(full, 0, 0, tw, th);

                                    ms.SetLength(0);
                                    if (jpgEnc != null)
                                    {
                                        ep.Param[0] = new EncoderParameter(System.Drawing.Imaging.Encoder.Quality, (long)q);
                                        scaled.Save(ms, jpgEnc, ep);
                                    }
                                    else scaled.Save(ms, ImageFormat.Jpeg);

                                    int len = (int)ms.Length;
                                    byte[] buf = ms.GetBuffer();
                                    lock (txLock)
                                    {
                                        bw.Write((byte)'F');
                                        bw.Write(len);
                                        bw.Write(buf, 0, len);
                                        bw.Flush();
                                    }

                                    int targetMs = Math.Max(18, 1000 / Math.Max(15, _presetFps));
                                    int rem = targetMs - (int)sw.ElapsedMilliseconds;
                                    if (rem > 2) Thread.Sleep(rem);
                                }
                                catch { alive = false; break; }
                            }
                        }
                        finally
                        {
                            if (gFull != null) gFull.Dispose();
                            if (full != null) full.Dispose();
                            if (gScaled != null) gScaled.Dispose();
                            if (scaled != null) scaled.Dispose();
                            ms.Dispose();
                            ep.Dispose();
                        }
                    });
                    streamThread.IsBackground = true;
                    streamThread.Start();

                    while (alive && _running)
                    {
                        byte kind = br.ReadByte();
                        int len = br.ReadInt32();
                        if (len < 0 || len > 4 * 1024 * 1024) break;
                        byte[] payload = br.ReadBytes(len);
                        if (payload.Length < len) break;
                        if (kind != (byte)'C') continue;

                        string cmd = Encoding.UTF8.GetString(payload);
                        ProcessCommand(cmd, ref streaming, ref quality, ref maxWidth, bw, txLock);
                    }
                }
                catch { }
                alive = false;
                Log("Surface 2 disconnected.");
            }
        }

        private void SendMonitorsPacket(BinaryWriter bw, object txLock)
        {
            try
            {
                byte[] data = Encoding.UTF8.GetBytes(SerializeMonitors());
                lock (txLock) { bw.Write((byte)'M'); bw.Write(data.Length); bw.Write(data); bw.Flush(); }
            }
            catch { }
        }

        private void ProcessCommand(string cmd, ref bool streaming, ref int quality, ref int maxW, BinaryWriter bw, object txLock)
        {
            Rectangle b = GetActiveMonitorBounds();
            if (cmd.StartsWith("STREAM:"))
            {
                string[] p = cmd.Split(':');
                streaming = p.Length > 1 && p[1] == "1";
                if (p.Length > 2) int.TryParse(p[2], out quality);
                if (p.Length > 3) int.TryParse(p[3], out maxW);
                Log("2nd Monitor stream: " + (streaming ? "ON (" + maxW + "px Q=" + quality + ")" : "OFF"));
            }
            else if (cmd == "LISTMON")
            {
                try { this.BeginInvoke((Action)RefreshMonitors); } catch { }
                SendMonitorsPacket(bw, txLock);
            }
            else if (cmd.StartsWith("SETMON:"))
            {
                int idx;
                if (int.TryParse(cmd.Substring(7), out idx))
                {
                    SelectMonitorFromRemote(idx);
                    SendMonitorsPacket(bw, txLock);
                }
            }
            else if (cmd.StartsWith("MREL:"))
            {
                string[] p = cmd.Split(':');
                int dx, dy;
                if (p.Length >= 3 && int.TryParse(p[1], out dx) && int.TryParse(p[2], out dy))
                {
                    Native.POINT cur;
                    if (Native.GetCursorPos(out cur))
                        Native.SetCursorPos(cur.X + dx, cur.Y + dy);
                }
            }
            else if (cmd == "LCLICK")
            {
                Native.mouse_event(Native.MOUSEEVENTF_LEFTDOWN, 0, 0, 0, UIntPtr.Zero);
                Native.mouse_event(Native.MOUSEEVENTF_LEFTUP, 0, 0, 0, UIntPtr.Zero);
            }
            else if (cmd.StartsWith("MMOVE:") || cmd.StartsWith("MDOWN:") || cmd.StartsWith("MUP:") || cmd.StartsWith("RDOWN:") || cmd.StartsWith("RUP:"))
            {
                string[] p = cmd.Split(':');
                if (p.Length >= 3)
                {
                    double nx, ny;
                    if (double.TryParse(p[1], System.Globalization.NumberStyles.Any, System.Globalization.CultureInfo.InvariantCulture, out nx) &&
                        double.TryParse(p[2], System.Globalization.NumberStyles.Any, System.Globalization.CultureInfo.InvariantCulture, out ny))
                    {
                        int x = b.X + (int)(nx * b.Width);
                        int y = b.Y + (int)(ny * b.Height);
                        Native.SetCursorPos(x, y);
                        if (p[0] == "MDOWN") Native.mouse_event(Native.MOUSEEVENTF_LEFTDOWN, 0, 0, 0, UIntPtr.Zero);
                        else if (p[0] == "MUP") Native.mouse_event(Native.MOUSEEVENTF_LEFTUP, 0, 0, 0, UIntPtr.Zero);
                        else if (p[0] == "RDOWN") Native.mouse_event(Native.MOUSEEVENTF_RIGHTDOWN, 0, 0, 0, UIntPtr.Zero);
                        else if (p[0] == "RUP") Native.mouse_event(Native.MOUSEEVENTF_RIGHTUP, 0, 0, 0, UIntPtr.Zero);
                    }
                }
            }
            else if (cmd == "RCLICK")
            {
                Native.mouse_event(Native.MOUSEEVENTF_RIGHTDOWN, 0, 0, 0, UIntPtr.Zero);
                Native.mouse_event(Native.MOUSEEVENTF_RIGHTUP, 0, 0, 0, UIntPtr.Zero);
            }
            else if (cmd.StartsWith("WHEEL:"))
            {
                int d;
                if (int.TryParse(cmd.Substring(6), out d))
                    Native.mouse_event(Native.MOUSEEVENTF_WHEEL, 0, 0, d, UIntPtr.Zero);
            }
            else if (cmd.StartsWith("MEDIA:"))
            {
                string m = cmd.Substring(6);
                if (m == "PLAY") Native.PressVk(Native.VK_MEDIA_PLAY_PAUSE);
                else if (m == "NEXT") Native.PressVk(Native.VK_MEDIA_NEXT);
                else if (m == "PREV") Native.PressVk(Native.VK_MEDIA_PREV);
                else if (m == "MUTE") Native.PressVk(Native.VK_VOLUME_MUTE);
                else if (m == "VOLUP") Native.PressVk(Native.VK_VOLUME_UP);
                else if (m == "VOLDN") Native.PressVk(Native.VK_VOLUME_DOWN);
            }
            else if (cmd.StartsWith("KEY:"))
            {
                string keys = cmd.Substring(4);
                try { this.BeginInvoke((Action)delegate { try { SendKeys.SendWait(keys); } catch { } }); } catch { }
            }
            else if (cmd.StartsWith("WINKEY:"))
            {
                byte vk = (byte)char.ToUpperInvariant(cmd[7]);
                Native.keybd_event(Native.VK_LWIN, 0, 0, UIntPtr.Zero);
                Native.PressVk(vk);
                Native.keybd_event(Native.VK_LWIN, 0, Native.KEYEVENTF_KEYUP, UIntPtr.Zero);
            }
            else if (cmd.StartsWith("RUN:"))
            {
                try { Process.Start(cmd.Substring(4)); } catch { }
            }
            else if (cmd == "LOCKPC")
            {
                Native.LockWorkStation();
            }
            else if (cmd.StartsWith("CLIP:"))
            {
                string txt = Encoding.UTF8.GetString(Convert.FromBase64String(cmd.Substring(5)));
                this.BeginInvoke((Action)delegate { try { Clipboard.SetText(txt); Log("Clipboard updated from Surface 2 (" + txt.Length + " chars)"); } catch { } });
            }
            else if (cmd == "GETCLIP")
            {
                this.BeginInvoke((Action)delegate
                {
                    try
                    {
                        if (Clipboard.ContainsText())
                        {
                            byte[] bdata = Encoding.UTF8.GetBytes(Clipboard.GetText());
                            lock (txLock) { bw.Write((byte)'B'); bw.Write(bdata.Length); bw.Write(bdata); bw.Flush(); }
                        }
                    }
                    catch { }
                });
            }
            else if (cmd == "STATS")
            {
                double cpu = 0;
                try { if (_cpuCounter != null) cpu = _cpuCounter.NextValue(); } catch { }
                Native.MEMORYSTATUSEX ms = new Native.MEMORYSTATUSEX();
                ms.dwLength = (uint)Marshal.SizeOf(typeof(Native.MEMORYSTATUSEX));
                double ramPct = 0, usedGb = 0, totGb = 0;
                if (Native.GlobalMemoryStatusEx(ref ms))
                {
                    ramPct = ms.dwMemoryLoad;
                    totGb = ms.ullTotalPhys / (1024.0 * 1024.0 * 1024.0);
                    usedGb = (ms.ullTotalPhys - ms.ullAvailPhys) / (1024.0 * 1024.0 * 1024.0);
                }
                string s = string.Format(System.Globalization.CultureInfo.InvariantCulture,
                    "{0}|{1:0.0}|{2:0.0}|{3:0.0}|{4:0.0}", Environment.MachineName, cpu, ramPct, usedGb, totGb);
                byte[] sb = Encoding.UTF8.GetBytes(s);
                lock (txLock) { bw.Write((byte)'S'); bw.Write(sb.Length); bw.Write(sb); bw.Flush(); }
            }
        }

        [STAThread]
        public static void Main()
        {
            Application.EnableVisualStyles();
            Application.SetCompatibleTextRenderingDefault(false);
            Application.Run(new AgentForm());
        }
    }
}
