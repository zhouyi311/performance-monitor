using System;
using System.Runtime.InteropServices;
using Microsoft.Win32;

namespace PerfTray
{
    /// <summary>One reading of all eight metrics.</summary>
    internal sealed class Sample
    {
        public double Cpu;        // %
        public double Ram;        // %
        public double Gpu;        // % (3D engine, like Task Manager)
        public ulong VramUsed;    // bytes (dedicated)
        public ulong VramTotal;   // bytes, 0 if unknown
        public double NetUp;      // bytes/s
        public double NetDown;    // bytes/s
        public double DiskRead;   // bytes/s
        public double DiskWrite;  // bytes/s

        public double VramPercent => VramTotal > 0 ? 100.0 * VramUsed / VramTotal : 0;
    }

    /// <summary>Reads CPU / GPU / network / disk through one PDH query, RAM through GlobalMemoryStatusEx.</summary>
    internal sealed class Sampler : IDisposable
    {
        private IntPtr _query;
        private readonly IntPtr _cpu, _gpu, _vram, _netUp, _netDown, _diskRead, _diskWrite;
        private readonly ulong _vramTotal;

        public Sampler()
        {
            if (Native.PdhOpenQuery(null, IntPtr.Zero, out _query) != 0)
                throw new InvalidOperationException("PdhOpenQuery failed");

            _cpu       = Add(@"\Processor Information(_Total)\% Processor Utility");
            _gpu       = Add(@"\GPU Engine(*engtype_3D)\Utilization Percentage");
            _vram      = Add(@"\GPU Adapter Memory(*)\Dedicated Usage");
            _netUp     = Add(@"\Network Interface(*)\Bytes Sent/sec");
            _netDown   = Add(@"\Network Interface(*)\Bytes Received/sec");
            _diskRead  = Add(@"\PhysicalDisk(_Total)\Disk Read Bytes/sec");
            _diskWrite = Add(@"\PhysicalDisk(_Total)\Disk Write Bytes/sec");

            _vramTotal = ReadVramTotal();

            // Rate counters need two collections; prime the first one now.
            Native.PdhCollectQueryData(_query);
        }

        public Sample Read()
        {
            Native.PdhCollectQueryData(_query);

            var s = new Sample
            {
                Cpu       = Math.Min(100, Read(_cpu, max: false)),
                Ram       = ReadRam(),
                Gpu       = Math.Min(100, Read(_gpu, max: false)),
                VramUsed  = (ulong)Read(_vram, max: true),
                VramTotal = _vramTotal,
                NetUp     = Read(_netUp, max: false),
                NetDown   = Read(_netDown, max: false),
                DiskRead  = Read(_diskRead, max: false),
                DiskWrite = Read(_diskWrite, max: false),
            };
            return s;
        }

        private IntPtr Add(string path)
        {
            // A missing counter (e.g. no GPU) just reads as 0.
            return Native.PdhAddEnglishCounter(_query, path, IntPtr.Zero, out IntPtr counter) == 0 ? counter : IntPtr.Zero;
        }

        /// <summary>Sum (or max) over all instances of a (possibly wildcard) counter.</summary>
        private static double Read(IntPtr counter, bool max)
        {
            if (counter == IntPtr.Zero) return 0;

            for (int attempt = 0; attempt < 2; attempt++)
            {
                uint size = 0;
                uint r = Native.PdhGetFormattedCounterArray(counter, Native.PDH_FMT_DOUBLE, ref size, out _, IntPtr.Zero);
                if (r != Native.PDH_MORE_DATA || size == 0) return 0;

                IntPtr buf = Marshal.AllocHGlobal((int)size);
                try
                {
                    r = Native.PdhGetFormattedCounterArray(counter, Native.PDH_FMT_DOUBLE, ref size, out uint count, buf);
                    if (r == Native.PDH_MORE_DATA) continue; // instances appeared in between; retry
                    if (r != 0) return 0;

                    int itemSize = Marshal.SizeOf(typeof(Native.PDH_FMT_COUNTERVALUE_ITEM));
                    double acc = 0;
                    for (int i = 0; i < count; i++)
                    {
                        var item = (Native.PDH_FMT_COUNTERVALUE_ITEM)Marshal.PtrToStructure(
                            buf + i * itemSize, typeof(Native.PDH_FMT_COUNTERVALUE_ITEM));
                        if (item.FmtValue.CStatus > 1) continue; // only VALID_DATA (0) / NEW_DATA (1)
                        double v = item.FmtValue.doubleValue;
                        acc = max ? Math.Max(acc, v) : acc + v;
                    }
                    return acc;
                }
                finally
                {
                    Marshal.FreeHGlobal(buf);
                }
            }
            return 0;
        }

        private static double ReadRam()
        {
            var m = new Native.MEMORYSTATUSEX { dwLength = (uint)Marshal.SizeOf(typeof(Native.MEMORYSTATUSEX)) };
            if (!Native.GlobalMemoryStatusEx(ref m) || m.ullTotalPhys == 0) return 0;
            return 100.0 * (m.ullTotalPhys - m.ullAvailPhys) / m.ullTotalPhys;
        }

        /// <summary>Largest dedicated video memory among display adapters, from the driver's registry entry.</summary>
        private static ulong ReadVramTotal()
        {
            const string cls = @"SYSTEM\CurrentControlSet\Control\Class\{4d36e968-e325-11ce-bfc1-08002be10318}";
            ulong best = 0;
            try
            {
                using (var root = Registry.LocalMachine.OpenSubKey(cls))
                {
                    if (root == null) return 0;
                    foreach (var name in root.GetSubKeyNames())
                    {
                        try
                        {
                            using (var k = root.OpenSubKey(name))
                            {
                                if (k == null) continue;
                                ulong v = ToULong(k.GetValue("HardwareInformation.qwMemorySize"));
                                if (v == 0) v = ToULong(k.GetValue("HardwareInformation.MemorySize"));
                                if (v > best) best = v;
                            }
                        }
                        catch { /* e.g. "Properties" subkey is not readable */ }
                    }
                }
            }
            catch { }
            return best;
        }

        private static ulong ToULong(object o)
        {
            switch (o)
            {
                case long l: return (ulong)l;
                case int i: return (uint)i;
                case byte[] b when b.Length >= 8: return BitConverter.ToUInt64(b, 0);
                case byte[] b when b.Length >= 4: return BitConverter.ToUInt32(b, 0);
                default: return 0;
            }
        }

        public void Dispose()
        {
            if (_query != IntPtr.Zero)
            {
                Native.PdhCloseQuery(_query);
                _query = IntPtr.Zero;
            }
        }
    }
}
