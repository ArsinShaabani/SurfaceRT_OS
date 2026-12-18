using System;
using System.Collections.Generic;
using System.Diagnostics;
using System.Drawing;
using System.IO;
using System.Net;
using System.Net.NetworkInformation;
using System.Net.Sockets;
using System.Runtime.InteropServices;
using System.Text;
using System.Threading;
using System.Windows.Forms;

namespace Surface2Hub
{
    // =========================================================================
    // 1. HOME LAUNCHER DASHBOARD (Touch-first App Grid + Quick Status)
    // =========================================================================
    public class HomeModule : HubModule
    {
        public override string ModuleId { get { return "home"; } }
        public override string ModuleTitle { get { return "Home Hub"; } }
        public override string ModuleIcon { get { return "H"; } }
        public override string ModuleDescription { get { return "All-in-one Surface 2 Launcher"; } }
        public override Color ModuleAccent { get { return Theme.Accent; } }

        private FlowLayoutPanel _grid;
        private Label _clockLbl;
        private Label _statusLbl;
        private System.Windows.Forms.Timer _timer;
        private Action<string> _navigate;

        public HomeModule(List<HubModule> modules, Action<string> navigate)
        {
            _navigate = navigate;

            Panel header = new Panel();
            header.Dock = DockStyle.Top;
            header.Height = 96;
            header.BackColor = Theme.Panel;
            header.Padding = new Padding(20, 14, 20, 10);

            Label title = Theme.MakeLabel("Surface 2 All-in-One Hub", new Font("Segoe UI", 20f, FontStyle.Bold), Theme.Text);
            title.Location = new Point(20, 12);
            header.Controls.Add(title);

            _statusLbl = Theme.MakeLabel("Ready — Native Windows RT / Windows .NET 4.5 ARM32 Accelerated", Theme.BodyFont, Theme.Muted);
            _statusLbl.Location = new Point(22, 52);
            header.Controls.Add(_statusLbl);

            _clockLbl = Theme.MakeLabel(DateTime.Now.ToString("HH:mm:ss"), new Font("Segoe UI", 22f, FontStyle.Bold), Theme.Accent);
            _clockLbl.Anchor = AnchorStyles.Top | AnchorStyles.Right;
            _clockLbl.Location = new Point(header.Width - 180, 18);
            header.Controls.Add(_clockLbl);
            header.Resize += delegate { _clockLbl.Left = header.Width - _clockLbl.Width - 24; };

            _grid = new FlowLayoutPanel();
            _grid.Dock = DockStyle.Fill;
            _grid.AutoScroll = true;
            _grid.BackColor = Theme.Bg;
            _grid.Padding = new Padding(18);

            foreach (HubModule m in modules)
            {
                if (m.ModuleId == "home") continue;
                _grid.Controls.Add(BuildTile(m));
            }

            this.Controls.Add(_grid);
            this.Controls.Add(header);

            _timer = new System.Windows.Forms.Timer();
            _timer.Interval = 1000;
            _timer.Tick += delegate { UpdateStatus(); };
            _timer.Start();
            UpdateStatus();
        }

        private Panel BuildTile(HubModule m)
        {
            Panel card = new Panel();
            card.Width = 235;
            card.Height = 132;
            card.Margin = new Padding(10);
            card.BackColor = Theme.Card;
            card.Cursor = Cursors.Hand;

            Panel stripe = new Panel();
            stripe.Dock = DockStyle.Top;
            stripe.Height = 5;
            stripe.BackColor = m.ModuleAccent;
            card.Controls.Add(stripe);

            Label badge = new Label();
            badge.Text = m.ModuleIcon;
            badge.Width = 44;
            badge.Height = 44;
            badge.Location = new Point(16, 18);
            badge.BackColor = Color.FromArgb(45, m.ModuleAccent.R, m.ModuleAccent.G, m.ModuleAccent.B);
            badge.ForeColor = m.ModuleAccent;
            badge.Font = new Font("Segoe UI", 16f, FontStyle.Bold);
            badge.TextAlign = ContentAlignment.MiddleCenter;
            card.Controls.Add(badge);

            Label name = Theme.MakeLabel(m.ModuleTitle, new Font("Segoe UI", 12f, FontStyle.Bold), Theme.Text);
            name.Location = new Point(70, 20);
            card.Controls.Add(name);

            Label desc = new Label();
            desc.Text = m.ModuleDescription;
            desc.Location = new Point(16, 74);
            desc.Size = new Size(204, 46);
            desc.Font = Theme.BodyFont;
            desc.ForeColor = Theme.Muted;
            desc.BackColor = Color.Transparent;
            card.Controls.Add(desc);

            EventHandler click = delegate { _navigate(m.ModuleId); };
            EventHandler enter = delegate { card.BackColor = Theme.CardHover; };
            EventHandler leave = delegate { card.BackColor = Theme.Card; };

            card.Click += click;
            card.MouseEnter += enter;
            card.MouseLeave += leave;
            foreach (Control c in card.Controls)
            {
                c.Click += click;
                c.MouseEnter += enter;
                c.MouseLeave += leave;
            }
            return card;
        }

        private void UpdateStatus()
        {
            _clockLbl.Text = DateTime.Now.ToString("HH:mm:ss");
            PowerStatus ps = SystemInformation.PowerStatus;
            string bat = ps.BatteryChargeStatus == BatteryChargeStatus.NoSystemBattery
                ? "AC Power"
                : string.Format("Battery {0:0}% ({1})", ps.BatteryLifePercent * 100f,
                    ps.PowerLineStatus == PowerLineStatus.Online ? "Charging" : "Discharging");
            string ip = NetHelper.GetLocalIPv4();
            _statusLbl.Text = string.Format("IP: {0}  |  {1}  |  CPUs: {2}  |  {3}x{4}",
                ip, bat, Environment.ProcessorCount,
                Screen.PrimaryScreen.Bounds.Width, Screen.PrimaryScreen.Bounds.Height);
        }
    }

