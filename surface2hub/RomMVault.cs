using System;
using System.Collections.Generic;
using System.Drawing;
using System.Drawing.Drawing2D;
using System.IO;
using System.IO.Compression;
using System.Net;
using System.Text;
using System.Text.RegularExpressions;
using System.Threading;
using System.Windows.Forms;

namespace Surface2Hub
{
    public enum RomPlatform
    {
        Unknown = 0,
        NES,
        GameBoy,
        GameBoyColor,
        MasterSystem,
        GameGear,
        Chip8,
        Builtin3D,
        Genesis,
        SNES,
        GBA,
        N64
    }

    public class RomEntry
    {
        public string Id;
        public string FilePath;       // Path on disk (may be .zip or direct ROM)
        public string ZipEntryName;   // Non-empty if inside a .zip archive
        public string DisplayTitle;   // Clean human-friendly game title
        public string InternalTitle;  // Parsed from cartridge header
        public string HeaderInfo;     // e.g. "Mapper 4 (MMC3) • 256KB PRG + 128KB CHR"
        public RomPlatform Platform;
        public long FileSize;
        public uint Crc32;
        public bool NativePlayable;
        public bool IsFavorite;
        public DateTime LastPlayed;
        public string CoverPath;

        public string PlatformShort
        {
            get
            {
                switch (Platform)
                {
                    case RomPlatform.NES: return "NES";
                    case RomPlatform.GameBoy: return "GB";
                    case RomPlatform.GameBoyColor: return "GBC";
                    case RomPlatform.MasterSystem: return "SMS";
                    case RomPlatform.GameGear: return "GG";
                    case RomPlatform.Chip8: return "CHIP-8";
                    case RomPlatform.Builtin3D: return "3D FPS";
                    case RomPlatform.Genesis: return "GENESIS";
                    case RomPlatform.SNES: return "SNES";
                    case RomPlatform.GBA: return "GBA";
                    case RomPlatform.N64: return "N64";
                    default: return "ROM";
                }
            }
        }

        public Color PlatformColor
        {
            get
            {
                switch (Platform)
                {
                    case RomPlatform.NES: return Color.FromArgb(239, 68, 68);
                    case RomPlatform.GameBoy: return Color.FromArgb(34, 197, 94);
                    case RomPlatform.GameBoyColor: return Color.FromArgb(16, 185, 129);
                    case RomPlatform.MasterSystem: return Color.FromArgb(56, 189, 248);
                    case RomPlatform.GameGear: return Color.FromArgb(14, 165, 233);
                    case RomPlatform.Chip8: return Color.FromArgb(168, 85, 247);
                    case RomPlatform.Builtin3D: return Color.FromArgb(236, 72, 153);
                    case RomPlatform.Genesis: return Color.FromArgb(59, 130, 246);
                    case RomPlatform.SNES: return Color.FromArgb(139, 92, 246);
                    case RomPlatform.GBA: return Color.FromArgb(245, 158, 11);
                    default: return Color.FromArgb(148, 163, 184);
                }
            }
        }
    }

    public static class RomMVault
    {
        private static readonly string[] RomExts = { ".nes", ".gb", ".gbc", ".sms", ".gg", ".ch8", ".c8", ".md", ".smd", ".gen", ".bin", ".sfc", ".smc", ".gba", ".n64", ".z64", ".v64", ".rom" };
        private static readonly HashSet<string> Favorites = new HashSet<string>(StringComparer.OrdinalIgnoreCase);
        private static readonly Dictionary<string, DateTime> RecentMap = new Dictionary<string, DateTime>(StringComparer.OrdinalIgnoreCase);
        private static readonly uint[] CrcTable = BuildCrc32();

        public static string CoversDir
        {
            get
            {
                string d = Path.Combine(AppPaths.RomsDir, "COVERS");
                try { if (!Directory.Exists(d)) Directory.CreateDirectory(d); } catch { }
                return d;
            }
        }

        private static string MetaFile { get { return Path.Combine(AppPaths.RomsDir, "vault_meta.txt"); } }

        private static uint[] BuildCrc32()
        {
            uint[] t = new uint[256];
            for (uint i = 0; i < 256; i++)
            {
                uint c = i;
                for (int k = 0; k < 8; k++) c = (c & 1) != 0 ? (0xEDB88320u ^ (c >> 1)) : (c >> 1);
                t[i] = c;
            }
            return t;
        }

        public static uint ComputeCrc32(byte[] data)
        {
            if (data == null) return 0;
            uint c = 0xFFFFFFFFu;
            for (int i = 0; i < data.Length; i++)
                c = CrcTable[(c ^ data[i]) & 0xFF] ^ (c >> 8);
            return c ^ 0xFFFFFFFFu;
        }

