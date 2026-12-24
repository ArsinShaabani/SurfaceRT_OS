using System;
using System.Collections.Generic;
using System.Drawing;
using System.IO;
using System.Net;
using System.Net.Sockets;
using System.Text;
using System.Threading;
using System.Windows.Forms;

namespace Surface2Hub
{
    /// <summary>
    /// Interactive Keyboard + USB Gamepad Key-Mapping Dialog.
    /// Click [Bind Key] or [Bind Pad] on any action, then press your Keyboard key or USB Controller button/stick!
    /// Saves automatically into Surface2Hub.cfg.
    /// </summary>
    public class GamepadRemapDialog : Form
    {
        private readonly Button[] _keyBtns;
        private readonly Button[] _padBtns;
        private readonly Label _statusLbl;
        private readonly Label _padLiveLbl;
        private readonly System.Windows.Forms.Timer _pollTimer;

        private int _listeningIdx = -1;
        private bool _listeningPad = false;

        public GamepadRemapDialog()
        {
            this.Text = "Gamepad & Keyboard Controls — Surface2Hub";
            this.Size = new Size(680, 680);
            this.StartPosition = FormStartPosition.CenterParent;
            this.FormBorderStyle = FormBorderStyle.FixedDialog;
            this.MaximizeBox = false;
            this.MinimizeBox = false;
            this.BackColor = Theme.Bg;
            this.ForeColor = Theme.Text;
            this.KeyPreview = true;

            int count = InputMapper.ActionIds.Length;
            _keyBtns = new Button[count];
            _padBtns = new Button[count];

            Panel hdr = new Panel { Dock = DockStyle.Top, Height = 64, BackColor = Theme.Panel, Padding = new Padding(14, 10, 14, 8) };
            Label title = Theme.MakeLabel("Keyboard & USB Gamepad Key Mapping", Theme.TitleFont, Color.White);
            title.Location = new Point(14, 8);
            _padLiveLbl = Theme.MakeLabel("Checking USB Gamepad...", Theme.BodyFont, Theme.Accent);
            _padLiveLbl.Location = new Point(16, 38);
            hdr.Controls.Add(title);
            hdr.Controls.Add(_padLiveLbl);

            Panel list = new Panel { Dock = DockStyle.Fill, AutoScroll = true, BackColor = Theme.Bg, Padding = new Padding(14) };

            Label col1 = Theme.MakeLabel("Action", Theme.BoldBodyFont, Theme.Muted); col1.Location = new Point(18, 10);
            Label col2 = Theme.MakeLabel("Keyboard Key", Theme.BoldBodyFont, Theme.Accent); col2.Location = new Point(250, 10);
            Label col3 = Theme.MakeLabel("USB Gamepad Button / D-Pad", Theme.BoldBodyFont, Theme.Green); col3.Location = new Point(430, 10);
            list.Controls.AddRange(new Control[] { col1, col2, col3 });

            int y = 38;
            for (int i = 0; i < count; i++)
            {
                int idx = i;
                Label al = Theme.MakeLabel(InputMapper.ActionLabels[i], Theme.BoldBodyFont, i >= 8 ? Theme.Amber : Color.White);
                al.Location = new Point(18, y + 7);

                Button kb = Theme.MakeButton(InputMapper.GetKey(i).ToString(), Theme.Accent, 160, 30);
                kb.Location = new Point(246, y);
                kb.Click += delegate { StartCapture(idx, false); };
                _keyBtns[i] = kb;

                Button pb = Theme.MakeButton(InputMapper.FormatPadCode(InputMapper.GetPad(i)), Theme.Green, 195, 30);
                pb.Location = new Point(426, y);
                pb.Click += delegate { StartCapture(idx, true); };
                _padBtns[i] = pb;

                list.Controls.AddRange(new Control[] { al, kb, pb });
                y += 36;
            }

            Panel bot = new Panel { Dock = DockStyle.Bottom, Height = 72, BackColor = Theme.Panel, Padding = new Padding(12) };
            _statusLbl = Theme.MakeLabel("Click any button to remap. Tip: Hold SELECT + START on Gamepad anytime to toggle Fullscreen!", Theme.SmallFont, Theme.Muted);
            _statusLbl.Location = new Point(14, 8);

            Button resetBtn = Theme.MakeButton("Reset Defaults", Theme.Amber, 130, 32);
            resetBtn.Location = new Point(14, 32);
            resetBtn.Click += delegate
            {
                CancelCapture();
                InputMapper.ResetDefaults();
                RefreshAllButtons();
                _statusLbl.Text = "Restored default Keyboard & Gamepad controls.";
            };

            Button clearBtn = Theme.MakeButton("Unbind Selected", Theme.Red, 130, 32);
            clearBtn.Location = new Point(154, 32);
            clearBtn.Click += delegate
            {
                if (_listeningIdx >= 0 && _listeningPad)
                {
                    InputMapper.SetPad(_listeningIdx, "NONE");
                    CancelCapture();
                    RefreshAllButtons();
                }
            };

            Button okBtn = Theme.MakePrimaryButton("Save & Close", Theme.Green, 140, 32);
            okBtn.Location = new Point(512, 32);
            okBtn.Click += delegate { this.DialogResult = DialogResult.OK; this.Close(); };

            bot.Controls.AddRange(new Control[] { _statusLbl, resetBtn, clearBtn, okBtn });

            this.Controls.Add(list);
            this.Controls.Add(bot);
            this.Controls.Add(hdr);

            _pollTimer = new System.Windows.Forms.Timer { Interval = 33 };
            _pollTimer.Tick += OnPollTick;
            _pollTimer.Start();
            this.FormClosing += delegate { _pollTimer.Stop(); _pollTimer.Dispose(); };
        }