    public static class NetHelper
    {
        public static string GetLocalIPv4()
        {
            try
            {
                foreach (NetworkInterface ni in NetworkInterface.GetAllNetworkInterfaces())
                {
                    if (ni.OperationalStatus != OperationalStatus.Up) continue;
                    if (ni.NetworkInterfaceType == NetworkInterfaceType.Loopback) continue;
                    IPInterfaceProperties props = ni.GetIPProperties();
                    foreach (UnicastIPAddressInformation ua in props.UnicastAddresses)
                    {
                        if (ua.Address.AddressFamily == AddressFamily.InterNetwork)
                        {
                            string s = ua.Address.ToString();
                            if (!s.StartsWith("169.254.")) return s;
                        }
                    }
                }
            }
            catch { }
            return "127.0.0.1";
        }

        public static void SendWakeOnLan(string macStr)
        {
            string clean = macStr.Replace(":", "").Replace("-", "").Replace(" ", "").Trim();
            if (clean.Length != 12) throw new ArgumentException("MAC must be 12 hex chars (e.g. AA:BB:CC:DD:EE:FF)");
            byte[] mac = new byte[6];
            for (int i = 0; i < 6; i++)
                mac[i] = Convert.ToByte(clean.Substring(i * 2, 2), 16);

            byte[] packet = new byte[6 + 16 * 6];
            for (int i = 0; i < 6; i++) packet[i] = 0xFF;
            for (int i = 0; i < 16; i++) Buffer.BlockCopy(mac, 0, packet, 6 + i * 6, 6);

            using (UdpClient udp = new UdpClient())
            {
                udp.EnableBroadcast = true;
                udp.Send(packet, packet.Length, new IPEndPoint(IPAddress.Broadcast, 9));
                udp.Send(packet, packet.Length, new IPEndPoint(IPAddress.Broadcast, 7));
            }
        }
    }

    // =========================================================================
    // 2. FILE EXPLORER, DISK MANAGER, TASK MANAGER & POWER SUITE (WinSuite)
    // =========================================================================
    public class WinSuiteModule : HubModule
    {
        public override string ModuleId { get { return "winsuite"; } }
        public override string ModuleTitle { get { return "WinSuite Explorer"; } }
        public override string ModuleIcon { get { return "W"; } }
        public override string ModuleDescription { get { return "File Explorer, Disk Manager, Task Manager & Power"; } }
        public override Color ModuleAccent { get { return Theme.Amber; } }

        private TabControl _tabs;
        private TextBox _pathBox;
        private ListView _fileList;
        private ListView _diskList;
        private ListView _procList;
        private TextBox _sysInfoBox;
        private string _currentDir = "";
        private string _clipPath = "";
        private bool _clipCut = false;
        private Action<string> _openFileInApp;

        [DllImport("user32.dll")]
        private static extern bool LockWorkStation();

        public WinSuiteModule(Action<string> openFileInApp)
        {
            _openFileInApp = openFileInApp;

            _tabs = new TabControl();
            _tabs.Dock = DockStyle.Fill;
            _tabs.Font = Theme.SubFont;

            _tabs.TabPages.Add(BuildExplorerTab());
            _tabs.TabPages.Add(BuildDiskTab());
            _tabs.TabPages.Add(BuildTaskTab());
            _tabs.TabPages.Add(BuildSystemPowerTab());

            this.Controls.Add(_tabs);
        }

        public override void OnActivated()
        {
            if (string.IsNullOrEmpty(_currentDir)) NavigateTo(AppPaths.BaseDir);
            RefreshDisks();
            RefreshProcesses();
            RefreshSysInfo();
        }

        private TabPage BuildExplorerTab()
        {
            TabPage tp = new TabPage("File Explorer");
            tp.BackColor = Theme.Bg;

            FlowLayoutPanel bar = new FlowLayoutPanel();
            bar.Dock = DockStyle.Top;
            bar.Height = 46;
            bar.BackColor = Theme.Panel;
            bar.Padding = new Padding(6);

            Button upBtn = Theme.MakeButton("Up", Theme.Accent, 56, 32);
            upBtn.Click += delegate
            {
                try
                {
                    DirectoryInfo p = Directory.GetParent(_currentDir);
                    if (p != null) NavigateTo(p.FullName);
                }
                catch { }
            };

            Button romsBtn = Theme.MakeButton("ROMS", Theme.Green, 68, 32);
            romsBtn.Click += delegate { NavigateTo(AppPaths.RomsDir); };

            Button cBtn = Theme.MakeButton("C:\\", Theme.Muted, 48, 32);
            cBtn.Click += delegate { NavigateTo("C:\\"); };

            _pathBox = Theme.MakeTextBox("", 340);
            _pathBox.Height = 30;
            _pathBox.KeyDown += delegate(object s, KeyEventArgs e)
            {
                if (e.KeyCode == Keys.Enter) NavigateTo(_pathBox.Text.Trim());
            };

            Button goBtn = Theme.MakeButton("Go", Theme.Accent, 50, 32);
            goBtn.Click += delegate { NavigateTo(_pathBox.Text.Trim()); };

            Button newDirBtn = Theme.MakeButton("+ Folder", Theme.Green, 86, 32);
            newDirBtn.Click += delegate
            {
                string name = PromptInput("New Folder Name", "NewFolder");
                if (!string.IsNullOrEmpty(name))
                {
                    try { Directory.CreateDirectory(Path.Combine(_currentDir, name)); NavigateTo(_currentDir); }
                    catch (Exception ex) { MessageBox.Show(ex.Message); }
                }
            };

            Button copyBtn = Theme.MakeButton("Copy", Theme.Accent, 64, 32);
            copyBtn.Click += delegate { StageClip(false); };

            Button cutBtn = Theme.MakeButton("Cut", Theme.Amber, 56, 32);
            cutBtn.Click += delegate { StageClip(true); };

            Button pasteBtn = Theme.MakeButton("Paste", Theme.Green, 66, 32);
            pasteBtn.Click += delegate { DoPaste(); };

            Button delBtn = Theme.MakeButton("Delete", Theme.Red, 72, 32);
            delBtn.Click += delegate { DoDelete(); };

            bar.Controls.AddRange(new Control[] { upBtn, romsBtn, cBtn, _pathBox, goBtn, newDirBtn, copyBtn, cutBtn, pasteBtn, delBtn });

            _fileList = new ListView();
            _fileList.Dock = DockStyle.Fill;
            Theme.StyleListView(_fileList);
            _fileList.Columns.Add("Name", 380);
            _fileList.Columns.Add("Type", 110);
            _fileList.Columns.Add("Size", 120);
            _fileList.Columns.Add("Modified", 170);
            _fileList.DoubleClick += delegate { OpenSelected(); };

            tp.Controls.Add(_fileList);
            tp.Controls.Add(bar);
            return tp;
        }