        public static void LoadMeta()
        {
            Favorites.Clear();
            RecentMap.Clear();
            try
            {
                if (!File.Exists(MetaFile)) return;
                foreach (string raw in File.ReadAllLines(MetaFile))
                {
                    string[] p = raw.Split('|');
                    if (p.Length >= 2 && p[0] == "FAV") Favorites.Add(p[1]);
                    else if (p.Length >= 3 && p[0] == "REC")
                    {
                        long ticks;
                        if (long.TryParse(p[2], out ticks)) RecentMap[p[1]] = new DateTime(ticks);
                    }
                }
            }
            catch { }
        }

        public static void SaveMeta()
        {
            try
            {
                List<string> lines = new List<string>();
                foreach (string f in Favorites) lines.Add("FAV|" + f);
                foreach (KeyValuePair<string, DateTime> kv in RecentMap) lines.Add("REC|" + kv.Key + "|" + kv.Value.Ticks);
                File.WriteAllLines(MetaFile, lines.ToArray());
            }
            catch { }
        }

        public static void ToggleFavorite(RomEntry e)
        {
            if (e == null) return;
            if (Favorites.Contains(e.Id)) { Favorites.Remove(e.Id); e.IsFavorite = false; }
            else { Favorites.Add(e.Id); e.IsFavorite = true; }
            SaveMeta();
        }

        public static void MarkPlayed(RomEntry e)
        {
            if (e == null) return;
            e.LastPlayed = DateTime.Now;
            RecentMap[e.Id] = e.LastPlayed;
            SaveMeta();
        }

        public static List<RomEntry> ScanLibrary()
        {
            LoadMeta();
            List<RomEntry> list = new List<RomEntry>();

            // Always include the built-in 3D FPS demo
            RomEntry fps = new RomEntry
            {
                Id = "builtin:3dfps",
                FilePath = "",
                DisplayTitle = "Raycaster 3D FPS",
                InternalTitle = "Surface2Hub 3D Engine",
                HeaderInfo = "Built-in 320x200 60FPS Arena",
                Platform = RomPlatform.Builtin3D,
                FileSize = 0,
                NativePlayable = true,
                IsFavorite = Favorites.Contains("builtin:3dfps")
            };
            if (RecentMap.ContainsKey(fps.Id)) fps.LastPlayed = RecentMap[fps.Id];
            list.Add(fps);

            try
            {
                List<string> files = new List<string>();
                CollectFilesRecursive(AppPaths.RomsDir, files, 0);
                foreach (string f in files)
                {
                    string ext = Path.GetExtension(f).ToLowerInvariant();
                    if (ext == ".zip")
                    {
                        RomEntry ze = InspectZipRom(f);
                        if (ze != null) list.Add(ze);
                    }
                    else if (IsRomExtension(ext))
                    {
                        RomEntry re = InspectDirectRom(f);
                        if (re != null) list.Add(re);
                    }
                }
            }
            catch { }

            return list;
        }

        private static void CollectFilesRecursive(string dir, List<string> acc, int depth)
        {
            if (depth > 3 || !Directory.Exists(dir)) return;
            string dn = Path.GetFileName(dir);
            if (dn.Equals("SAVES", StringComparison.OrdinalIgnoreCase) || dn.Equals("COVERS", StringComparison.OrdinalIgnoreCase))
                return;
            try
            {
                acc.AddRange(Directory.GetFiles(dir));
                foreach (string sub in Directory.GetDirectories(dir))
                    CollectFilesRecursive(sub, acc, depth + 1);
            }
            catch { }
        }

        private static bool IsRomExtension(string ext)
        {
            foreach (string e in RomExts) if (e == ext) return true;
            return false;
        }

        public static RomEntry InspectFile(string path)
        {
            if (string.IsNullOrEmpty(path) || !File.Exists(path)) return null;
            string ext = Path.GetExtension(path).ToLowerInvariant();
            if (ext == ".zip") return InspectZipRom(path);
            return InspectDirectRom(path);
        }

        private static RomEntry InspectDirectRom(string path)
        {
            try
            {
                FileInfo fi = new FileInfo(path);
                if (fi.Length == 0 || fi.Length > 64 * 1024 * 1024) return null;
                byte[] head = new byte[Math.Min(4096, (int)fi.Length)];
                using (FileStream fs = new FileStream(path, FileMode.Open, FileAccess.Read, FileShare.ReadWrite))
                    fs.Read(head, 0, head.Length);
                return BuildEntry(path, "", Path.GetFileName(path), head, fi.Length);
            }
            catch { return null; }
        }

