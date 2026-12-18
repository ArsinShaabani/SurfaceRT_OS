using System;
using System.Diagnostics;
using System.Drawing;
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
        [DllImport("user32.dll")]
        public static extern bool SetCursorPos(int X, int Y);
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

    public class AgentForm : Form
    {
        private TextBox _log;
        private TextBox _portBox;
        private Button _toggleBtn;
        private Label _ipLbl;
        private TcpListener _listener;
        private volatile bool _running;
        private PerformanceCounter _cpuCounter;

        public AgentForm()
        {
            this.Text = "Surface2Hub PC Companion Agent";
            this.Size = new Size(560, 400);
            this.BackColor = Color.FromArgb(14, 17, 24);
            this.ForeColor = Color.FromArgb(241, 245, 249);
            this.StartPosition = FormStartPosition.CenterScreen;

            Panel top = new Panel();
            top.Dock = DockStyle.Top;
            top.Height = 96;
            top.BackColor = Color.FromArgb(22, 27, 38);
            top.Padding = new Padding(12);

            _ipLbl = new Label();
            _ipLbl.Text = "Your PC IP(s): " + GetLocalIPs() + "   |   Enter this IP in Surface2Hub.exe";
            _ipLbl.Font = new Font("Segoe UI", 10.5f, FontStyle.Bold);
            _ipLbl.ForeColor = Color.FromArgb(56, 189, 248);
            _ipLbl.Location = new Point(12, 10);
            _ipLbl.AutoSize = true;

            Label pl = new Label { Text = "TCP Port:", Location = new Point(12, 50), AutoSize = true };
            _portBox = new TextBox { Text = "8765", Location = new Point(80, 47), Width = 70, BackColor = Color.FromArgb(14, 17, 24), ForeColor = Color.White };

            _toggleBtn = new Button
            {
                Text = "Stop Agent",
                Location = new Point(165, 44),
                Size = new Size(130, 30),
                FlatStyle = FlatStyle.Flat,
                BackColor = Color.FromArgb(239, 68, 68),
                ForeColor = Color.White
            };
            _toggleBtn.Click += delegate { if (_running) StopServer(); else StartServer(); };

            top.Controls.AddRange(new Control[] { _ipLbl, pl, _portBox, _toggleBtn });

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

            try { _cpuCounter = new PerformanceCounter("Processor", "% Processor Time", "_Total"); _cpuCounter.NextValue(); } catch { }
            this.Load += delegate { StartServer(); };
            this.FormClosing += delegate { StopServer(); };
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
                int quality = 70;
                int maxWidth = 1280;
                bool alive = true;
                object txLock = new object();

                try
                {
                    NetworkStream ns = client.GetStream();
                    BinaryReader br = new BinaryReader(ns, Encoding.UTF8);
                    BinaryWriter bw = new BinaryWriter(ns, Encoding.UTF8);
                    ImageCodecInfo jpgEnc = GetJpegEncoder();

                    // Frame streamer thread
                    Thread streamThread = new Thread(delegate()
                    {
                        while (alive && _running)
                        {
                            if (!streaming) { Thread.Sleep(40); continue; }
                            try
                            {
                                Rectangle b = Screen.PrimaryScreen.Bounds;
                                int tw = Math.Min(maxWidth, b.Width);
                                int th = (int)((long)b.Height * tw / Math.Max(1, b.Width));
                                using (Bitmap full = new Bitmap(b.Width, b.Height, PixelFormat.Format24bppRgb))
                                {
                                    using (Graphics g = Graphics.FromImage(full))
                                        g.CopyFromScreen(b.Location, Point.Empty, b.Size);
                                    using (Bitmap scaled = new Bitmap(tw, th, PixelFormat.Format24bppRgb))
                                    {
                                        using (Graphics g2 = Graphics.FromImage(scaled))
                                            g2.DrawImage(full, 0, 0, tw, th);
                                        using (MemoryStream ms = new MemoryStream())
                                        {
                                            if (jpgEnc != null)
                                            {
                                                EncoderParameters ep = new EncoderParameters(1);
                                                ep.Param[0] = new EncoderParameter(System.Drawing.Imaging.Encoder.Quality, (long)quality);
                                                scaled.Save(ms, jpgEnc, ep);
                                            }
                                            else scaled.Save(ms, ImageFormat.Jpeg);
                                            byte[] frame = ms.ToArray();
                                            lock (txLock)
                                            {
                                                bw.Write((byte)'F');
                                                bw.Write(frame.Length);
                                                bw.Write(frame);
                                                bw.Flush();
                                            }
                                        }
                                    }
                                }
                                Thread.Sleep(33); // ~30 FPS over Wi-Fi
                            }
                            catch { alive = false; break; }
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

        private void ProcessCommand(string cmd, ref bool streaming, ref int quality, ref int maxW, BinaryWriter bw, object txLock)
        {
            Rectangle b = Screen.PrimaryScreen.Bounds;
            if (cmd.StartsWith("STREAM:"))
            {
                string[] p = cmd.Split(':');
                streaming = p.Length > 1 && p[1] == "1";
                if (p.Length > 2) int.TryParse(p[2], out quality);
                if (p.Length > 3) int.TryParse(p[3], out maxW);
                Log("2nd Monitor stream: " + (streaming ? "ON (" + maxW + "px Q=" + quality + ")" : "OFF"));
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