        private void NavigateTo(string dir)
        {
            if (string.IsNullOrEmpty(dir) || !Directory.Exists(dir)) return;
            _currentDir = dir;
            _pathBox.Text = dir;
            _fileList.BeginUpdate();
            _fileList.Items.Clear();
            try
            {
                foreach (string d in Directory.GetDirectories(dir))
                {
                    DirectoryInfo di = new DirectoryInfo(d);
                    ListViewItem it = new ListViewItem("[DIR] " + di.Name);
                    it.Tag = di.FullName;
                    it.ForeColor = Theme.Accent;
                    it.SubItems.Add("Folder");
                    it.SubItems.Add("");
                    it.SubItems.Add(di.LastWriteTime.ToString("yyyy-MM-dd HH:mm"));
                    _fileList.Items.Add(it);
                }
                foreach (string f in Directory.GetFiles(dir))
                {
                    FileInfo fi = new FileInfo(f);
                    ListViewItem it = new ListViewItem(fi.Name);
                    it.Tag = fi.FullName;
                    it.SubItems.Add(fi.Extension.ToUpperInvariant());
                    it.SubItems.Add(FormatBytes(fi.Length));
                    it.SubItems.Add(fi.LastWriteTime.ToString("yyyy-MM-dd HH:mm"));
                    _fileList.Items.Add(it);
                }
            }
            catch (Exception ex)
            {
                ListViewItem err = new ListViewItem("Access denied: " + ex.Message);
                err.ForeColor = Theme.Red;
                _fileList.Items.Add(err);
            }
            _fileList.EndUpdate();
        }

        private void OpenSelected()
        {
            if (_fileList.SelectedItems.Count == 0) return;
            string p = _fileList.SelectedItems[0].Tag as string;
            if (string.IsNullOrEmpty(p)) return;
            if (Directory.Exists(p)) { NavigateTo(p); return; }
            string ext = Path.GetExtension(p).ToLowerInvariant();
            if (ext == ".nes" || ext == ".gb" || ext == ".gbc" || ext == ".ch8" || ext == ".c8" ||
                ext == ".png" || ext == ".jpg" || ext == ".jpeg" || ext == ".bmp" ||
                ext == ".txt" || ext == ".cs" || ext == ".c" || ext == ".h" || ext == ".py" ||
                ext == ".cmd" || ext == ".json" || ext == ".xml" || ext == ".md" || ext == ".cfg" || ext == ".log")
            {
                if (_openFileInApp != null) { _openFileInApp(p); return; }
            }
            try { Process.Start(p); } catch (Exception ex) { MessageBox.Show(ex.Message); }
        }

        private void StageClip(bool cut)
        {
            if (_fileList.SelectedItems.Count == 0) return;
            _clipPath = _fileList.SelectedItems[0].Tag as string ?? "";
            _clipCut = cut;
        }

        private void DoPaste()
        {
            if (string.IsNullOrEmpty(_clipPath) || !File.Exists(_clipPath)) return;
            try
            {
                string dst = Path.Combine(_currentDir, Path.GetFileName(_clipPath));
                if (_clipCut) { File.Move(_clipPath, dst); _clipPath = ""; }
                else File.Copy(_clipPath, dst, true);
                NavigateTo(_currentDir);
            }
            catch (Exception ex) { MessageBox.Show(ex.Message); }
        }

        private void DoDelete()
        {
            if (_fileList.SelectedItems.Count == 0) return;
            string p = _fileList.SelectedItems[0].Tag as string;
            if (string.IsNullOrEmpty(p)) return;
            if (MessageBox.Show("Delete:\n" + p + " ?", "Confirm Delete", MessageBoxButtons.YesNo, MessageBoxIcon.Warning) != DialogResult.Yes)
                return;
            try
            {
                if (Directory.Exists(p)) Directory.Delete(p, true);
                else if (File.Exists(p)) File.Delete(p);
                NavigateTo(_currentDir);
            }
            catch (Exception ex) { MessageBox.Show(ex.Message); }
        }