        private static RomEntry InspectZipRom(string zipPath)
        {
            try
            {
                List<MiniZipEntry> entries = MiniZip.ListEntries(zipPath);
                foreach (MiniZipEntry ent in entries)
                {
                    if (ent.UncompressedSize == 0) continue;
                    string shortName = Path.GetFileName(ent.FullName.Replace('/', '\\'));
                    string ext = Path.GetExtension(shortName).ToLowerInvariant();
                    if (!IsRomExtension(ext)) continue;
                    byte[] head = MiniZip.ReadEntryBytes(zipPath, ent, 4096);
                    if (head == null || head.Length == 0) continue;
                    return BuildEntry(zipPath, ent.FullName, shortName, head, ent.UncompressedSize);
                }
            }
            catch { }
            return null;
        }

        private static RomEntry BuildEntry(string diskPath, string zipEntry, string romFileName, byte[] head, long size)
        {
            RomPlatform plat = DetectPlatform(head, romFileName, size);
            if (plat == RomPlatform.Unknown) return null;

            string id = diskPath + (string.IsNullOrEmpty(zipEntry) ? "" : ("#" + zipEntry));
            string cleanTitle = CleanDisplayTitle(Path.GetFileNameWithoutExtension(romFileName));
            string intTitle = "";
            string hdrInfo = size >= 1024 ? ((size / 1024) + " KB") : (size + " B");

            if (plat == RomPlatform.NES && head.Length >= 16 && head[0] == 'N' && head[1] == 'E' && head[2] == 'S' && head[3] == 0x1A)
            {
                int prgKb = head[4] * 16;
                int chrKb = head[5] * 8;
                bool nes2 = (head[7] & 0x0C) == 0x08;
                bool dirty = !nes2 && (head[12] != 0 || head[13] != 0 || head[14] != 0 || head[15] != 0);
                int mapper = dirty ? ((head[6] >> 4) & 0xF) : (((head[6] >> 4) & 0xF) | (head[7] & 0xF0));
                bool bat = (head[6] & 2) != 0;
                hdrInfo = string.Format("iNES Mapper {0} ({1}) • {2}KB PRG / {3}KB CHR{4}",
                    mapper, NesCore.MapperName(mapper), prgKb, chrKb == 0 ? 8 : chrKb, bat ? " • Save RAM" : "");
            }
            else if ((plat == RomPlatform.GameBoy || plat == RomPlatform.GameBoyColor) && head.Length >= 0x150)
            {
                StringBuilder t = new StringBuilder();
                for (int i = 0x134; i < 0x143; i++)
                {
                    if (head[i] == 0) break;
                    if (head[i] >= 32 && head[i] < 127) t.Append((char)head[i]);
                }
                intTitle = t.ToString().Trim();
                byte cart = head[0x147];
                string mbc = cart == 0 ? "ROM" : (cart <= 3 ? "MBC1" : (cart <= 6 ? "MBC2" : (cart >= 0x0F && cart <= 0x13 ? "MBC3" : (cart >= 0x19 && cart <= 0x1E ? "MBC5" : "MBC"))));
                hdrInfo = string.Format("{0} • {1}KB{2}", mbc, size / 1024, intTitle.Length > 0 ? (" • " + intTitle) : "");
            }
            else if (plat == RomPlatform.MasterSystem || plat == RomPlatform.GameGear)
            {
                hdrInfo = string.Format("Sega Z80 • {0}KB{1}", size / 1024, string.IsNullOrEmpty(zipEntry) ? "" : " (ZIP)");
            }
            else if (plat == RomPlatform.Genesis)
            {
                bool isSmd = (size % 16384 == 512) && head.Length >= 10 && head[8] == 0xAA && head[9] == 0xBB;
                if (!isSmd && head.Length >= 0x1A0 && head[0x100] == 'S' && head[0x101] == 'E')
                {
                    StringBuilder sb = new StringBuilder();
                    for (int i = 0x120; i < 0x150; i++)
                        if (head[i] >= 32 && head[i] < 127) sb.Append((char)head[i]);
                    intTitle = sb.ToString().Trim();
                    hdrInfo = "Sega Genesis (M68K) • " + (size / 1024) + "KB" + (intTitle.Length > 0 ? (" • " + intTitle) : "");
                }
                else
                {
                    hdrInfo = "Sega Mega Drive (M68K) • " + (size / 1024) + "KB" + (isSmd ? " • SMD" : "");
                }
            }

            if (!string.IsNullOrEmpty(zipEntry)) hdrInfo += " [ZIP]";

            bool native = (plat == RomPlatform.NES || plat == RomPlatform.GameBoy || plat == RomPlatform.GameBoyColor ||
                           plat == RomPlatform.MasterSystem || plat == RomPlatform.GameGear || plat == RomPlatform.Genesis ||
                           plat == RomPlatform.Chip8 || plat == RomPlatform.Builtin3D);

            string coverFile = Path.Combine(CoversDir, SanitizeFileName(cleanTitle) + ".png");
            RomEntry e = new RomEntry
            {
                Id = id,
                FilePath = diskPath,
                ZipEntryName = zipEntry,
                DisplayTitle = cleanTitle,
                InternalTitle = intTitle,
                HeaderInfo = hdrInfo,
                Platform = plat,
                FileSize = size,
                NativePlayable = native,
                IsFavorite = Favorites.Contains(id),
                CoverPath = File.Exists(coverFile) ? coverFile : ""
            };
            if (RecentMap.ContainsKey(id)) e.LastPlayed = RecentMap[id];
            return e;
        }