        private void StartCapture(int idx, bool pad)
        {
            RefreshAllButtons();
            _listeningIdx = idx;
            _listeningPad = pad;
            if (pad)
            {
                _padBtns[idx].Text = ">>> PRESS PAD... <<<";
                _statusLbl.Text = "Press any button or move D-Pad / Stick on your USB Gamepad for [" + InputMapper.ActionLabels[idx] + "] (Esc cancels)";
            }
            else
            {
                _keyBtns[idx].Text = ">>> PRESS KEY... <<<";
                _statusLbl.Text = "Press any Keyboard key for [" + InputMapper.ActionLabels[idx] + "] (Esc cancels)";
            }
        }

        private void CancelCapture()
        {
            _listeningIdx = -1;
            _listeningPad = false;
            RefreshAllButtons();
        }

        private void RefreshAllButtons()
        {
            for (int i = 0; i < _keyBtns.Length; i++)
            {
                _keyBtns[i].Text = InputMapper.GetKey(i).ToString();
                _padBtns[i].Text = InputMapper.FormatPadCode(InputMapper.GetPad(i));
            }
        }

        private void OnPollTick(object sender, EventArgs e)
        {
            int btns, pov, x, y;
            bool conn = UsbGamepad.PollRaw(0, out btns, out pov, out x, out y);
            _padLiveLbl.Text = conn
                ? string.Format("USB Gamepad #1 CONNECTED  |  Buttons=0x{0:X4}  POV={1}  XY=({2},{3})", btns, pov == 65535 ? -1 : pov / 100, x, y)
                : "No USB Gamepad detected on Port #1 (plug in Xbox / DirectInput / USB controller anytime)";
            _padLiveLbl.ForeColor = conn ? Theme.Green : Theme.Amber;

            if (_listeningIdx >= 0 && _listeningPad && conn)
            {
                string cap = InputMapper.CaptureGamepadPress(0);
                if (!string.IsNullOrEmpty(cap))
                {
                    InputMapper.SetPad(_listeningIdx, cap);
                    _statusLbl.Text = "Bound [" + InputMapper.ActionLabels[_listeningIdx] + "] -> " + InputMapper.FormatPadCode(cap);
                    CancelCapture();
                }
            }
        }

