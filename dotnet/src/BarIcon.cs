using System;
using System.Drawing;
using System.Drawing.Drawing2D;

namespace PerfTray
{
    /// <summary>Draws 8 horizontal bars (top to bottom) into a square, transparent bitmap.</summary>
    internal static class BarIcon
    {
        public const int BarCount = 8;

        // Order (top to bottom): CPU, RAM, GPU, VRAM, Disk read, Disk write, Net up, Net down.
        // Pairs share a hue (bright / dark) so neighbouring bars stay distinguishable without gaps.
        private static readonly Color[] BarColors =
        {
            Color.FromArgb(0x4C, 0xD9, 0x64), Color.FromArgb(0x1F, 0x8F, 0x3A), // CPU / RAM      green
            Color.FromArgb(0xFF, 0xB0, 0x3A), Color.FromArgb(0xC8, 0x6A, 0x00), // GPU / VRAM     orange
            Color.FromArgb(0xD0, 0x8C, 0xFF), Color.FromArgb(0x8A, 0x3F, 0xD1), // Disk R / W     purple
            Color.FromArgb(0x5A, 0xB8, 0xFF), Color.FromArgb(0x1F, 0x6F, 0xD0), // Net up / down  blue
        };

        // Faint track so an idle (0%) bar is still visible on light and dark taskbars.
        private static readonly Color Track = Color.FromArgb(70, 128, 128, 128);

        // Fixed warning zone at the right end, 3 columns: the last one is pure red, the two before it
        // blend the bar's own colour toward red (1/3, 2/3). Whatever part of a bar reaches it is tinted.
        private static readonly Color Red = Color.FromArgb(0xFF, 0x30, 0x30);
        private const int ZoneSteps = 3;

        /// <param name="fractions">8 values, 0..1 (clamped; past the maximum fills the bar).</param>
        /// <param name="size">Icon edge in pixels (16 at 100% scaling).</param>
        public static Bitmap Render(double[] fractions, int size)
        {
            var bmp = new Bitmap(size, size, System.Drawing.Imaging.PixelFormat.Format32bppArgb);
            int barH = Math.Max(1, size / BarCount);
            int top = (size - barH * BarCount) / 2;   // e.g. 20 px -> 2 px bars, 2 px margin top and bottom
            int step = Math.Max(1, size / 16);          // zone column width: 1 px at 16, 2 px at 32
            int zoneStart = size - ZoneSteps * step;

            using (var g = Graphics.FromImage(bmp))
            using (var track = new SolidBrush(Track))
            {
                g.Clear(Color.Transparent);
                g.SmoothingMode = SmoothingMode.None;
                g.PixelOffsetMode = PixelOffsetMode.Half;

                for (int i = 0; i < BarCount; i++)
                {
                    int y = top + i * barH;
                    double f = Math.Max(0, Math.Min(1, fractions[i]));
                    int w = (int)Math.Round(f * size);
                    if (w == 0 && f > 0) w = 1; // any activity shows at least 1 px

                    if (w < size) g.FillRectangle(track, w, y, size - w, barH);

                    int plain = Math.Min(w, zoneStart);
                    if (plain > 0)
                        using (var b = new SolidBrush(BarColors[i]))
                            g.FillRectangle(b, 0, y, plain, barH);

                    for (int k = 1; k <= ZoneSteps && w > zoneStart; k++)
                    {
                        int x0 = zoneStart + (k - 1) * step;
                        int x1 = Math.Min(w, x0 + step);
                        if (x1 <= x0) break;
                        using (var b = new SolidBrush(Blend(BarColors[i], Red, (double)k / ZoneSteps)))
                            g.FillRectangle(b, x0, y, x1 - x0, barH);
                    }
                }
            }
            return bmp;
        }

        private static Color Blend(Color a, Color b, double t)
        {
            int Mix(int x, int z) => (int)Math.Round(x + (z - x) * t);
            return Color.FromArgb(Mix(a.R, b.R), Mix(a.G, b.G), Mix(a.B, b.B));
        }
    }
}