        public static RomPlatform DetectPlatform(byte[] head, string filename, long size)
        {
            if (head != null && head.Length >= 4 && head[0] == 'N' && head[1] == 'E' && head[2] == 'S' && head[3] == 0x1A)
                return RomPlatform.NES;
            string ext = Path.GetExtension(filename ?? "").ToLowerInvariant();
            if (ext == ".nes") return RomPlatform.NES;
            if (ext == ".gbc") return RomPlatform.GameBoyColor;
            if (ext == ".gb")
            {
                if (head != null && head.Length >= 0x144 && (head[0x143] == 0x80 || head[0x143] == 0xC0))
                    return RomPlatform.GameBoyColor;
                return RomPlatform.GameBoy;
            }
            if (ext == ".sms") return RomPlatform.MasterSystem;
            if (ext == ".gg") return RomPlatform.GameGear;
            if (ext == ".ch8" || ext == ".c8") return RomPlatform.Chip8;
            if (ext == ".md" || ext == ".smd" || ext == ".gen") return RomPlatform.Genesis;
            if (ext == ".sfc" || ext == ".smc") return RomPlatform.SNES;
            if (ext == ".gba") return RomPlatform.GBA;
            if (ext == ".n64" || ext == ".z64" || ext == ".v64") return RomPlatform.N64;

            // Header magic fallback for .rom / .bin files
            if (head != null && head.Length >= 0x104 && head[0x100] == 'S' && head[0x101] == 'E' && head[0x102] == 'G' && head[0x103] == 'A')
                return RomPlatform.Genesis;
            if (head != null && head.Length >= 10 && head[8] == 0xAA && head[9] == 0xBB && (size % 16384 == 512))
                return RomPlatform.Genesis; // Interleaved Sega SMD (.bin/.smd)
            if (head != null && head.Length >= 0x150 && head[0x104] == 0xCE && head[0x105] == 0xED && head[0x106] == 0x66 && head[0x107] == 0x66)
                return RomPlatform.GameBoy; // Nintendo logo bytes!
            if (ext == ".bin" && size >= 131072 && size <= 8388608) return RomPlatform.Genesis;
            if (size > 0 && size <= 3584) return RomPlatform.Chip8;
            return RomPlatform.Unknown;
        }

        public static byte[] ReadRomBytes(RomEntry entry)
        {
            if (entry == null || string.IsNullOrEmpty(entry.FilePath)) return null;
            if (!string.IsNullOrEmpty(entry.ZipEntryName))
            {
                List<MiniZipEntry> entries = MiniZip.ListEntries(entry.FilePath);
                foreach (MiniZipEntry ze in entries)
                    if (string.Equals(ze.FullName, entry.ZipEntryName, StringComparison.OrdinalIgnoreCase))
                        return MiniZip.ReadEntryBytes(entry.FilePath, ze, -1);
                return null;
            }
            return File.ReadAllBytes(entry.FilePath);
        }