        protected override bool ProcessCmdKey(ref Message msg, Keys keyData)
        {
            if (_listeningIdx >= 0)
            {
                Keys k = keyData & Keys.KeyCode;
                if (k == Keys.Escape)
                {
                    CancelCapture();
                    _statusLbl.Text = "Cancelled.";
                    return true;
                }
                if (!_listeningPad)
                {
                    InputMapper.SetKey(_listeningIdx, k);
                    _statusLbl.Text = "Bound [" + InputMapper.ActionLabels[_listeningIdx] + "] -> Keyboard " + k;
                    CancelCapture();
                    return true;
                }
            }
            return base.ProcessCmdKey(ref msg, keyData);
        }
    }

    /// <summary>
    /// Zero-privilege Wi-Fi ROM Drop HTTP server (TcpListener on port 8088).
    /// Open http://&lt;Surface-IP&gt;:8088 from your phone or PC browser to upload ROMs/.ZIP/.IPS straight into ROMS\!
    /// </summary>
    public class WifiRomDropServer : IDisposable
    {
        private TcpListener _listener;
        private volatile bool _running;
        private readonly int _port;
        private readonly Action<string> _onUploaded;

        public bool IsRunning { get { return _running; } }
        public int Port { get { return _port; } }

        public WifiRomDropServer(int port, Action<string> onUploaded)
        {
            _port = port;
            _onUploaded = onUploaded;
        }

        public bool Start(out string error)
        {
            error = "";
            if (_running) return true;
            try
            {
                _listener = new TcpListener(IPAddress.Any, _port);
                _listener.Start();
                _running = true;
                Thread t = new Thread(AcceptLoop);
                t.IsBackground = true;
                t.Start();
                return true;
            }
            catch (Exception ex)
            {
                error = ex.Message;
                return false;
            }
        }

        public void Stop()
        {
            _running = false;
            try { if (_listener != null) _listener.Stop(); } catch { }
            _listener = null;
        }

        private void AcceptLoop()
        {
            while (_running)
            {
                try
                {
                    TcpClient c = _listener.AcceptTcpClient();
                    ThreadPool.QueueUserWorkItem(HandleHttp, c);
                }
                catch { if (!_running) break; }
            }
        }

