using System;
using System.Globalization;
using Microsoft.Win32;

namespace PerfTray
{
    /// <summary>
    /// Full-scale values ("a bar is full at") for the bars that have no natural 100%.
    /// Units: MB/s (1 MB = 1,000,000 bytes). A reading above it fills the bar.
    /// Stored as strings under HKCU\Software\PerfTray, shared with the C++ version.
    /// No saved settings = first run.
    /// </summary>
    internal sealed class Settings
    {
        public const double BytesPerMB = 1000000.0;
        private const string KeyPath = @"Software\PerfTray";

        public double NetDownMax = 12.5; // 100 Mbps
        public double NetUpMax = 12.5;   // 100 Mbps
        public double DiskMax = 600;     // SATA III

        public static bool Exists
        {
            get
            {
                try
                {
                    using (var k = Registry.CurrentUser.OpenSubKey(KeyPath))
                        return k != null && TryRead(k, "NetDownMax", out _);
                }
                catch
                {
                    return false;
                }
            }
        }

        public static Settings Load()
        {
            var s = new Settings();
            try
            {
                using (var k = Registry.CurrentUser.OpenSubKey(KeyPath))
                {
                    if (k == null) return s;
                    // A missing or bad value keeps the default.
                    if (TryRead(k, "NetDownMax", out double v)) s.NetDownMax = v;
                    if (TryRead(k, "NetUpMax", out v)) s.NetUpMax = v;
                    if (TryRead(k, "DiskMax", out v)) s.DiskMax = v;
                }
            }
            catch { /* unreadable key: keep defaults */ }
            return s;
        }

        public void Save()
        {
            var c = CultureInfo.InvariantCulture;
            using (var k = Registry.CurrentUser.CreateSubKey(KeyPath))
            {
                k.SetValue("NetDownMax", NetDownMax.ToString(c), RegistryValueKind.String);
                k.SetValue("NetUpMax", NetUpMax.ToString(c), RegistryValueKind.String);
                k.SetValue("DiskMax", DiskMax.ToString(c), RegistryValueKind.String);
            }
        }

        private static bool TryRead(RegistryKey k, string name, out double value)
        {
            value = 0;
            return k.GetValue(name) is string s &&
                   double.TryParse(s, NumberStyles.Float, CultureInfo.InvariantCulture, out value) &&
                   value > 0;
        }
    }
}