        /// <summary>
        /// Standard IPS binary patcher ("PATCH" ... "EOF" with RLE support) — just like RomM's patcher!
        /// </summary>
        public static byte[] ApplyIpsPatch(byte[] rom, byte[] ips)
        {
            if (rom == null || ips == null || ips.Length < 8) return null;
            if (ips[0] != 'P' || ips[1] != 'A' || ips[2] != 'T' || ips[3] != 'C' || ips[4] != 'H')
                return null;

            List<byte> outBuf = new List<byte>(rom);
            int pos = 5;
            while (pos + 3 <= ips.Length)
            {
                if (ips[pos] == 'E' && ips[pos + 1] == 'O' && ips[pos + 2] == 'F') break;
                int offset = (ips[pos] << 16) | (ips[pos + 1] << 8) | ips[pos + 2];
                pos += 3;
                if (pos + 2 > ips.Length) break;
                int size = (ips[pos] << 8) | ips[pos + 1];
                pos += 2;
                if (size == 0) // RLE hunk
                {
                    if (pos + 3 > ips.Length) break;
                    int rleLen = (ips[pos] << 8) | ips[pos + 1];
                    byte val = ips[pos + 2];
                    pos += 3;
                    while (outBuf.Count < offset + rleLen) outBuf.Add(0);
                    for (int i = 0; i < rleLen; i++) outBuf[offset + i] = val;
                }
                else
                {
                    if (pos + size > ips.Length) break;
                    while (outBuf.Count < offset + size) outBuf.Add(0);
                    for (int i = 0; i < size; i++) outBuf[offset + i] = ips[pos + i];
                    pos += size;
                }
            }
            return outBuf.ToArray();
        }

        /// <summary>
        /// Downloads official box art from Libretro Thumbnails CDN into ROMS\COVERS\ (non-blocking).
        /// </summary>
        public static bool TryFetchOnlineCover(RomEntry e)
        {
            if (e == null || e.Platform == RomPlatform.Builtin3D || e.Platform == RomPlatform.Chip8) return false;
            string sys = LibretroSystemName(e.Platform);
            if (string.IsNullOrEmpty(sys)) return false;

            string rawName = Path.GetFileNameWithoutExtension(string.IsNullOrEmpty(e.ZipEntryName) ? e.FilePath : e.ZipEntryName);
            string[] candidates = { rawName, e.DisplayTitle + " (USA)", e.DisplayTitle + " (World)", e.DisplayTitle + " (USA, Europe)" };
            string dst = Path.Combine(CoversDir, SanitizeFileName(e.DisplayTitle) + ".png");

            foreach (string cand in candidates)
            {
                try
                {
                    string safe = cand.Replace("&", "_").Replace("/", "_").Replace(":", "_");
                    string url = "https://thumbnails.libretro.com/" + Uri.EscapeDataString(sys) + "/Named_Boxarts/" + Uri.EscapeDataString(safe + ".png");
                    HttpWebRequest req = (HttpWebRequest)WebRequest.Create(url);
                    req.Timeout = 3500;
                    req.UserAgent = "Surface2Hub-RomM/2.0";
                    using (HttpWebResponse resp = (HttpWebResponse)req.GetResponse())
                    using (Stream s = resp.GetResponseStream())
                    using (FileStream fs = new FileStream(dst, FileMode.Create, FileAccess.Write))
                    {
                        s.CopyTo(fs);
                    }
                    e.CoverPath = dst;
                    return true;
                }
                catch { }
            }
            return false;
        }

        /// <summary>
        /// Syncs ROM list & downloads ROMs from a real self-hosted RomM server (https://github.com/rommapp/romm).
        /// </summary>
        public static int SyncFromRomMServer(string baseUrl, string authHeader, Action<string> progress)
        {
            string url = baseUrl.TrimEnd('/') + "/api/roms?limit=25";
            HttpWebRequest req = (HttpWebRequest)WebRequest.Create(url);
            req.Timeout = 6000;
            if (!string.IsNullOrEmpty(authHeader)) req.Headers["Authorization"] = authHeader;

            string json;
            using (HttpWebResponse resp = (HttpWebResponse)req.GetResponse())
            using (StreamReader sr = new StreamReader(resp.GetResponseStream(), Encoding.UTF8))
                json = sr.ReadToEnd();

            // Lightweight JSON extraction for RomM /api/roms items: "id":123 ... "fs_name":"Mario.nes"
            MatchCollection ids = Regex.Matches(json, "\"id\"\\s*:\\s*(\\d+).*?\"fs_name\"\\s*:\\s*\"([^\"]+)\"", RegexOptions.Singleline);
            int downloaded = 0;
            foreach (Match m in ids)
            {
                string id = m.Groups[1].Value;
                string fname = Path.GetFileName(m.Groups[2].Value);
                string ext = Path.GetExtension(fname).ToLowerInvariant();
                if (!IsRomExtension(ext) && ext != ".zip") continue;
                string dst = Path.Combine(AppPaths.RomsDir, fname);
                if (File.Exists(dst)) continue;
                try
                {
                    if (progress != null) progress("Downloading " + fname + " from RomM...");
                    HttpWebRequest dl = (HttpWebRequest)WebRequest.Create(baseUrl.TrimEnd('/') + "/api/roms/" + id + "/content/" + Uri.EscapeDataString(fname));
                    dl.Timeout = 15000;
                    if (!string.IsNullOrEmpty(authHeader)) dl.Headers["Authorization"] = authHeader;
                    using (HttpWebResponse dr = (HttpWebResponse)dl.GetResponse())
                    using (Stream ds = dr.GetResponseStream())
                    using (FileStream fs = new FileStream(dst, FileMode.Create, FileAccess.Write))
                        ds.CopyTo(fs);
                    downloaded++;
                }
                catch { }
            }
            return downloaded;
        }