        private TabPage BuildDiskTab()
        {
            TabPage tp = new TabPage("Disk Manager");
            tp.BackColor = Theme.Bg;

            FlowLayoutPanel bar = new FlowLayoutPanel();
            bar.Dock = DockStyle.Top;
            bar.Height = 46;
            bar.BackColor = Theme.Panel;
            bar.Padding = new Padding(6);

            Button refBtn = Theme.MakeButton("Refresh Drives", Theme.Accent, 130, 32);
            refBtn.Click += delegate { RefreshDisks(); };
            Button openBtn = Theme.MakeButton("Open in Explorer", Theme.Green, 140, 32);
            openBtn.Click += delegate
            {
                if (_diskList.SelectedItems.Count > 0)
                {
                    NavigateTo(_diskList.SelectedItems[0].Text);
                    _tabs.SelectedIndex = 0;
                }
            };
            Button dmBtn = Theme.MakeButton("Windows DiskMgmt", Theme.Amber, 160, 32);
            dmBtn.Click += delegate { try { Process.Start("diskmgmt.msc"); } catch { } };

            bar.Controls.AddRange(new Control[] { refBtn, openBtn, dmBtn });

            _diskList = new ListView();
            _diskList.Dock = DockStyle.Fill;
            Theme.StyleListView(_diskList);
            _diskList.Columns.Add("Drive", 80);
            _diskList.Columns.Add("Label", 150);
            _diskList.Columns.Add("Type", 110);
            _diskList.Columns.Add("FS", 80);
            _diskList.Columns.Add("Total", 120);
            _diskList.Columns.Add("Free", 120);
            _diskList.Columns.Add("Used %", 100);

            tp.Controls.Add(_diskList);
            tp.Controls.Add(bar);
            return tp;
        }

        private void RefreshDisks()
        {
            _diskList.Items.Clear();
            foreach (DriveInfo d in DriveInfo.GetDrives())
            {
                ListViewItem it = new ListViewItem(d.Name);
                try
                {
                    if (d.IsReady)
                    {
                        double pct = d.TotalSize > 0 ? 100.0 * (d.TotalSize - d.AvailableFreeSpace) / d.TotalSize : 0;
                        it.SubItems.Add(d.VolumeLabel);
                        it.SubItems.Add(d.DriveType.ToString());
                        it.SubItems.Add(d.DriveFormat);
                        it.SubItems.Add(FormatBytes(d.TotalSize));
                        it.SubItems.Add(FormatBytes(d.AvailableFreeSpace));
                        it.SubItems.Add(string.Format("{0:0.0}%", pct));
                    }
                    else
                    {
                        it.SubItems.Add("(Not ready)");
                        it.SubItems.Add(d.DriveType.ToString());
                    }
                }
                catch { }
                _diskList.Items.Add(it);
            }
        }

        private TabPage BuildTaskTab()
        {
            TabPage tp = new TabPage("Task Manager");
            tp.BackColor = Theme.Bg;

            FlowLayoutPanel bar = new FlowLayoutPanel();
            bar.Dock = DockStyle.Top;
            bar.Height = 46;
            bar.BackColor = Theme.Panel;
            bar.Padding = new Padding(6);

            Button refBtn = Theme.MakeButton("Refresh", Theme.Accent, 96, 32);
            refBtn.Click += delegate { RefreshProcesses(); };

            Button killBtn = Theme.MakeButton("End Process", Theme.Red, 120, 32);
            killBtn.Click += delegate
            {
                if (_procList.SelectedItems.Count == 0) return;
                int pid = (int)_procList.SelectedItems[0].Tag;
                string pname = _procList.SelectedItems[0].Text;
                if (MessageBox.Show("Kill process " + pname + " (PID " + pid + ")?", "Confirm", MessageBoxButtons.YesNo) == DialogResult.Yes)
                {
                    try { Process.GetProcessById(pid).Kill(); RefreshProcesses(); }
                    catch (Exception ex) { MessageBox.Show(ex.Message); }
                }
            };

            bar.Controls.AddRange(new Control[] { refBtn, killBtn });

            _procList = new ListView();
            _procList.Dock = DockStyle.Fill;
            Theme.StyleListView(_procList);
            _procList.Columns.Add("Process Name", 240);
            _procList.Columns.Add("PID", 80);
            _procList.Columns.Add("Memory (RAM)", 130);
            _procList.Columns.Add("Threads", 80);
            _procList.Columns.Add("Window Title", 260);

            tp.Controls.Add(_procList);
            tp.Controls.Add(bar);
            return tp;
        }

        private void RefreshProcesses()
        {
            _procList.BeginUpdate();
            _procList.Items.Clear();
            try
            {
                Process[] procs = Process.GetProcesses();
                Array.Sort(procs, delegate(Process a, Process b)
                {
                    try { return b.WorkingSet64.CompareTo(a.WorkingSet64); } catch { return 0; }
                });
                int limit = Math.Min(procs.Length, 80);
                for (int i = 0; i < limit; i++)
                {
                    Process p = procs[i];
                    try
                    {
                        ListViewItem it = new ListViewItem(p.ProcessName);
                        it.Tag = p.Id;
                        it.SubItems.Add(p.Id.ToString());
                        it.SubItems.Add(FormatBytes(p.WorkingSet64));
                        it.SubItems.Add(p.Threads.Count.ToString());
                        it.SubItems.Add(p.MainWindowTitle);
                        _procList.Items.Add(it);
                    }
                    catch { }
                }
            }
            catch { }
            _procList.EndUpdate();
        }

