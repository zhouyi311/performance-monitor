using System;
using System.Windows.Forms;
using Microsoft.Win32;

namespace PerfTray
{
    /// <summary>
    /// "Start with Windows": a "PerfTray" value under HKCU\...\Run pointing at this exe.
    /// Per user, no admin rights, and visible in Task Manager's Startup apps. Shared with the C++ version.
    /// </summary>
    internal static class AutoStart
    {
        private const string RunKey = @"Software\Microsoft\Windows\CurrentVersion\Run";
        private const string ValueName = "PerfTray";

        private static string Command => "\"" + Application.ExecutablePath + "\"";

        /// <summary>True only if the entry exists and starts this exe (not another copy or the other version).</summary>
        public static bool IsEnabled()
        {
            try
            {
                using (var k = Registry.CurrentUser.OpenSubKey(RunKey))
                {
                    var v = k?.GetValue(ValueName) as string;
                    return v != null &&
                           (string.Equals(v, Command, StringComparison.OrdinalIgnoreCase) ||
                            string.Equals(v, Application.ExecutablePath, StringComparison.OrdinalIgnoreCase));
                }
            }
            catch
            {
                return false;
            }
        }

        /// <summary>
        /// Start-up check: if Start with Windows is on but the entry points somewhere else
        /// (the exe was moved, or the other version was used last), point it at this exe.
        /// </summary>
        public static void FollowExe()
        {
            try
            {
                bool present;
                using (var k = Registry.CurrentUser.OpenSubKey(RunKey))
                    present = k?.GetValue(ValueName) != null;
                if (present && !IsEnabled()) Set(true);
            }
            catch { /* leave it as it is */ }
        }

        public static void Set(bool on)
        {
            using (var k = Registry.CurrentUser.CreateSubKey(RunKey))
            {
                if (on) k.SetValue(ValueName, Command, RegistryValueKind.String);
                else k.DeleteValue(ValueName, throwOnMissingValue: false);
            }
        }
    }
}