        private static string LibretroSystemName(RomPlatform p)
        {
            switch (p)
            {
                case RomPlatform.NES: return "Nintendo - Nintendo Entertainment System";
                case RomPlatform.GameBoy: return "Nintendo - Game Boy";
                case RomPlatform.GameBoyColor: return "Nintendo - Game Boy Color";
                case RomPlatform.MasterSystem: return "Sega - Master System - Mark III";
                case RomPlatform.GameGear: return "Sega - Game Gear";
                case RomPlatform.Genesis: return "Sega - Mega Drive - Genesis";
                case RomPlatform.SNES: return "Nintendo - Super Nintendo Entertainment System";
                case RomPlatform.GBA: return "Nintendo - Game Boy Advance";
                case RomPlatform.N64: return "Nintendo - Nintendo 64";
                default: return "";
            }
        }

        public static string CleanDisplayTitle(string raw)
        {
            if (string.IsNullOrEmpty(raw)) return "Unknown ROM";
            string s = Regex.Replace(raw, @"\s*[\(\[][^\)\]]*[\)\]]", "").Replace("_", " ").Trim();
            return s.Length > 0 ? s : raw;
        }

        private static string SanitizeFileName(string name)
        {
            foreach (char c in Path.GetInvalidFileNameChars()) name = name.Replace(c, '_');
            return name;
        }

        /// <summary>
        /// Draws a crisp RomM-style procedural cartridge/box cover when no downloaded box-art PNG exists yet.
        /// </summary>
        public static void DrawProceduralCover(Graphics g, Rectangle r, RomEntry e)
        {
            g.SmoothingMode = SmoothingMode.AntiAlias;
            Color c1 = ControlPaint.Light(e.PlatformColor, 0.10f);
            Color c2 = Color.FromArgb(24, 30, 48);
            using (GraphicsPath gp = LiquidGlass.RoundedRect(r, 14f))
            {
                using (LinearGradientBrush br = new LinearGradientBrush(r, c1, c2, 135f))
                    g.FillPath(br, gp);

                // Subtle cartridge diagonal stripes
                Region old = g.Clip;
                g.SetClip(gp, CombineMode.Intersect);
                using (Pen sp = new Pen(Color.FromArgb(28, 255, 255, 255), 14f))
                {
                    g.DrawLine(sp, r.X - 20, r.Bottom, r.Right + 20, r.Y + 20);
                    g.DrawLine(sp, r.X - 20, r.Bottom - 40, r.Right + 20, r.Y - 20);
                }
                // Top glossy liquid highlight
                using (LinearGradientBrush gl = new LinearGradientBrush(new Rectangle(r.X, r.Y, r.Width, r.Height / 2),
                    Color.FromArgb(95, 255, 255, 255), Color.FromArgb(0, 255, 255, 255), 90f))
                    g.FillEllipse(gl, r.X - 10, r.Y - r.Height * 0.2f, r.Width + 20, r.Height * 0.65f);
                g.Clip = old;

                // Platform badge pill top-left
                Rectangle badge = new Rectangle(r.X + 10, r.Y + 10, 72, 22);
                using (GraphicsPath bp = LiquidGlass.RoundedRect(badge, 10f))
                using (SolidBrush bb = new SolidBrush(Color.FromArgb(170, 10, 16, 30)))
                using (StringFormat sf = new StringFormat { Alignment = StringAlignment.Center, LineAlignment = StringAlignment.Center })
                {
                    g.FillPath(bb, bp);
                    g.DrawString(e.PlatformShort, new Font("Segoe UI", 8f, FontStyle.Bold), Brushes.White, badge, sf);
                }

                // Native vs External badge top-right
                Rectangle nb = new Rectangle(r.Right - 66, r.Y + 10, 56, 22);
                using (GraphicsPath np = LiquidGlass.RoundedRect(nb, 10f))
                using (SolidBrush nbb = new SolidBrush(e.NativePlayable ? Color.FromArgb(200, 34, 197, 94) : Color.FromArgb(200, 245, 158, 11)))
                using (StringFormat sf = new StringFormat { Alignment = StringAlignment.Center, LineAlignment = StringAlignment.Center })
                {
                    g.FillPath(nbb, np);
                    g.DrawString(e.NativePlayable ? "60FPS" : "EXT", new Font("Segoe UI", 7.8f, FontStyle.Bold), Brushes.White, nb, sf);
                }

                // Center title typography
                Rectangle tr = new Rectangle(r.X + 10, r.Y + 42, r.Width - 20, r.Height - 54);
                using (StringFormat sf = new StringFormat { Alignment = StringAlignment.Center, LineAlignment = StringAlignment.Center, Trimming = StringTrimming.EllipsisWord })
                    g.DrawString(e.DisplayTitle, new Font("Segoe UI", 11.5f, FontStyle.Bold), Brushes.White, tr, sf);

                using (Pen rim = new Pen(Color.FromArgb(145, 255, 255, 255), 1.3f))
                    g.DrawPath(rim, gp);
            }
        }
    }