        private TabPage BuildSystemPowerTab()
        {
            TabPage tp = new TabPage("System & Power");
            tp.BackColor = Theme.Bg;
            tp.Padding = new Padding(14);

            FlowLayoutPanel pwr = new FlowLayoutPanel();
            pwr.Dock = DockStyle.Top;
            pwr.Height = 56;
            pwr.BackColor = Theme.Panel;
            pwr.Padding = new Padding(8);

            Button lockBtn = Theme.MakePrimaryButton("Lock Screen", Theme.Accent, 120, 38);
            lockBtn.Click += delegate { try { LockWorkStation(); } catch { } };

            Button sleepBtn = Theme.MakePrimaryButton("Sleep / Standby", Theme.Accent2, 140, 38);
            sleepBtn.Click += delegate { try { Application.SetSuspendState(PowerState.Suspend, false, false); } catch { } };

            Button rebootBtn = Theme.MakePrimaryButton("Reboot", Theme.Amber, 100, 38);
            rebootBtn.Click += delegate
            {
                if (MessageBox.Show("Reboot Surface 2 now?", "Power", MessageBoxButtons.YesNo) == DialogResult.Yes)
                    Process.Start("shutdown", "/r /t 0");
            };

            Button shutBtn = Theme.MakePrimaryButton("Shutdown", Theme.Red, 110, 38);
            shutBtn.Click += delegate
            {
                if (MessageBox.Show("Shutdown Surface 2 now?", "Power", MessageBoxButtons.YesNo) == DialogResult.Yes)
                    Process.Start("shutdown", "/s /t 0");
            };

            Button oskBtn = Theme.MakeButton("Touch Keyboard", Theme.Green, 130, 38);
            oskBtn.Click += delegate
            {
                try { Process.Start("tabtip.exe"); }
                catch { try { Process.Start("osk.exe"); } catch { } }
            };

            Button cmdBtn = Theme.MakeButton("CMD Shell", Theme.Muted, 100, 38);
            cmdBtn.Click += delegate { try { Process.Start("cmd.exe"); } catch { } };

            pwr.Controls.AddRange(new Control[] { lockBtn, sleepBtn, rebootBtn, shutBtn, oskBtn, cmdBtn });

            _sysInfoBox = new TextBox();
            _sysInfoBox.Dock = DockStyle.Fill;
            _sysInfoBox.Multiline = true;
            _sysInfoBox.ReadOnly = true;
            _sysInfoBox.ScrollBars = ScrollBars.Vertical;
            _sysInfoBox.BackColor = Theme.Bg;
            _sysInfoBox.ForeColor = Theme.Text;
            _sysInfoBox.Font = Theme.MonoFont;

            tp.Controls.Add(_sysInfoBox);
            tp.Controls.Add(pwr);
            return tp;
        }

        private void RefreshSysInfo()
        {
            StringBuilder sb = new StringBuilder();
            sb.AppendLine("=== Surface2Hub System Information ===");
            sb.AppendLine("Machine Name  : " + Environment.MachineName);
            sb.AppendLine("OS Version    : " + Environment.OSVersion);
            sb.AppendLine("Architecture  : " + Environment.GetEnvironmentVariable("PROCESSOR_ARCHITECTURE"));
            sb.AppendLine("CPU Cores     : " + Environment.ProcessorCount);
            sb.AppendLine(".NET Runtime  : " + Environment.Version);
            sb.AppendLine("Screen        : " + Screen.PrimaryScreen.Bounds.Width + "x" + Screen.PrimaryScreen.Bounds.Height);
            sb.AppendLine("Local IPv4    : " + NetHelper.GetLocalIPv4());
            PowerStatus ps = SystemInformation.PowerStatus;
            sb.AppendLine(string.Format("Battery       : {0:0}% ({1}, {2})",
                ps.BatteryLifePercent * 100f, ps.PowerLineStatus, ps.BatteryChargeStatus));
            sb.AppendLine("App Directory : " + AppPaths.BaseDir);
            sb.AppendLine("ROMS Folder   : " + AppPaths.RomsDir);
            sb.AppendLine();
            sb.AppendLine("=== Network Interfaces ===");
            try
            {
                foreach (NetworkInterface ni in NetworkInterface.GetAllNetworkInterfaces())
                {
                    if (ni.OperationalStatus != OperationalStatus.Up) continue;
                    string ips = "";
                    foreach (UnicastIPAddressInformation ua in ni.GetIPProperties().UnicastAddresses)
                        if (ua.Address.AddressFamily == AddressFamily.InterNetwork)
                            ips += ua.Address + " ";
                    sb.AppendLine(string.Format("  {0,-28} {1,-12} MAC={2}  IP={3}",
                        ni.Name, ni.NetworkInterfaceType, ni.GetPhysicalAddress(), ips));
                }
            }
            catch { }
            _sysInfoBox.Text = sb.ToString();
        }

        public static string FormatBytes(long bytes)
        {
            string[] u = { "B", "KB", "MB", "GB", "TB" };
            double v = bytes;
            int idx = 0;
            while (v >= 1024 && idx < u.Length - 1) { v /= 1024; idx++; }
            return string.Format("{0:0.##} {1}", v, u[idx]);
        }

        public static string PromptInput(string title, string defVal)
        {
            Form f = new Form();
            f.Text = title;
            f.Width = 380;
            f.Height = 150;
            f.StartPosition = FormStartPosition.CenterParent;
            f.BackColor = Theme.Panel;
            f.ForeColor = Theme.Text;
            f.FormBorderStyle = FormBorderStyle.FixedDialog;
            f.MaximizeBox = false;
            f.MinimizeBox = false;

            TextBox tb = Theme.MakeTextBox(defVal, 330);
            tb.Location = new Point(16, 18);
            Button ok = Theme.MakePrimaryButton("OK", Theme.Accent, 90, 32);
            ok.Location = new Point(156, 62);
            ok.DialogResult = DialogResult.OK;
            Button cancel = Theme.MakeButton("Cancel", Theme.Muted, 90, 32);
            cancel.Location = new Point(256, 62);
            cancel.DialogResult = DialogResult.Cancel;

            f.Controls.AddRange(new Control[] { tb, ok, cancel });
            f.AcceptButton = ok;
            f.CancelButton = cancel;
            return f.ShowDialog() == DialogResult.OK ? tb.Text.Trim() : "";
        }
    }

    // =========================================================================
    // 3. ENGINEERING & NETWORK TOOLBOX + WI-FI FILE / ROM DROP HTTP SERVER
    // =========================================================================
    public class ToolboxModule : HubModule
    {
        public override string ModuleId { get { return "toolbox"; } }
        public override string ModuleTitle { get { return "Network & Tools"; } }
        public override string ModuleIcon { get { return "N"; } }
        public override string ModuleDescription { get { return "LAN/Port Scanner, Ping, Wi-Fi RSSI, WOL & Web File Drop"; } }
        public override Color ModuleAccent { get { return Theme.Green; } }

