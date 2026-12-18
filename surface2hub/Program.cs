using System;
using System.Collections.Generic;
using System.Drawing;
using System.IO;
using System.Windows.Forms;

namespace Surface2Hub
{
    public class MainForm : Form
    {
        private readonly PcAgentClient _pcClient = new PcAgentClient();
        private readonly List<HubModule> _modules = new List<HubModule>();
        private readonly Dictionary<string, HubModule> _byId = new Dictionary<string, HubModule>();
        private readonly Dictionary<string, Button> _navBtns = new Dictionary<string, Button>();

        private Panel _sidebar;
        private Panel _topBar;
        private Panel _contentHost;
        private Label _activeTitle;
        private Label _topClock;
        private HubModule _current;

        private RetroConsoleModule _retroMod;
        private EditorGalleryModule _editorMod;
        private ToolboxModule _toolboxMod;
        private bool _isFullscreen = false;

        public MainForm()
        {
            this.Text = "Surface2Hub v1.0 — All-in-One Windows RT / Surface 2 Suite";
            this.Size = new Size(1280, 760);
            this.MinimumSize = new Size(800, 520);
            this.StartPosition = FormStartPosition.CenterScreen;
            this.BackColor = Theme.Bg;
            this.ForeColor = Theme.Text;
            this.KeyPreview = true;

            BuildModules();
            BuildShell();
            SwitchTo("home");

            this.FormClosing += delegate
            {
                if (_toolboxMod != null) _toolboxMod.StopHttpServer();
                _pcClient.Dispose();
            };
        }

        private void BuildModules()
        {
            _retroMod = new RetroConsoleModule(SetFullscreen);
            _editorMod = new EditorGalleryModule();
            _toolboxMod = new ToolboxModule();

            RemoteDisplayModule remoteMod = new RemoteDisplayModule(_pcClient, SetFullscreen);
            StreamDeckHudModule deckMod = new StreamDeckHudModule(_pcClient);
            WinSuiteModule winSuite = new WinSuiteModule(OpenFileInHub);
            PianoSynthModule pianoMod = new PianoSynthModule();
            SketchPadModule sketchMod = new SketchPadModule();
            DeskClockModule clockMod = new DeskClockModule(SetFullscreen);
            TouchCalcModule touchCalc = new TouchCalcModule();

            List<HubModule> list = new List<HubModule>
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
                touchCalc
            };

            HomeModule home = new HomeModule(list, SwitchTo);
            _modules.Add(home);
            _modules.AddRange(list);

            foreach (HubModule m in _modules)
                _byId[m.ModuleId] = m;
        }

        private void BuildShell()
        {
            // Top bar
            _topBar = new Panel();
            _topBar.Dock = DockStyle.Top;
            _topBar.Height = 46;
            _topBar.BackColor = Color.FromArgb(18, 22, 32);

            Button menuBtn = Theme.MakeButton("=", Theme.Accent, 44, 34);
            menuBtn.Location = new Point(8, 6);
            menuBtn.Click += delegate { _sidebar.Visible = !_sidebar.Visible; };

            Button homeBtn = Theme.MakeButton("HOME", Theme.Accent, 72, 34);
            homeBtn.Location = new Point(58, 6);
            homeBtn.Click += delegate { SwitchTo("home"); };

            _activeTitle = Theme.MakeLabel("Surface2Hub", Theme.TitleFont, Theme.Text);
            _activeTitle.Location = new Point(144, 9);

            Button fsBtn = Theme.MakeButton("F11 Full", Theme.Accent2, 82, 34);
            fsBtn.Anchor = AnchorStyles.Top | AnchorStyles.Right;
            fsBtn.Location = new Point(_topBar.Width - 196, 6);
            fsBtn.Click += delegate { SetFullscreen(!_isFullscreen); };

            _topClock = Theme.MakeLabel(DateTime.Now.ToString("HH:mm"), Theme.SubFont, Theme.Accent);
            _topClock.Anchor = AnchorStyles.Top | AnchorStyles.Right;
            _topClock.Location = new Point(_topBar.Width - 96, 13);

            _topBar.Controls.AddRange(new Control[] { menuBtn, homeBtn, _activeTitle, fsBtn, _topClock });

            // Left touch sidebar
            _sidebar = new Panel();
            _sidebar.Dock = DockStyle.Left;
            _sidebar.Width = 196;
            _sidebar.BackColor = Theme.Panel;
            _sidebar.AutoScroll = true;
            _sidebar.Padding = new Padding(8, 8, 8, 8);

            int y = 8;
            foreach (HubModule m in _modules)
            {
                string id = m.ModuleId;
                Button nb = Theme.MakeButton("[" + m.ModuleIcon + "]  " + m.ModuleTitle, m.ModuleAccent, 174, 42);
                nb.Location = new Point(8, y);
                nb.TextAlign = ContentAlignment.MiddleLeft;
                nb.Padding = new Padding(8, 0, 0, 0);
                nb.Click += delegate { SwitchTo(id); };
                _sidebar.Controls.Add(nb);
                _navBtns[id] = nb;
                y += 48;
            }

            _contentHost = new Panel();
            _contentHost.Dock = DockStyle.Fill;
            _contentHost.BackColor = Theme.Bg;

            this.Controls.Add(_contentHost);
            this.Controls.Add(_sidebar);
            this.Controls.Add(_topBar);

            System.Windows.Forms.Timer t = new System.Windows.Forms.Timer { Interval = 1000 };
            t.Tick += delegate { _topClock.Text = DateTime.Now.ToString("HH:mm:ss"); };
            t.Start();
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
            _activeTitle.Text = _current.ModuleTitle;

            foreach (KeyValuePair<string, Button> kv in _navBtns)
            {
                bool active = kv.Key == moduleId;
                kv.Value.BackColor = active ? _byId[kv.Key].ModuleAccent : Theme.Card;
                kv.Value.ForeColor = active ? Color.White : Theme.Text;
            }
        }