    public class MiniZipEntry
    {
        public string FullName;
        public ushort Method;
        public uint CompressedSize;
        public uint UncompressedSize;
        public uint LocalHeaderOffset;
    }

    /// <summary>
    /// Zero-dependency .ZIP reader & Deflate helper using ONLY System.IO.Compression.DeflateStream (built into System.dll on Windows RT 8.1!).
    /// Eliminates System.IO.Compression.FileSystem.dll which is missing on Surface 2 / Windows RT 8.1 ARM32.
    /// </summary>
    public static class MiniZip
    {
        public static List<MiniZipEntry> ListEntries(string zipPath)
        {
            List<MiniZipEntry> list = new List<MiniZipEntry>();
            try
            {
                using (FileStream fs = new FileStream(zipPath, FileMode.Open, FileAccess.Read, FileShare.ReadWrite))
                using (BinaryReader br = new BinaryReader(fs))
                {
                    if (fs.Length < 22) return list;
                    int scanLen = (int)Math.Min(fs.Length, 65557);
                    fs.Position = fs.Length - scanLen;
                    byte[] tail = br.ReadBytes(scanLen);
                    int eocdPos = -1;
                    for (int i = tail.Length - 22; i >= 0; i--)
                    {
                        if (tail[i] == 0x50 && tail[i + 1] == 0x4B && tail[i + 2] == 0x05 && tail[i + 3] == 0x06)
                        {
                            eocdPos = i;
                            break;
                        }
                    }
                    if (eocdPos < 0) return list;

                    ushort entryCount = BitConverter.ToUInt16(tail, eocdPos + 10);
                    uint cdOffset = BitConverter.ToUInt32(tail, eocdPos + 16);
                    if (cdOffset >= fs.Length) return list;

                    fs.Position = cdOffset;
                    for (int i = 0; i < entryCount; i++)
                    {
                        if (fs.Position + 46 > fs.Length) break;
                        uint sig = br.ReadUInt32();
                        if (sig != 0x02014B50u) break;
                        br.ReadUInt16(); // ver made
                        br.ReadUInt16(); // ver needed
                        br.ReadUInt16(); // flags
                        ushort method = br.ReadUInt16();
                        br.ReadUInt16(); // time
                        br.ReadUInt16(); // date
                        br.ReadUInt32(); // crc
                        uint compSz = br.ReadUInt32();
                        uint uncompSz = br.ReadUInt32();
                        ushort nameLen = br.ReadUInt16();
                        ushort extraLen = br.ReadUInt16();
                        ushort commentLen = br.ReadUInt16();
                        br.ReadUInt16(); // disk
                        br.ReadUInt16(); // int attr
                        br.ReadUInt32(); // ext attr
                        uint localOff = br.ReadUInt32();
                        byte[] nameBytes = br.ReadBytes(nameLen);
                        if (extraLen + commentLen > 0) fs.Position += extraLen + commentLen;

                        string name = Encoding.UTF8.GetString(nameBytes);
                        if (!name.EndsWith("/") && !name.EndsWith("\\"))
                        {
                            list.Add(new MiniZipEntry
                            {
                                FullName = name,
                                Method = method,
                                CompressedSize = compSz,
                                UncompressedSize = uncompSz,
                                LocalHeaderOffset = localOff
                            });
                        }
                    }
                }
            }
            catch { }
            return list;
        }

