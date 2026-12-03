using System;
using System.Drawing;
using System.Globalization;
using System.Reflection;
using System.Windows.Forms;

namespace PerfTray
{
    /// <summary>No window: just the tray icon, its tooltip, a right-click menu and the settings dialog.</summary>
    internal sealed class TrayApp : ApplicationContext
    {
        private readonly NotifyIcon _tray;
        private readonly Sampler _sampler;
        private readonly Timer _timer;
        private readonly Settings _settings;
        private Icon _currentIcon;
        private IntPtr _currentHicon;
        private SettingsForm _settingsForm;

        // .NET Framework's NotifyIcon.Text refuses more than 63 chars although Windows allows 127.
        private static readonly FieldInfo NotifyIconTextField =
            typeof(NotifyIcon).GetField("text", BindingFlags.NonPublic | BindingFlags.Instance);

        public TrayApp()
        {
            _settings = Settings.Load();
            AutoStart.FollowExe();
            _sampler = new Sampler();

            var settingsItem = new MenuItem("&Settings...", (s, e) => ShowSettings()) { DefaultItem = true };
            var menu = new ContextMenu(new[]
            {
                settingsItem,
                new MenuItem("-"),
                new MenuItem("E&xit", (s, e) => ExitThread()),
            });

            _tray = new NotifyIcon { ContextMenu = menu, Text = "PerfTray" };
            _tray.DoubleClick += (s, e) => ShowSettings();
            SetIcon(new double[BarIcon.BarCount]);
            _tray.Visible = true;

            _timer = new Timer { Interval = 1000 };
            _timer.Tick += (s, e) => Tick();
            _timer.Start();

            // Start-up check: no saved settings yet -> open the settings once the message loop runs.
            if (!Settings.Exists)
            {
                var once = new Timer { Interval = 1 };
                once.Tick += (s, e) =>
                {
                    once.Stop();
                    once.Dispose();
                    ShowSettings(firstRun: true);
                };
                once.Start();
            }
        }

        private void Tick()
        {
            Sample s;
            try { s = _sampler.Read(); }
            catch { return; }

            SetTooltip(FormatTooltip(s));
            SetIcon(Fractions(s, _settings));
        }

        /// <summary>Bar values in icon order (top to bottom). 1 = full; above 1 = past the configured maximum.</summary>
        internal static double[] Fractions(Sample s, Settings settings)
        {
            double netUp = settings.NetUpMax * Settings.BytesPerMB;
            double netDown = settings.NetDownMax * Settings.BytesPerMB;
            double disk = settings.DiskMax * Settings.BytesPerMB;
            return new[]
            {
                s.Cpu / 100, s.Ram / 100, s.Gpu / 100, s.VramPercent / 100,
                s.DiskRead / disk, s.DiskWrite / disk,
                s.NetUp / netUp, s.NetDown / netDown,
            };
        }

        private const double GiB = 1024.0 * 1024 * 1024; // memory sizes in binary GB, like Task Manager

        internal static string FormatTooltip(Sample s)
        {
            var c = CultureInfo.InvariantCulture;
            string vram = s.VramTotal > 0
                ? string.Format(c, "VRAM {0:0}% ({1:0.0}/{2:0} GB)", s.VramPercent, s.VramUsed / GiB, s.VramTotal / GiB)
                : "VRAM n/a";
            return string.Format(c,
                "CPU {0:0}%  RAM {1:0}%\nGPU {2:0}%  {3}\nDisk R {4}  W {5}\nNet ↑{6}  ↓{7}",
                s.Cpu, s.Ram, s.Gpu, vram,
                Rate(s.DiskRead), Rate(s.DiskWrite), Rate(s.NetUp), Rate(s.NetDown));
        }

        private static string Rate(double bytesPerSec)
        {
            var c = CultureInfo.InvariantCulture;
            if (bytesPerSec >= 1e6) return (bytesPerSec / 1e6).ToString("0.0", c) + " MB/s";
            return (bytesPerSec / 1e3).ToString("0", c) + " KB/s";
        }

        private void SetTooltip(string text)
        {
            if (text.Length > 127) text = text.Substring(0, 127);
            if (NotifyIconTextField != null)
                NotifyIconTextField.SetValue(_tray, text); // pushed to the shell by the icon update below
            else
                _tray.Text = text.Length > 63 ? text.Substring(0, 63) : text;
        }

        private void SetIcon(double[] fractions)
        {
            int size = Native.GetSystemMetrics(Native.SM_CXSMICON);
            if (size <= 0) size = 16;

            IntPtr hicon;
            using (var bmp = BarIcon.Render(fractions, size))
                hicon = bmp.GetHicon();

            var icon = Icon.FromHandle(hicon);
            _tray.Icon = icon; // also sends the tooltip set above

            // Icon.FromHandle does not own the handle: free the previous one ourselves.
            if (_currentIcon != null)
            {
                _currentIcon.Dispose();
                Native.DestroyIcon(_currentHicon);
            }
            _currentIcon = icon;
            _currentHicon = hicon;
        }

        /// <summary>
        /// Closing the dialog always saves the settings (there is no Cancel),
        /// so the first-run dialog only ever appears once.
        /// </summary>
        private void ShowSettings(bool firstRun = false)
        {
            if (_settingsForm != null)
            {
                _settingsForm.Activate();
                return;
            }

            using (_settingsForm = new SettingsForm(_settings, firstRun))
            {
                _settingsForm.ShowDialog();

                _settingsForm.ApplyTo(_settings);
                try { _settings.Save(); }
                catch (Exception ex)
                {
                    MessageBox.Show("Could not save the settings:\n" + ex.Message, "PerfTray", MessageBoxButtons.OK, MessageBoxIcon.Warning);
                }

                // Only touch the registry if the box was actually changed.
                if (_settingsForm.AutoStartChecked != _settingsForm.AutoStartWhenOpened)
                {
                    try { AutoStart.Set(_settingsForm.AutoStartChecked); }
                    catch (Exception ex)
                    {
                        MessageBox.Show("Could not change the Start with Windows setting:\n" + ex.Message, "PerfTray", MessageBoxButtons.OK, MessageBoxIcon.Warning);
                    }
                }
            }
            _settingsForm = null;
        }

        protected override void ExitThreadCore()
        {
            _timer.Stop();
            _timer.Dispose();
            _tray.Visible = false;
            _tray.Dispose();
            _sampler.Dispose();
            if (_currentIcon != null)
            {
                _currentIcon.Dispose();
                Native.DestroyIcon(_currentHicon);
            }
            base.ExitThreadCore();
        }
    }
}