        private TextBox _outBox;
        private TextBox _hostBox;
        private TextBox _macBox;
        private TextBox _portsBox;
        private Label _dropLbl;
        private Button _dropBtn;
        private TcpListener _httpListener;
        private volatile bool _httpRunning;
        private int _httpPort = 8080;

        public ToolboxModule()
        {
            Panel top = new Panel();
            top.Dock = DockStyle.Top;
            top.Height = 148;
            top.BackColor = Theme.Panel;
            top.Padding = new Padding(12);

            // Row 1: Ping / Port Scan / LAN Scan / Wi-Fi
            FlowLayoutPanel r1 = new FlowLayoutPanel();
            r1.Dock = DockStyle.Top;
            r1.Height = 42;

            r1.Controls.Add(Theme.MakeLabel("Target IP/Host:", Theme.BodyFont, Theme.Muted));
            _hostBox = Theme.MakeTextBox(AppConfig.Get("pc_ip", "192.168.1.1"), 150);
            r1.Controls.Add(_hostBox);

            Button pingBtn = Theme.MakePrimaryButton("Ping x4", Theme.Accent, 82, 30);
            pingBtn.Click += delegate { RunPing(_hostBox.Text.Trim()); };
            r1.Controls.Add(pingBtn);

            r1.Controls.Add(Theme.MakeLabel("Ports:", Theme.BodyFont, Theme.Muted));
            _portsBox = Theme.MakeTextBox("22,80,443,445,3389,5900,8080,8765", 190);
            r1.Controls.Add(_portsBox);

            Button portBtn = Theme.MakeButton("Port Scan", Theme.Amber, 92, 30);
            portBtn.Click += delegate { RunPortScan(_hostBox.Text.Trim(), _portsBox.Text.Trim()); };
            r1.Controls.Add(portBtn);

            Button lanBtn = Theme.MakeButton("Scan LAN /24", Theme.Green, 110, 30);
            lanBtn.Click += delegate { RunLanScan(); };
            r1.Controls.Add(lanBtn);

            Button wifiBtn = Theme.MakeButton("Wi-Fi Signal", Theme.Accent2, 105, 30);
            wifiBtn.Click += delegate { RunWifiInfo(); };
            r1.Controls.Add(wifiBtn);

            // Row 2: Wake-on-LAN & ARP / Netstat
            FlowLayoutPanel r2 = new FlowLayoutPanel();
            r2.Dock = DockStyle.Top;
            r2.Height = 42;

            r2.Controls.Add(Theme.MakeLabel("WOL MAC:", Theme.BodyFont, Theme.Muted));
            _macBox = Theme.MakeTextBox(AppConfig.Get("wol_mac", "AA:BB:CC:DD:EE:FF"), 165);
            r2.Controls.Add(_macBox);

            Button wolBtn = Theme.MakePrimaryButton("Wake PC (WOL)", Theme.Pink, 126, 30);
            wolBtn.Click += delegate
            {
                try
                {
                    string mac = _macBox.Text.Trim();
                    AppConfig.Set("wol_mac", mac);
                    NetHelper.SendWakeOnLan(mac);
                    Log("[WOL] Magic Packet sent to " + mac + " (UDP broadcast port 9 & 7)");
                }
                catch (Exception ex) { Log("[WOL ERROR] " + ex.Message); }
            };
            r2.Controls.Add(wolBtn);

            Button arpBtn = Theme.MakeButton("ARP Table", Theme.Muted, 92, 30);
            arpBtn.Click += delegate { RunCmd("arp", "-a"); };
            r2.Controls.Add(arpBtn);

            Button ipBtn = Theme.MakeButton("IPConfig", Theme.Muted, 86, 30);
            ipBtn.Click += delegate { RunCmd("ipconfig", "/all"); };
            r2.Controls.Add(ipBtn);

            Button clrBtn = Theme.MakeButton("Clear", Theme.Red, 66, 30);
            clrBtn.Click += delegate { _outBox.Clear(); };
            r2.Controls.Add(clrBtn);

            // Row 3: Wi-Fi File & ROM Drop HTTP Server
            FlowLayoutPanel r3 = new FlowLayoutPanel();
            r3.Dock = DockStyle.Top;
            r3.Height = 42;

            _dropBtn = Theme.MakePrimaryButton("Start Wi-Fi File & ROM Drop Server", Theme.Green, 260, 32);
            _dropBtn.Click += delegate { ToggleHttpServer(); };
            r3.Controls.Add(_dropBtn);

            _dropLbl = Theme.MakeLabel("Stopped — Open from phone or PC browser to upload ROMs/files wirelessly!", Theme.BodyFont, Theme.Muted);
            _dropLbl.Padding = new Padding(8, 7, 0, 0);
            r3.Controls.Add(_dropLbl);

            top.Controls.Add(r3);
            top.Controls.Add(r2);
            top.Controls.Add(r1);

            _outBox = new TextBox();
            _outBox.Dock = DockStyle.Fill;
            _outBox.Multiline = true;
            _outBox.ReadOnly = true;
            _outBox.ScrollBars = ScrollBars.Both;
            _outBox.BackColor = Theme.Bg;
            _outBox.ForeColor = Color.FromArgb(167, 243, 208);
            _outBox.Font = Theme.MonoFont;

            this.Controls.Add(_outBox);
            this.Controls.Add(top);
        }

        private void Log(string msg)
        {
            if (this.IsDisposed) return;
            if (this.InvokeRequired) { try { this.BeginInvoke((Action<string>)Log, msg); } catch { } return; }
            _outBox.AppendText(DateTime.Now.ToString("[HH:mm:ss] ") + msg + Environment.NewLine);
        }