        public static byte[] ReadEntryBytes(string zipPath, MiniZipEntry ent, int maxBytes)
        {
            if (ent == null) return null;
            try
            {
                using (FileStream fs = new FileStream(zipPath, FileMode.Open, FileAccess.Read, FileShare.ReadWrite))
                using (BinaryReader br = new BinaryReader(fs))
                {
                    if (ent.LocalHeaderOffset + 30 > fs.Length) return null;
                    fs.Position = ent.LocalHeaderOffset;
                    if (br.ReadUInt32() != 0x04034B50u) return null;
                    fs.Position = ent.LocalHeaderOffset + 26;
                    ushort nameLen = br.ReadUInt16();
                    ushort extraLen = br.ReadUInt16();
                    long dataPos = ent.LocalHeaderOffset + 30 + nameLen + extraLen;
                    if (dataPos > fs.Length) return null;
                    fs.Position = dataPos;

                    int want = maxBytes > 0 ? Math.Min(maxBytes, (int)ent.UncompressedSize) : (int)ent.UncompressedSize;
                    if (want <= 0) return new byte[0];

                    if (ent.Method == 0) // Stored (uncompressed)
                    {
                        byte[] raw = new byte[want];
                        int got = 0;
                        while (got < want)
                        {
                            int n = fs.Read(raw, got, want - got);
                            if (n <= 0) break;
                            got += n;
                        }
                        if (got == want) return raw;
                        byte[] trim = new byte[got];
                        Buffer.BlockCopy(raw, 0, trim, 0, got);
                        return trim;
                    }
                    else if (ent.Method == 8) // Deflate (System.dll built-in!)
                    {
                        byte[] comp = br.ReadBytes((int)ent.CompressedSize);
                        using (MemoryStream cms = new MemoryStream(comp))
                        using (DeflateStream ds = new DeflateStream(cms, CompressionMode.Decompress))
                        {
                            byte[] outBuf = new byte[want];
                            int got = 0;
                            while (got < want)
                            {
                                int n = ds.Read(outBuf, got, want - got);
                                if (n <= 0) break;
                                got += n;
                            }
                            if (got == want) return outBuf;
                            byte[] trim = new byte[got];
                            Buffer.BlockCopy(outBuf, 0, trim, 0, got);
                            return trim;
                        }
                    }
                }
            }
            catch { }
            return null;
        }

        public static void WriteSingleFileZip(string zipPath, string entryName, byte[] data)
        {
            byte[] nameBytes = Encoding.UTF8.GetBytes(entryName);
            uint crc = RomMVault.ComputeCrc32(data);
            byte[] comp;
            using (MemoryStream cms = new MemoryStream())
            {
                using (DeflateStream ds = new DeflateStream(cms, CompressionMode.Compress, true))
                    ds.Write(data, 0, data.Length);
                comp = cms.ToArray();
            }

            using (FileStream fs = new FileStream(zipPath, FileMode.Create, FileAccess.Write))
            using (BinaryWriter bw = new BinaryWriter(fs))
            {
                // Local File Header
                bw.Write(0x04034B50u);
                bw.Write((ushort)20);
                bw.Write((ushort)0);
                bw.Write((ushort)8); // Deflate
                bw.Write((ushort)0); bw.Write((ushort)0);
                bw.Write(crc);
                bw.Write((uint)comp.Length);
                bw.Write((uint)data.Length);
                bw.Write((ushort)nameBytes.Length);
                bw.Write((ushort)0);
                bw.Write(nameBytes);
                bw.Write(comp);

                uint cdStart = (uint)fs.Position;
                // Central Directory Header
                bw.Write(0x02014B50u);
                bw.Write((ushort)20); bw.Write((ushort)20);
                bw.Write((ushort)0);
                bw.Write((ushort)8);
                bw.Write((ushort)0); bw.Write((ushort)0);
                bw.Write(crc);
                bw.Write((uint)comp.Length);
                bw.Write((uint)data.Length);
                bw.Write((ushort)nameBytes.Length);
                bw.Write((ushort)0); bw.Write((ushort)0);
                bw.Write((ushort)0); bw.Write((ushort)0);
                bw.Write(0u);
                bw.Write(0u);
                bw.Write(nameBytes);

                uint cdSize = (uint)fs.Position - cdStart;
                // End of Central Directory
                bw.Write(0x06054B50u);
                bw.Write((ushort)0); bw.Write((ushort)0);
                bw.Write((ushort)1); bw.Write((ushort)1);
                bw.Write(cdSize);
                bw.Write(cdStart);
                bw.Write((ushort)0);
            }
        }
    }
}
