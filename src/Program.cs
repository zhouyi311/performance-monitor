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
            // CPU, RAM, GPU, VRAM, Disk R, Disk W (past max -> red tip), Net up, Net down (exactly full -> red tip)
            double[] demo = { 0.25, 0.60, 0.10, 0.35, 0.45, 1.3, 0.05, 1.0 };

            SavePng(BarIcon.Render(live, 16), Path.Combine(outDir, "icon-live-16.png"), 10);
            SavePng(BarIcon.Render(demo, 16), Path.Combine(outDir, "icon-demo-16.png"), 10);
            SavePng(BarIcon.Render(demo, 20), Path.Combine(outDir, "icon-demo-20.png"), 8);
            SavePng(BarIcon.Render(demo, 24), Path.Combine(outDir, "icon-demo-24.png"), 7);
            return 0;
        }

        private static void SavePng(Bitmap bmp, string path, int zoom)
        {
            using (bmp)
            using (var big = new Bitmap(bmp.Width * zoom, bmp.Height * zoom, PixelFormat.Format32bppArgb))
            using (var g = Graphics.FromImage(big))
            {
                // Grey checkerboard-free backdrop: half dark taskbar, half light taskbar.
                g.FillRectangle(Brushes.Black, 0, 0, big.Width / 2, big.Height);
                g.FillRectangle(Brushes.White, big.Width / 2, 0, big.Width - big.Width / 2, big.Height);
                g.InterpolationMode = InterpolationMode.NearestNeighbor;
                g.PixelOffsetMode = PixelOffsetMode.Half;
                g.DrawImage(bmp, new Rectangle(0, 0, big.Width, big.Height));
                big.Save(path, ImageFormat.Png);
            }
        }
    }
}
