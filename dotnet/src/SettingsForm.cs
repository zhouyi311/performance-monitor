using System;
using System.Drawing;
using System.Windows.Forms;

namespace PerfTray
{
    /// <summary>Plain classic dialog: the three full-scale values, OK / Cancel.</summary>
    internal sealed class SettingsForm : Form
    {
        private readonly NumericUpDown _down, _up, _disk;
        private readonly CheckBox _autoStart;

        /// <summary>State of "Start with Windows" when the dialog opened.</summary>
        public bool AutoStartWhenOpened { get; }

        public bool AutoStartChecked => _autoStart.Checked;

        /// <param name="firstRun">"Start with Windows" starts ticked.</param>
        public SettingsForm(Settings s, bool firstRun = false)
        {
            Text = "PerfTray Settings";
            Icon = Icon.ExtractAssociatedIcon(Application.ExecutablePath); // the exe's own P icon
            FormBorderStyle = FormBorderStyle.FixedDialog;
            MaximizeBox = false;
            MinimizeBox = false;
            StartPosition = FormStartPosition.CenterScreen;
            AutoScaleMode = AutoScaleMode.Dpi;
            AutoScaleDimensions = new SizeF(96F, 96F);
            ClientSize = new Size(290, 210);

            Controls.Add(new Label { Text = "A bar is full at:", Location = new Point(12, 12), AutoSize = true });

            _down = AddRow("Network down:", 36, s.NetDownMax);
            _up   = AddRow("Network up:", 64, s.NetUpMax);
            _disk = AddRow("Disk read/write:", 92, s.DiskMax);

            Controls.Add(new Label
            {
                Text = "100 Mbps = 12.5 MB/s",
                Location = new Point(12, 122),
                AutoSize = true,
            });

            AutoStartWhenOpened = AutoStart.IsEnabled();
            _autoStart = new CheckBox
            {
                Text = "Start with Windows",
                Location = new Point(12, 146),
                AutoSize = true,
                Checked = firstRun || AutoStartWhenOpened,
            };
            Controls.Add(_autoStart);

            // No Cancel: OK, the close box and Esc all close the dialog, and closing always saves.
            var ok = new Button { Text = "OK", Location = new Point(203, 176), Size = new Size(75, 23), DialogResult = DialogResult.OK };
            Controls.Add(ok);
            AcceptButton = ok;
            CancelButton = ok;
        }

        private NumericUpDown AddRow(string label, int y, double value)
        {
            Controls.Add(new Label { Text = label, Location = new Point(20, y + 3), AutoSize = true });
            var n = new NumericUpDown
            {
                Location = new Point(124, y),
                Size = new Size(100, 20),
                DecimalPlaces = 1,
                Minimum = 0.1M,
                Maximum = 100000M,
                Increment = 1M,
                TextAlign = HorizontalAlignment.Right,
            };
            n.Value = Math.Max(n.Minimum, Math.Min(n.Maximum, (decimal)value));
            Controls.Add(n);
            Controls.Add(new Label { Text = "MB/s", Location = new Point(230, y + 3), AutoSize = true });
            return n;
        }

        public void ApplyTo(Settings s)
        {
            s.NetDownMax = (double)_down.Value;
            s.NetUpMax = (double)_up.Value;
            s.DiskMax = (double)_disk.Value;
        }
    }
}
