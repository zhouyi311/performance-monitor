using System;
using System.Globalization;
using System.IO;

namespace PerfTray
{
    /// <summary>
    /// Full-scale values ("a bar is full at") for the bars that have no natural 100%.
    /// Units: MB/s (1 MB = 1,000,000 bytes). A reading above it fills the bar.
    /// </summary>
    internal sealed class Settings
    {
        public const double BytesPerMB = 1000000.0;

        public double NetDownMax = 12.5; // 100 Mbps
        public double NetUpMax = 12.5;   // 100 Mbps
        public double DiskMax = 600;     // SATA III

        private static string Dir =>
            Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.ApplicationData), "PerfTray");

        public static string FilePath => Path.Combine(Dir, "settings.ini");

        public static Settings Load()
        {
            var s = new Settings();
            try
            {
                if (!File.Exists(FilePath)) return s;
                foreach (var raw in File.ReadAllLines(FilePath))
                {
                    int eq = raw.IndexOf('=');
                    if (eq <= 0) continue;
                    string key = raw.Substring(0, eq).Trim();
                    if (!double.TryParse(raw.Substring(eq + 1).Trim(), NumberStyles.Float, CultureInfo.InvariantCulture, out double v) || v <= 0)
                        continue;
                    switch (key)
                    {
                        case "NetDownMax": s.NetDownMax = v; break;
                        case "NetUpMax": s.NetUpMax = v; break;
                        case "DiskMax": s.DiskMax = v; break;
                    }
                }
            }
            catch { /* unreadable file: keep defaults */ }
            return s;
        }

        public void Save()
        {
            Directory.CreateDirectory(Dir);
            var c = CultureInfo.InvariantCulture;
            File.WriteAllText(FilePath,
                "; PerfTray settings, values in MB/s\r\n" +
                "NetDownMax=" + NetDownMax.ToString(c) + "\r\n" +
                "NetUpMax=" + NetUpMax.ToString(c) + "\r\n" +
                "DiskMax=" + DiskMax.ToString(c) + "\r\n");
        }
    }
}