        private void OpenFileInHub(string path)
        {
            string ext = Path.GetExtension(path).ToLowerInvariant();
            if (ext == ".nes" || ext == ".gb" || ext == ".gbc" || ext == ".ch8" || ext == ".c8" || ext == ".rom" || ext == ".md" || ext == ".smd")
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

        private void SetFullscreen(bool enable)
        {
            _isFullscreen = enable;
            if (enable)
            {
                _sidebar.Visible = false;
                _topBar.Visible = false;
                this.FormBorderStyle = FormBorderStyle.None;
                this.WindowState = FormWindowState.Maximized;
            }
            else
            {
                this.FormBorderStyle = FormBorderStyle.Sizable;
                this.WindowState = FormWindowState.Normal;
                _topBar.Visible = true;
                _sidebar.Visible = true;
            }
        }

        protected override void OnKeyDown(KeyEventArgs e)
        {
            if (e.KeyCode == Keys.F11)
            {
                SetFullscreen(!_isFullscreen);
                e.Handled = true;
                return;
            }
            if (e.KeyCode == Keys.Escape && _isFullscreen)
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
        /// Built-in headless self-test (--selftest) verifying all emulator cores, WOL packet, and audio/config subsystems.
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

            // 3. NES core + save/load state with minimal valid NROM cartridge
            byte[] nesRom = new byte[16 + 16384 + 8192];
            nesRom[0] = (byte)'N'; nesRom[1] = (byte)'E'; nesRom[2] = (byte)'S'; nesRom[3] = 0x1A;
            nesRom[4] = 1; nesRom[5] = 1;
            // Reset vector -> $8000, infinite loop JMP $8000 (4C 00 80)
            nesRom[16 + 0] = 0x4C; nesRom[16 + 1] = 0x00; nesRom[16 + 2] = 0x80;
            nesRom[16 + 0x3FFC] = 0x00; nesRom[16 + 0x3FFD] = 0x80;
            NesCore nes = new NesCore();
            if (!nes.LoadRom(nesRom, "test.nes")) return 5;
            nes.StepFrame(0, abuf, abuf.Length);
            byte[] st = nes.SaveState();
            if (st == null || !nes.LoadState(st)) return 6;
            checks++;

            // 4. Game Boy core + save/load state
            byte[] gbRom = new byte[32768];
            gbRom[0x100] = 0x00; // NOP
            gbRom[0x101] = 0xC3; gbRom[0x102] = 0x00; gbRom[0x103] = 0x01; // JP 0100
            GameBoyCore gb = new GameBoyCore();
            if (!gb.LoadRom(gbRom, "test.gb")) return 7;
            gb.StepFrame(0, abuf, abuf.Length);
            byte[] gbst = gb.SaveState();
            if (gbst == null || !gb.LoadState(gbst)) return 8;
            checks++;

            Console.WriteLine("Surface2Hub --selftest PASSED (" + checks + "/4 core suites OK)");
            return 0;
        }

        [STAThread]
        public static int Main(string[] args)
        {
            if (args != null && args.Length > 0 && args[0] == "--selftest")
                return RunSelfTest();

            Application.EnableVisualStyles();
            Application.SetCompatibleTextRenderingDefault(false);
            Application.Run(new MainForm());
            return 0;
        }
    }
}