        private void RunPing(string host)
        {
            if (string.IsNullOrEmpty(host)) return;
            ThreadPool.QueueUserWorkItem(delegate
            {
                Log("Pinging " + host + "...");
                using (Ping p = new Ping())
                {
                    for (int i = 0; i < 4; i++)
                    {
                        try
                        {
                            PingReply r = p.Send(host, 1200);
                            if (r.Status == IPStatus.Success)
                                Log(string.Format("  Reply from {0}: bytes={1} time={2}ms TTL={3}",
                                    r.Address, r.Buffer.Length, r.RoundtripTime, r.Options != null ? r.Options.Ttl : 0));
                            else
                                Log("  " + r.Status);
                        }
                        catch (Exception ex) { Log("  Error: " + ex.Message); break; }
                        Thread.Sleep(250);
                    }
                }
            });
        }

        private void RunPortScan(string host, string portList)
        {
            if (string.IsNullOrEmpty(host)) return;
            ThreadPool.QueueUserWorkItem(delegate
            {
                Log("Scanning TCP ports on " + host + "...");
                string[] parts = portList.Split(new char[] { ',', ';', ' ' }, StringSplitOptions.RemoveEmptyEntries);
                foreach (string s in parts)
                {
                    int port;
                    if (!int.TryParse(s, out port) || port < 1 || port > 65535) continue;
                    try
                    {
                        using (TcpClient tc = new TcpClient())
                        {
                            IAsyncResult ar = tc.BeginConnect(host, port, null, null);
                            bool ok = ar.AsyncWaitHandle.WaitOne(450, false);
                            if (ok && tc.Connected)
                            {
                                tc.EndConnect(ar);
                                Log(string.Format("  [OPEN]   {0}:{1}", host, port));
                            }
                            else
                            {
                                Log(string.Format("  [closed] {0}:{1}", host, port));
                            }
                        }
                    }
                    catch { Log(string.Format("  [closed] {0}:{1}", host, port)); }
                }
                Log("Port scan done.");
            });
        }

        private void RunLanScan()
        {
            ThreadPool.QueueUserWorkItem(delegate
            {
                string myIp = NetHelper.GetLocalIPv4();
                int lastDot = myIp.LastIndexOf('.');
                if (lastDot < 0) { Log("No LAN IPv4 detected."); return; }
                string prefix = myIp.Substring(0, lastDot + 1);
                Log("Scanning subnet " + prefix + "1 .. " + prefix + "254 (this takes ~4s)...");
                int found = 0;
                CountdownEvent done = new CountdownEvent(254);
                for (int i = 1; i <= 254; i++)
                {
                    string ip = prefix + i;
                    ThreadPool.QueueUserWorkItem(delegate(object st)
                    {
                        string target = (string)st;
                        try
                        {
                            using (Ping p = new Ping())
                            {
                                PingReply r = p.Send(target, 350);
                                if (r.Status == IPStatus.Success)
                                {
                                    Interlocked.Increment(ref found);
                                    string hname = "";
                                    try { hname = Dns.GetHostEntry(target).HostName; } catch { }
                                    Log(string.Format("  [ALIVE] {0,-15} {1,3}ms  {2}", target, r.RoundtripTime, hname));
                                }
                            }
                        }
                        catch { }
                        finally { done.Signal(); }
                    }, ip);
                }
                done.Wait(8000);
                Log("LAN scan complete: " + found + " active device(s).");
            });
        }

        private void RunWifiInfo()
        {
            RunCmd("netsh", "wlan show interfaces");
            RunCmd("netsh", "wlan show networks mode=bssid");
        }

        private void RunCmd(string exe, string args)
        {
            ThreadPool.QueueUserWorkItem(delegate
            {
                try
                {
                    ProcessStartInfo psi = new ProcessStartInfo(exe, args);
                    psi.UseShellExecute = false;
                    psi.RedirectStandardOutput = true;
                    psi.CreateNoWindow = true;
                    using (Process p = Process.Start(psi))
                    {
                        string text = p.StandardOutput.ReadToEnd();
                        p.WaitForExit(5000);
                        Log("=== " + exe + " " + args + " ===\r\n" + text);
                    }
                }
                catch (Exception ex) { Log("Error running " + exe + ": " + ex.Message); }
            });
        }

        private void ToggleHttpServer()
        {
            if (_httpRunning)
            {
                StopHttpServer();
                return;
            }
            try
            {
                _httpListener = new TcpListener(IPAddress.Any, _httpPort);
                _httpListener.Start();
                _httpRunning = true;
                string url = "http://" + NetHelper.GetLocalIPv4() + ":" + _httpPort + "/";
                _dropBtn.Text = "Stop Wi-Fi File Drop Server";
                _dropBtn.BackColor = Theme.Red;
                _dropLbl.Text = "LIVE at " + url + "  (upload ROMs directly to ROMS\\)";
                _dropLbl.ForeColor = Theme.Green;
                Log("Wi-Fi ROM & File Drop HTTP server listening at " + url);

                Thread t = new Thread(HttpAcceptLoop);
                t.IsBackground = true;
                t.Start();
            }
            catch (Exception ex)
            {
                Log("Failed to start HTTP server: " + ex.Message);
            }
        }

        public void StopHttpServer()
        {
            _httpRunning = false;
            try { if (_httpListener != null) _httpListener.Stop(); } catch { }
            _httpListener = null;
            if (!this.IsDisposed)
            {
                try
                {
                    this.BeginInvoke((Action)delegate
                    {
                        _dropBtn.Text = "Start Wi-Fi File & ROM Drop Server";
                        _dropBtn.BackColor = Theme.Green;
                        _dropLbl.Text = "Stopped";
                        _dropLbl.ForeColor = Theme.Muted;
                    });
                }
                catch { }
            }
        }