        private void HandleHttp(object state)
        {
            using (TcpClient c = (TcpClient)state)
            {
                try
                {
                    c.ReceiveTimeout = 15000;
                    NetworkStream ns = c.GetStream();
                    MemoryStream hdrMs = new MemoryStream();
                    byte[] b1 = new byte[1];
                    int matched = 0;
                    while (hdrMs.Length < 16384 && ns.Read(b1, 0, 1) == 1)
                    {
                        hdrMs.WriteByte(b1[0]);
                        if ((matched == 0 || matched == 2) && b1[0] == '\r') matched++;
                        else if ((matched == 1 || matched == 3) && b1[0] == '\n') matched++;
                        else matched = 0;
                        if (matched == 4) break;
                    }
                    string hdr = Encoding.ASCII.GetString(hdrMs.ToArray());
                    string[] lines = hdr.Split(new[] { "\r\n" }, StringSplitOptions.None);
                    if (lines.Length == 0) return;
                    string req = lines[0];

                    if (req.StartsWith("POST /upload"))
                    {
                        int contentLen = 0;
                        string fileName = "uploaded.rom";
                        foreach (string ln in lines)
                        {
                            if (ln.StartsWith("Content-Length:", StringComparison.OrdinalIgnoreCase))
                                int.TryParse(ln.Substring(15).Trim(), out contentLen);
                            else if (ln.StartsWith("X-Filename:", StringComparison.OrdinalIgnoreCase))
                                fileName = Uri.UnescapeDataString(ln.Substring(11).Trim());
                        }
                        fileName = Path.GetFileName(fileName);
                        if (string.IsNullOrEmpty(fileName)) fileName = "game_" + DateTime.Now.Ticks + ".rom";

                        if (contentLen > 0 && contentLen <= 32 * 1024 * 1024)
                        {
                            byte[] data = new byte[contentLen];
                            int got = 0;
                            while (got < contentLen)
                            {
                                int n = ns.Read(data, got, contentLen - got);
                                if (n <= 0) break;
                                got += n;
                            }
                            string outPath = Path.Combine(AppPaths.RomsDir, fileName);
                            File.WriteAllBytes(outPath, data);
                            if (_onUploaded != null) _onUploaded(fileName);
                            SendText(ns, "200 OK", "text/plain", "Uploaded " + fileName + " (" + got + " bytes)!");
                            return;
                        }
                        SendText(ns, "400 Bad Request", "text/plain", "Invalid file size.");
                        return;
                    }

                    // Serve clean mobile-friendly RomM Wi-Fi Drop upload page
                    StringBuilder listHtml = new StringBuilder();
                    try
                    {
                        foreach (string f in Directory.GetFiles(AppPaths.RomsDir))
                            listHtml.Append("<li>").Append(Path.GetFileName(f)).Append("</li>");
                    }
                    catch { }

                    string html =
                        "<!doctype html><html><head><meta charset='utf-8'><meta name='viewport' content='width=device-width,initial-scale=1'>" +
                        "<title>Surface2Hub RomM Wi-Fi Drop</title>" +
                        "<style>body{font-family:Segoe UI,sans-serif;background:#0a1224;color:#f8fafc;max-width:560px;margin:24px auto;padding:16px}" +
                        ".card{background:#162240;border:1px solid #38bdf8;border-radius:18px;padding:20px;box-shadow:0 8px 24px rgba(0,0,0,.4)}" +
                        "button{background:#22c55e;color:#fff;border:none;padding:12px 22px;border-radius:12px;font-size:16px;font-weight:bold;cursor:pointer;margin-top:12px}" +
                        "input[type=file]{margin:12px 0;width:100%;color:#e2e8f0}ul{color:#94a3b8;font-size:13px;max-height:220px;overflow:auto}</style></head>" +
                        "<body><div class='card'><h2>Surface2Hub — RomM Wi-Fi Drop</h2>" +
                        "<p>Upload Sega Genesis (.md/.bin/.smd), SMS/GG, NES, Game Boy, .ZIP or .IPS directly to your Surface 2!</p>" +
                        "<input id='f' type='file' multiple><br><button onclick='up()'>Upload to Surface 2</button>" +
                        "<p id='st' style='color:#38bdf8'></p><h4>Installed in ROMS\\:</h4><ul>" + listHtml + "</ul></div>" +
                        "<script>async function up(){const fl=document.getElementById('f').files;const st=document.getElementById('st');" +
                        "for(let i=0;i<fl.length;i++){st.textContent='Uploading '+fl[i].name+'...';" +
                        "const r=await fetch('/upload',{method:'POST',headers:{'X-Filename':encodeURIComponent(fl[i].name)},body:fl[i]});" +
                        "st.textContent=await r.text();} setTimeout(()=>location.reload(),800);}</script></body></html>";
                    SendText(ns, "200 OK", "text/html; charset=utf-8", html);
                }
                catch { }
            }
        }

        private static void SendText(NetworkStream ns, string status, string ctype, string body)
        {
            byte[] b = Encoding.UTF8.GetBytes(body);
            string h = "HTTP/1.1 " + status + "\r\nContent-Type: " + ctype + "\r\nContent-Length: " + b.Length + "\r\nConnection: close\r\n\r\n";
            byte[] hb = Encoding.ASCII.GetBytes(h);
            ns.Write(hb, 0, hb.Length);
            ns.Write(b, 0, b.Length);
            ns.Flush();
        }

        public void Dispose() { Stop(); }
    }
}
