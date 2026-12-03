using System;
using System.Drawing;
using System.Drawing.Drawing2D;
using System.Drawing.Imaging;
using System.IO;
using System.Text;
using System.Threading;
using System.Windows.Forms;

namespace PerfTray
{
    internal static class Program
    {
        [STAThread]
        private static int Main(string[] args)
        {
            if (args.Length >= 2 && args[0] == "--selftest")
                return SelfTest(args[1]);

            using (new Mutex(true, @"Local\PerfTray.SingleInstance", out bool first))
            {
                if (!first) return 0;

                // Deliberately no Application.EnableVisualStyles(): classic controls everywhere.
                Application.SetCompatibleTextRenderingDefault(false);
                Application.Run(new TrayApp());
            }
            return 0;
        }

        /// <summary>
        /// Headless check: takes a few readings, writes them to selftest.txt and renders the
        /// icon (actual size and enlarged 10x) as PNGs into the given folder.
        /// </summary>
        private static int SelfTest(string outDir)
        {
            Directory.CreateDirectory(outDir);
            var log = new StringBuilder();
            var settings = new Settings();
            Sample last = null;

            using (var sampler = new Sampler())
            {
                for (int i = 0; i < 3; i++)
                {
                    Thread.Sleep(1000);
                    last = sampler.Read();
                    log.AppendLine("--- sample " + (i + 1));
                    log.AppendLine(TrayApp.FormatTooltip(last));
                }
            }

            int size = Native.GetSystemMetrics(Native.SM_CXSMICON);
            log.AppendLine("--- small icon size: " + size);
            File.WriteAllText(Path.Combine(outDir, "selftest.txt"), log.ToString(), Encoding.UTF8);

            double[] live = TrayApp.Fractions(last, settings);
            // CPU, RAM, GPU, VRAM, Disk R (1 zone col), Disk W (past max), Net up (2 zone cols), Net down (full)
            double[] demo = { 0.25, 0.60, 0.10, 0.35, 0.85, 1.3, 0.94, 1.0 };

            SavePng(BarIcon.Render(live, 16), Path.Combine(outDir, "icon-live-16.png"), 10);
            SavePng(BarIcon.Render(demo, 16), Path.Combine(outDir, "icon-demo-16.png"), 10);
            SavePng(BarIcon.Render(demo, 20), Path.Combine(outDir, "icon-demo-20.png"), 8);
            SavePng(BarIcon.Render(demo, 24), Path.Combine(outDir, "icon-demo-24.png"), 7);
            return 0;
        }

        private static void SavePng(Bitmap bmp, string path, int zoom)
        {
            // Two whole copies side by side: one on a dark taskbar colour, one on a light one.
            int tile = bmp.Width * zoom, pad = zoom * 2;
            using (bmp)
            using (var big = new Bitmap(2 * (tile + 2 * pad), tile + 2 * pad, PixelFormat.Format32bppArgb))
            using (var g = Graphics.FromImage(big))
            using (var dark = new SolidBrush(Color.FromArgb(0x20, 0x20, 0x20)))
            using (var light = new SolidBrush(Color.FromArgb(0xEE, 0xEE, 0xEE)))
            {
                int half = tile + 2 * pad;
                g.FillRectangle(dark, 0, 0, half, big.Height);
                g.FillRectangle(light, half, 0, half, big.Height);
                g.InterpolationMode = InterpolationMode.NearestNeighbor;
                g.PixelOffsetMode = PixelOffsetMode.Half;
                g.DrawImage(bmp, new Rectangle(pad, pad, tile, tile));
                g.DrawImage(bmp, new Rectangle(half + pad, pad, tile, tile));
                big.Save(path, ImageFormat.Png);
            }
        }
    }
}