        private void HttpAcceptLoop()
        {
            while (_httpRunning)
            {
                try
                {
                    TcpClient c = _httpListener.AcceptTcpClient();
                    ThreadPool.QueueUserWorkItem(HandleHttpClient, c);
                }
                catch { if (!_httpRunning) break; }
            }
        }

        private void HandleHttpClient(object state)
        {
            using (TcpClient client = (TcpClient)state)
            {
                try
                {
                    client.ReceiveTimeout = 10000;
                    NetworkStream ns = client.GetStream();
                    MemoryStream reqBuf = new MemoryStream();
                    byte[] tmp = new byte[4096];
                    int headerEnd = -1;
                    int contentLen = 0;

                    while (reqBuf.Length < 16 * 1024 * 1024)
                    {
                        int n = ns.Read(tmp, 0, tmp.Length);
                        if (n <= 0) break;
                        reqBuf.Write(tmp, 0, n);
                        byte[] arr = reqBuf.ToArray();
                        if (headerEnd < 0)
                        {
                            headerEnd = FindBytes(arr, new byte[] { 13, 10, 13, 10 }, 0);
                            if (headerEnd >= 0)
                            {
                                string hdrText = Encoding.ASCII.GetString(arr, 0, headerEnd);
                                foreach (string line in hdrText.Split(new string[] { "\r\n" }, StringSplitOptions.None))
                                {
                                    if (line.StartsWith("Content-Length:", StringComparison.OrdinalIgnoreCase))
                                        int.TryParse(line.Substring(15).Trim(), out contentLen);
                                }
                            }
                        }
                        if (headerEnd >= 0 && reqBuf.Length >= headerEnd + 4 + contentLen)
                            break;
                    }

                    byte[] full = reqBuf.ToArray();
                    if (headerEnd < 0) return;
                    string headers = Encoding.ASCII.GetString(full, 0, headerEnd);
                    string firstLine = headers.Split(new string[] { "\r\n" }, StringSplitOptions.None)[0];

                    if (firstLine.StartsWith("POST /upload", StringComparison.OrdinalIgnoreCase))
                    {
                        string fname = "uploaded_" + DateTime.Now.ToString("HHmmss") + ".bin";
                        int q = firstLine.IndexOf("name=");
                        if (q > 0)
                        {
                            int sp = firstLine.IndexOf(' ', q);
                            if (sp > q) fname = Uri.UnescapeDataString(firstLine.Substring(q + 5, sp - q - 5));
                        }
                        fname = Path.GetFileName(fname);
                        if (string.IsNullOrEmpty(fname)) fname = "upload.bin";
                        byte[] body = new byte[Math.Max(0, full.Length - (headerEnd + 4))];
                        Buffer.BlockCopy(full, headerEnd + 4, body, 0, body.Length);
                        string dst = Path.Combine(AppPaths.RomsDir, fname);
                        File.WriteAllBytes(dst, body);
                        Log("[ROM DROP] Received " + fname + " (" + body.Length + " bytes) -> ROMS\\");
                        SendHttp(ns, "200 OK", "text/plain", Encoding.UTF8.GetBytes("Uploaded " + fname + " (" + body.Length + " bytes) to ROMS\\"));
                        return;
                    }

                    StringBuilder html = new StringBuilder();
                    html.Append("<!doctype html><html><head><meta charset='utf-8'><meta name='viewport' content='width=device-width,initial-scale=1'>");
                    html.Append("<title>Surface2Hub Wi-Fi Drop</title><style>body{font-family:sans-serif;background:#0e1118;color:#f1f5f9;max-width:600px;margin:24px auto;padding:16px}");
                    html.Append(".card{background:#1e2534;padding:18px;border-radius:12px;margin-bottom:16px}button{background:#22c55e;color:#fff;border:0;padding:12px 20px;border-radius:8px;font-size:16px;cursor:pointer}");
                    html.Append("li{padding:4px 0;color:#94a3b8}</style></head><body><h2>Surface 2 Wi-Fi ROM & File Drop</h2><div class='card'>");
                    html.Append("<p>Select any .NES, .GB, .GBC, .CH8, image, or text file to send wirelessly to Surface 2:</p>");
                    html.Append("<input type='file' id='f'><br><br><button onclick='up()'>Upload to Surface 2</button><p id='st'></p></div>");
                    html.Append("<div class='card'><h3>Files in ROMS\\</h3><ul>");
                    foreach (string f in Directory.GetFiles(AppPaths.RomsDir))
                        html.Append("<li>" + WebUtility.HtmlEncode(Path.GetFileName(f)) + " (" + new FileInfo(f).Length + " bytes)</li>");
                    html.Append("</ul></div><script>async function up(){const f=document.getElementById('f').files[0];if(!f)return;document.getElementById('st').innerText='Uploading...';const r=await fetch('/upload?name='+encodeURIComponent(f.name),{method:'POST',body:f});document.getElementById('st').innerText=await r.text();setTimeout(()=>location.reload(),800);}</script></body></html>");
                    SendHttp(ns, "200 OK", "text/html; charset=utf-8", Encoding.UTF8.GetBytes(html.ToString()));
                }
                catch { }
            }
        }

        private static void SendHttp(NetworkStream ns, string status, string ctype, byte[] body)
        {
            string hdr = "HTTP/1.1 " + status + "\r\nContent-Type: " + ctype + "\r\nContent-Length: " + body.Length + "\r\nConnection: close\r\n\r\n";
            byte[] hb = Encoding.ASCII.GetBytes(hdr);
            ns.Write(hb, 0, hb.Length);
            ns.Write(body, 0, body.Length);
        }

        private static int FindBytes(byte[] hay, byte[] needle, int start)
        {
            for (int i = start; i <= hay.Length - needle.Length; i++)
            {
                bool ok = true;
                for (int j = 0; j < needle.Length; j++)
                    if (hay[i + j] != needle[j]) { ok = false; break; }
                if (ok) return i;
            }
            return -1;
        }
    }
}
