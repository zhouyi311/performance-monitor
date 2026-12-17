// PerfTray, macOS version (Objective-C++).
// A port of the Windows C++ version (cpp/src/main.cpp): same bars, colours, flyout, settings and
// behaviour. The menu bar is short but wide, so the icon stands its bars up: 8 vertical bars,
// filling from the bottom, warning zone at the top.
//
// Build: mac/build.sh (clang++, no Xcode project). Needs macOS 13 or later.

#import <Cocoa/Cocoa.h>
#import <IOKit/IOKitLib.h>
#import <ServiceManagement/ServiceManagement.h>
#include <mach/mach.h>
#include <mach/vm_page_size.h>
#include <sys/sysctl.h>
#include <sys/socket.h>
#include <net/if.h>
#include <net/route.h>
#include <unistd.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <string>
#include <vector>

static void HideFlyout();
static void TogglePin();
static void ToggleOnTop();
static void ToggleCompact();
static void MouseOver(bool inside);
static int HoverAt(NSPoint p);
static void SetHover(int h);
static void PaintFlyout(NSSize size, CGFloat scale);
static void SaveFlyoutPos();
static void ShowSettings(bool firstRun);
static bool TrySaveSettings();

// ===================================================================== settings
// Full-scale values ("a bar is full at") for the bars with no natural 100%.
// MB/s, 1 MB = 1,000,000 bytes. A reading above it fills the bar.
// Stored in the app's user defaults under the same names as in the Windows PerfTray.ini
// (defaults read <bundle id>). No saved settings = first run.

struct Settings
{
    double netDown = 12.5; // 100 Mbps
    double netUp = 12.5;   // 100 Mbps
    double disk = 600;     // SATA III
    double interval = 1;   // seconds between updates
};

static const double kMinInterval = 0.5, kMaxInterval = 10;
static const double kBytesPerMB = 1000000.0;
static Settings g_settings;

static NSUserDefaults* Defaults() { return [NSUserDefaults standardUserDefaults]; }
static bool g_noSave; // after Remove Settings nothing is written any more

static NSTimeInterval IntervalSec(const Settings& s)
{
    return s.interval < kMinInterval ? kMinInterval : (s.interval > kMaxInterval ? kMaxInterval : s.interval);
}

static bool ReadNumber(NSString* key, double* out)
{
    id v = [Defaults() objectForKey:key];
    if (![v isKindOfClass:[NSNumber class]] && ![v isKindOfClass:[NSString class]]) return false;
    double d = [v doubleValue];
    if (!(d > 0)) return false;
    *out = d;
    return true;
}

static void LoadSettings(Settings& s)
{
    ReadNumber(@"NetDownMax", &s.netDown); // a missing or bad value keeps the default
    ReadNumber(@"NetUpMax", &s.netUp);
    ReadNumber(@"DiskMax", &s.disk);
    double v;
    if (ReadNumber(@"UpdateSeconds", &v) && v >= kMinInterval && v <= kMaxInterval) s.interval = v;
}

static bool SettingsSaved()
{
    double v;
    return ReadNumber(@"NetDownMax", &v);
}

static void SaveSettings(const Settings& s)
{
    if (g_noSave) return;
    NSUserDefaults* d = Defaults();
    [d setDouble:s.netDown forKey:@"NetDownMax"];
    [d setDouble:s.netUp forKey:@"NetUpMax"];
    [d setDouble:s.disk forKey:@"DiskMax"];
    [d setDouble:s.interval forKey:@"UpdateSeconds"];
}

// ===================================================================== start at login
// The app itself as a login item (SMAppService, macOS 13+). Per user, no admin rights, and
// listed (and switchable) in System Settings > General > Login Items.

static bool IsAutoStart()
{
    return SMAppService.mainAppService.status == SMAppServiceStatusEnabled;
}

// nil on success, otherwise a message for the user.
static NSString* SetAutoStart(bool on)
{
    SMAppService* svc = SMAppService.mainAppService;
    NSError* err = nil;
    if (on)
    {
        if (![svc registerAndReturnError:&err] && svc.status != SMAppServiceStatusRequiresApproval)
            return err.localizedDescription ?: @"Could not add PerfTray to the login items.";
        if (svc.status == SMAppServiceStatusRequiresApproval)
        {
            [SMAppService openSystemSettingsLoginItems];
            return @"Turn PerfTray on under Login Items in System Settings to finish.";
        }
    }
    else if (svc.status != SMAppServiceStatusNotRegistered && ![svc unregisterAndReturnError:&err])
        return err.localizedDescription ?: @"Could not remove PerfTray from the login items.";
    return nil;
}

// ===================================================================== sampling
// CPU through host_processor_info, RAM through host_statistics64, GPU through the IOAccelerator
// statistics in the IORegistry, disk through IOBlockStorageDriver statistics, network through the
// 64-bit interface counters of sysctl NET_RT_IFLIST2. Rates are differences between two readings.

struct Sample
{
    double cpu, ram, gpu;           // %
    uint64_t ramUsed, ramTotal;     // bytes
    uint64_t vramUsed, vramTotal;   // bytes
    double netUp, netDown;          // bytes/s
    double diskRead, diskWrite;     // bytes/s

    double VramPercent() const { return vramTotal ? 100.0 * (double)vramUsed / (double)vramTotal : 0; }
};

static host_t g_host;
static uint64_t g_ramTotal;

// ---- CPU ----

struct CpuTicks { uint32_t busy, total; }; // 32-bit tick counters: differences wrap correctly
static std::vector<CpuTicks> g_cpuPrev;
static std::vector<double> g_coreLoad;     // % per logical processor, in the system's order
static double g_cpuTotal;

static void ReadCpu()
{
    natural_t n = 0;
    processor_info_array_t info = nullptr;
    mach_msg_type_number_t infoCount = 0;
    if (host_processor_info(g_host, PROCESSOR_CPU_LOAD_INFO, &n, &info, &infoCount) != KERN_SUCCESS) return;
    const processor_cpu_load_info_data_t* load = reinterpret_cast<const processor_cpu_load_info_data_t*>(info);

    bool first = g_cpuPrev.size() != n;
    if (first) g_cpuPrev.assign(n, CpuTicks{ 0, 0 });
    g_coreLoad.resize(n);
    uint64_t busySum = 0, totalSum = 0;
    for (natural_t i = 0; i < n; i++)
    {
        const unsigned int* t = load[i].cpu_ticks;
        uint32_t busy = t[CPU_STATE_USER] + t[CPU_STATE_SYSTEM] + t[CPU_STATE_NICE];
        uint32_t total = busy + t[CPU_STATE_IDLE];
        uint32_t db = busy - g_cpuPrev[i].busy, dt = total - g_cpuPrev[i].total;
        g_cpuPrev[i] = { busy, total };
        if (first) db = dt = 0;
        g_coreLoad[i] = dt ? 100.0 * db / dt : 0;
        busySum += db;
        totalSum += dt;
    }
    g_cpuTotal = totalSum ? 100.0 * (double)busySum / (double)totalSum : 0;
    vm_deallocate(mach_task_self(), (vm_address_t)info, infoCount * sizeof(integer_t));
}

// CPU topology, read once: physical cores, threads, P and E cores (Apple silicon).
// Logical processors are numbered so that the threads of one core are next to each other.
static int g_physCores, g_threads, g_pCores, g_eCores, g_threadsPerCore = 1;
static bool g_hybrid;

static int SysctlInt(const char* name)
{
    int v = 0;
    size_t len = sizeof v;
    return sysctlbyname(name, &v, &len, nullptr, 0) == 0 ? v : 0;
}

static void ReadTopology()
{
    g_physCores = SysctlInt("hw.physicalcpu");
    g_threads = SysctlInt("hw.logicalcpu");
    if (g_physCores > 0 && g_threads > g_physCores && g_threads % g_physCores == 0)
        g_threadsPerCore = g_threads / g_physCores;
    if (SysctlInt("hw.nperflevels") >= 2) // perflevel0 = fastest
    {
        g_pCores = SysctlInt("hw.perflevel0.physicalcpu");
        g_eCores = SysctlInt("hw.perflevel1.physicalcpu");
        g_hybrid = g_pCores > 0 && g_eCores > 0;
    }
}

// Apple silicon: which logical CPUs are P- and E-cores, from the device tree
// (IODeviceTree:/cpus/cpuN, "cluster-type" = "P" or "E"). Empty if unknown or not hybrid.
static std::vector<char> g_cpuKind;

static void ReadCoreKinds()
{
    if (!g_hybrid || g_threads <= 0) return;
    std::vector<char> kind((size_t)g_threads, 0);
    io_registry_entry_t cpus = IORegistryEntryFromPath(kIOMainPortDefault, "IODeviceTree:/cpus");
    if (!cpus) return;
    io_iterator_t it = 0;
    if (IORegistryEntryGetChildIterator(cpus, kIODeviceTreePlane, &it) == KERN_SUCCESS)
    {
        for (io_registry_entry_t e; (e = IOIteratorNext(it));)
        {
            NSData* type = CFBridgingRelease(IORegistryEntryCreateCFProperty(e, CFSTR("cluster-type"), kCFAllocatorDefault, 0));
            NSData* idData = CFBridgingRelease(IORegistryEntryCreateCFProperty(e, CFSTR("logical-cpu-id"), kCFAllocatorDefault, 0));
            int id = -1;
            if ([idData isKindOfClass:[NSData class]] && idData.length >= 4)
            {
                uint32_t v;
                memcpy(&v, idData.bytes, 4);
                id = (int)v;
            }
            else
            {
                io_name_t name;
                if (IORegistryEntryGetName(e, name) == KERN_SUCCESS) sscanf(name, "cpu%d", &id);
            }
            char k = ([type isKindOfClass:[NSData class]] && type.length) ? ((const char*)type.bytes)[0] : 0;
            if (id >= 0 && id < g_threads && (k == 'P' || k == 'E')) kind[(size_t)id] = k;
            IOObjectRelease(e);
        }
        IOObjectRelease(it);
    }
    IOObjectRelease(cpus);

    int e = 0;
    for (char k : kind)
    {
        if (!k) return; // incomplete: keep the plain C names
        if (k == 'E') e++;
    }
    if (e == g_eCores) g_cpuKind = kind;
}

// Flyout order: P-cores first, then E-cores (Apple silicon numbers its E-cores first).
static std::vector<int> CpuOrder(size_t n)
{
    std::vector<int> order;
    for (int pass = 0; pass < 2; pass++)
        for (size_t i = 0; i < n; i++)
        {
            bool isE = i < g_cpuKind.size() && g_cpuKind[i] == 'E';
            if (isE == (pass == 1)) order.push_back((int)i);
        }
    return order;
}

// Flyout name of logical processor i: "C0 T0" / "C0 T1" with Hyper-Threading (Intel), "C3" for a
// core with one thread. On Apple silicon with known P/E cores: "P0" ... and "E0" ..., each kind
// counted on its own. Counted from 0 like the system.
static NSString* ThreadName(int i)
{
    if ((size_t)i < g_cpuKind.size())
    {
        int n = 0;
        for (int j = 0; j < i; j++)
            if (g_cpuKind[(size_t)j] == g_cpuKind[(size_t)i]) n++;
        return [NSString stringWithFormat:@"%c%d", g_cpuKind[(size_t)i], n];
    }
    if (g_threadsPerCore > 1)
        return [NSString stringWithFormat:@"C%d T%d", i / g_threadsPerCore, i % g_threadsPerCore];
    return [NSString stringWithFormat:@"C%d", i];
}

// ---- RAM ----
// "Memory Used" as Activity Monitor shows it: app memory + wired + compressed.

static uint64_t ReadRamUsed()
{
    vm_statistics64_data_t vs;
    mach_msg_type_number_t c = HOST_VM_INFO64_COUNT;
    if (host_statistics64(g_host, HOST_VM_INFO64, (host_info64_t)&vs, &c) != KERN_SUCCESS) return 0;
    uint64_t app = vs.internal_page_count > vs.purgeable_count ? vs.internal_page_count - vs.purgeable_count : 0;
    uint64_t used = (app + vs.wire_count + vs.compressor_page_count) * (uint64_t)vm_kernel_page_size;
    return used < g_ramTotal ? used : g_ramTotal;
}

// ---- GPU ----
// Each GPU driver (IOAccelerator) publishes "PerformanceStatistics". Not a documented API, but
// the keys have been stable for years. Apple silicon has unified memory: the GPU's memory in use
// is measured against all of the RAM.

static std::vector<io_registry_entry_t> g_gpus;
static uint64_t g_vramTotal;

static void GpuInit()
{
    io_iterator_t it = 0;
    if (IOServiceGetMatchingServices(kIOMainPortDefault, IOServiceMatching("IOAccelerator"), &it) != KERN_SUCCESS) return;
    for (io_registry_entry_t e; (e = IOIteratorNext(it));)
    {
        g_gpus.push_back(e); // kept for the life of the app
        id mb = CFBridgingRelease(IORegistryEntrySearchCFProperty(e, kIOServicePlane, CFSTR("VRAM,totalMB"), kCFAllocatorDefault,
                                                                  kIORegistryIterateRecursively | kIORegistryIterateParents));
        if ([mb isKindOfClass:[NSNumber class]])
        {
            uint64_t v = [mb unsignedLongLongValue] * 1024 * 1024;
            if (v > g_vramTotal) g_vramTotal = v;
        }
    }
    IOObjectRelease(it);
    if (!g_vramTotal && !g_gpus.empty()) g_vramTotal = g_ramTotal; // unified memory
}

static double NumberIn(NSDictionary* d, NSArray<NSString*>* keys)
{
    for (NSString* k in keys)
    {
        id v = d[k];
        if ([v isKindOfClass:[NSNumber class]]) return [v doubleValue];
    }
    return -1;
}

static void ReadGpu(double* util, uint64_t* memUsed)
{
    double u = 0, m = 0;
    for (io_registry_entry_t e : g_gpus)
    {
        NSDictionary* perf = CFBridgingRelease(IORegistryEntryCreateCFProperty(e, CFSTR("PerformanceStatistics"), kCFAllocatorDefault, 0));
        if (![perf isKindOfClass:[NSDictionary class]]) continue;
        double v = NumberIn(perf, @[ @"Device Utilization %", @"GPU Activity(%)" ]);
        if (v > u) u = v;
        v = NumberIn(perf, @[ @"In use system memory", @"vramUsedBytes" ]);
        if (v > m) m = v;
    }
    *util = u < 100 ? u : 100;
    *memUsed = (uint64_t)m;
}

// ---- disk ----

static void ReadDiskTotals(uint64_t* read, uint64_t* written)
{
    *read = *written = 0;
    io_iterator_t it = 0;
    if (IOServiceGetMatchingServices(kIOMainPortDefault, IOServiceMatching("IOBlockStorageDriver"), &it) != KERN_SUCCESS) return;
    for (io_registry_entry_t e; (e = IOIteratorNext(it));)
    {
        NSDictionary* st = CFBridgingRelease(IORegistryEntryCreateCFProperty(e, CFSTR("Statistics"), kCFAllocatorDefault, 0));
        if ([st isKindOfClass:[NSDictionary class]])
        {
            *read += [st[@"Bytes (Read)"] unsignedLongLongValue];
            *written += [st[@"Bytes (Write)"] unsignedLongLongValue];
        }
        IOObjectRelease(e);
    }
    IOObjectRelease(it);
}

// ---- network ----

static std::vector<char> g_ifBuf;

static void ReadNetTotals(uint64_t* in, uint64_t* out)
{
    *in = *out = 0;
    int mib[6] = { CTL_NET, PF_ROUTE, 0, 0, NET_RT_IFLIST2, 0 };
    size_t len = 0;
    if (sysctl(mib, 6, nullptr, &len, nullptr, 0) != 0) return;
    if (g_ifBuf.size() < len) g_ifBuf.resize(len + len / 4 + 256);
    len = g_ifBuf.size();
    if (sysctl(mib, 6, g_ifBuf.data(), &len, nullptr, 0) != 0) return;

    for (size_t off = 0; off + sizeof(if_msghdr) <= len;)
    {
        if_msghdr h;
        memcpy(&h, g_ifBuf.data() + off, sizeof h);
        if (h.ifm_msglen == 0) break;
        if (h.ifm_type == RTM_IFINFO2 && off + sizeof(if_msghdr2) <= len)
        {
            if_msghdr2 h2;
            memcpy(&h2, g_ifBuf.data() + off, sizeof h2);
            if (!(h2.ifm_flags & IFF_LOOPBACK))
            {
                *in += h2.ifm_data.ifi_ibytes;
                *out += h2.ifm_data.ifi_obytes;
            }
        }
        off += h.ifm_msglen;
    }
}

// ---- together ----

static double g_lastTime;
static uint64_t g_prevTotals[4]; // disk read, disk written, net in, net out
static bool g_primed;

static void SamplerRead(Sample& s)
{
    double now = [NSProcessInfo processInfo].systemUptime, dt = now - g_lastTime;
    ReadCpu();

    uint64_t cur[4];
    ReadDiskTotals(&cur[0], &cur[1]);
    ReadNetTotals(&cur[2], &cur[3]);
    double rate[4];
    for (int k = 0; k < 4; k++)
        rate[k] = (g_primed && dt > 0 && cur[k] >= g_prevTotals[k]) ? (double)(cur[k] - g_prevTotals[k]) / dt : 0;
    memcpy(g_prevTotals, cur, sizeof cur);
    g_lastTime = now;
    g_primed = true;

    s.cpu = g_cpuTotal < 100 ? g_cpuTotal : 100;
    s.ramTotal = g_ramTotal;
    s.ramUsed = ReadRamUsed();
    s.ram = g_ramTotal ? 100.0 * (double)s.ramUsed / (double)g_ramTotal : 0;
    ReadGpu(&s.gpu, &s.vramUsed);
    s.vramTotal = g_vramTotal;
    s.diskRead = rate[0];
    s.diskWrite = rate[1];
    s.netDown = rate[2];
    s.netUp = rate[3];
}

static void SamplerInit()
{
    g_host = mach_host_self();
    uint64_t mem = 0;
    size_t len = sizeof mem;
    if (sysctlbyname("hw.memsize", &mem, &len, nullptr, 0) == 0) g_ramTotal = mem;
    GpuInit();
    Sample s = {};
    SamplerRead(s); // rates need two readings: prime the first
}

// Bar values in icon order. 1 = full; above 1 = past the configured maximum.
static const int kBars = 8;

static void Fractions(const Sample& s, const Settings& st, double f[kBars])
{
    f[0] = s.cpu / 100;
    f[1] = s.ram / 100;
    f[2] = s.gpu / 100;
    f[3] = s.VramPercent() / 100;
    f[4] = s.diskRead / (st.disk * kBytesPerMB);
    f[5] = s.diskWrite / (st.disk * kBytesPerMB);
    f[6] = s.netUp / (st.netUp * kBytesPerMB);
    f[7] = s.netDown / (st.netDown * kBytesPerMB);
}

// ===================================================================== icon
// 8 vertical bars, left to right: CPU, RAM, GPU, VRAM, Disk R, Disk W, Net up, Net down,
// filling from the bottom. Pairs share a hue (bright / dark). The top 3 steps are a warning
// zone: the last one is pure red, the two below it blend the bar colour toward red (1/3, 2/3).
// Drawn pixel by pixel for 1x and 2x screens, so every bar edge sits on a whole pixel.

static const int kZoneSteps = 3;
static const int kBarWidthPt = 2; // each bar, in points (4 px on Retina): 8 bars = 16 pt
static const uint32_t kBarColors[kBars] = {
    0x4CD964, 0x1F8F3A, // CPU / RAM      green
    0xFFB03A, 0xC86A00, // GPU / VRAM     orange
    0xD08CFF, 0x8A3FD1, // Disk R / W     purple
    0x5AB8FF, 0x1F6FD0, // Net up / down  blue
};
static const uint32_t kRed = 0xFF3030;
static const uint32_t kTrack = (70u << 24) | 0x808080; // faint, so idle bars stay visible on any menu bar
static int g_iconHeightPt = 18;

static uint32_t Blend(uint32_t a, uint32_t b, double t)
{
    uint32_t out = 0xFF000000u;
    for (int sh = 0; sh <= 16; sh += 8)
    {
        int x = (a >> sh) & 0xFF, z = (b >> sh) & 0xFF;
        out |= (uint32_t)lround(x + (z - x) * t) << sh;
    }
    return out;
}

// Fills (barW * kBars) x h pixels (0xAARRGGBB, straight alpha, row 0 at the top).
static void Render(const double f[kBars], int barW, int h, uint32_t* px)
{
    int w = barW * kBars;
    memset(px, 0, (size_t)w * h * 4);
    int step = h / 16 > 0 ? h / 16 : 1; // warning-zone step: 1 px at 18 px, 2 px at 36 px
    int zoneStart = h - kZoneSteps * step;

    for (int i = 0; i < kBars; i++)
    {
        double v = f[i];
        if (!(v > 0)) v = 0;
        if (v > 1) v = 1;
        int len = (int)lround(v * h);
        if (len == 0 && v > 0) len = 1; // any activity shows at least 1 px

        uint32_t bar = 0xFF000000u | kBarColors[i];
        for (int k = 0; k < h; k++) // k = distance from the bottom
        {
            uint32_t c;
            if (k >= len) c = kTrack;
            else if (k < zoneStart) c = bar;
            else c = Blend(bar, kRed, (double)((k - zoneStart) / step + 1) / kZoneSteps);
            uint32_t* row = px + (size_t)(h - 1 - k) * w;
            for (int x = i * barW; x < (i + 1) * barW; x++) row[x] = c;
        }
    }
}

// Straight-alpha ARGB pixels -> bitmap (premultiplied RGBA, sRGB).
static NSBitmapImageRep* RepFromPixels(const uint32_t* px, int w, int h)
{
    NSBitmapImageRep* rep = [[NSBitmapImageRep alloc] initWithBitmapDataPlanes:nullptr
                                                                      pixelsWide:w
                                                                      pixelsHigh:h
                                                                   bitsPerSample:8
                                                                 samplesPerPixel:4
                                                                        hasAlpha:YES
                                                                        isPlanar:NO
                                                                  colorSpaceName:NSCalibratedRGBColorSpace
                                                                     bytesPerRow:w * 4
                                                                    bitsPerPixel:32];
    unsigned char* d = rep.bitmapData;
    for (int i = 0; i < w * h; i++)
    {
        uint32_t p = px[i], a = p >> 24;
        d[i * 4 + 0] = (unsigned char)((((p >> 16) & 0xFF) * a + 127) / 255);
        d[i * 4 + 1] = (unsigned char)((((p >> 8) & 0xFF) * a + 127) / 255);
        d[i * 4 + 2] = (unsigned char)(((p & 0xFF) * a + 127) / 255);
        d[i * 4 + 3] = (unsigned char)a;
    }
    return [rep bitmapImageRepByRetaggingWithColorSpace:[NSColorSpace sRGBColorSpace]];
}

static NSBitmapImageRep* IconRep(const double f[kBars], int scale)
{
    int barW = kBarWidthPt * scale, h = g_iconHeightPt * scale, w = barW * kBars;
    std::vector<uint32_t> px((size_t)w * h);
    Render(f, barW, h, px.data());
    NSBitmapImageRep* rep = RepFromPixels(px.data(), w, h);
    rep.size = NSMakeSize(kBarWidthPt * kBars, g_iconHeightPt); // points
    return rep;
}

static NSImage* MakeIcon(const double f[kBars])
{
    NSImage* img = [[NSImage alloc] initWithSize:NSMakeSize(kBarWidthPt * kBars, g_iconHeightPt)];
    [img addRepresentation:IconRep(f, 1)];
    [img addRepresentation:IconRep(f, 2)];
    [img setTemplate:NO]; // the colours carry meaning ("template" is a C++ keyword: no dot syntax)
    return img;
}

// ===================================================================== tooltip

static std::string Rate(double bps)
{
    char b[32];
    if (bps >= 1e6) snprintf(b, sizeof b, "%.1f MB/s", bps / 1e6);
    else snprintf(b, sizeof b, "%.0f KB/s", bps / 1e3);
    return b;
}

static NSString* FormatTooltip(const Sample& s)
{
    const double GiB = 1024.0 * 1024 * 1024; // memory sizes in binary GB, like Activity Monitor
    char vram[64], buf[256];
    if (s.vramTotal)
        snprintf(vram, sizeof vram, "VRAM %.0f%% (%.1f/%.0f GB)", s.VramPercent(), s.vramUsed / GiB, s.vramTotal / GiB);
    else
        snprintf(vram, sizeof vram, "VRAM n/a");
    snprintf(buf, sizeof buf, "CPU %.0f%%  RAM %.0f%%\nGPU %.0f%%  %s\nDisk R %s  W %s\nNet ↑%s  ↓%s",
             s.cpu, s.ram, s.gpu, vram, Rate(s.diskRead).c_str(), Rate(s.diskWrite).c_str(),
             Rate(s.netUp).c_str(), Rate(s.netDown).c_str());
    return [NSString stringWithUTF8String:buf];
}

// ===================================================================== flyout
// Click on the menu bar icon: a small dark panel under it. It closes when it loses focus, on Esc,
// or when the icon is clicked again. Its title bar holds three toggles, grey when off and white
// bold when on:
//   Compact  bars only: no text, no frames, half the width. There is no title bar; the toggles
//            appear as icons over the top-right corner while the mouse is over the flyout, and
//            go 1 s after it leaves.
//   On top   keeps a pinned flyout above other windows.
//   Pin      keeps it open: it no longer closes on losing focus and can be dragged from
//            anywhere. Esc or a click on the icon still closes it.
// The toggles, the position, and whether a pinned flyout is open are remembered; a flyout that
// was pinned and open when PerfTray quit opens again at start.
// Body: plain bars, label left and value right, no warning zone. Threads are yellow-green, a
// shade apart from the CPU total.
//
//   CPU (total)                  1 bar
//   threads                      4 per row
//   RAM / GPU / VRAM             1 bar each
//   Disk read | Disk write       2 per row
//   Net up    | Net down         2 per row

static NSPanel* g_panel;
static NSView* g_view;
static NSFont *g_font, *g_fontBold;
static Sample g_last;            // latest reading, drawn by the flyout
static double g_flyoutHiddenAt;  // to tell "click that closed it" from "click to open"

static bool g_pinned, g_onTop, g_compact;
static bool g_flyoutWasOpen;     // read at start: pinned and open when PerfTray last quit
static bool g_hasFlyoutPos;
static CGFloat g_flyoutX, g_flyoutTop; // top-left of a pinned flyout, screen coordinates (y up)
static NSRect g_rcCompact, g_rcOnTop, g_rcPin; // toggles, view coordinates (y down)
static CGFloat g_titleH;
enum { kHoverNone, kHoverCompact, kHoverOnTop, kHoverPin };
static int g_hover;
static bool g_overlay;           // compact: the toggles are showing
static NSTimer* g_overlayTimer;  // hides them 1 s after the mouse leaves
static const uint32_t kThreadColor = 0xA8D84C; // yellow-green: CPU's family, apart from the total

// Dark panel colours.
static const uint32_t kPanelBg = 0x202020;
static const uint32_t kBorder = 0x4A4A4A;
static const uint32_t kCellFrame = 0x3C3C3C;
static const uint32_t kCellTrack = 0x2B2B2B;
static const uint32_t kCellText = 0xE8E8E8;
static const uint32_t kTitleText = 0xC8C8C8;
static const uint32_t kToggleOff = 0x808080;
static const uint32_t kToggleOn = 0xFFFFFF;
static const uint32_t kToggleHover = 0x333333;
static const uint32_t kSeparator = 0x555555;

// 11 x 11 dot icons, '#' = one dot = 1 point (2 pixels on Retina screens).
static const int kIconSize = 11;
static const char* const kIconPin[kIconSize] = {
    "...........",
    "....###....",
    "....#.#....",
    "...#...#...",
    "...#...#...",
    "..#######..",
    ".....#.....",
    ".....#.....",
    ".....#.....",
    ".....#.....",
    "...........",
};
static const char* const kIconPinned[kIconSize] = { // filled head
    "...........",
    "....###....",
    "....###....",
    "...#####...",
    "...#####...",
    "..#######..",
    ".....#.....",
    ".....#.....",
    ".....#.....",
    ".....#.....",
    "...........",
};
static const char* const kIconCompact[kIconSize] = { // bars only
    "...........",
    "#########..",
    "...........",
    "#####......",
    "...........",
    "###########",
    "...........",
    "######.....",
    "...........",
    "########...",
    "...........",
};
static const char* const kIconOnTop[kIconSize] = { // arrow up to a bar
    ".#########.",
    "...........",
    ".....#.....",
    "....###....",
    "...#.#.#...",
    "..#..#..#..",
    ".....#.....",
    ".....#.....",
    ".....#.....",
    ".....#.....",
    "...........",
};

static NSColor* Color(uint32_t rgb)
{
    return [NSColor colorWithSRGBRed:((rgb >> 16) & 0xFF) / 255.0 green:((rgb >> 8) & 0xFF) / 255.0 blue:(rgb & 0xFF) / 255.0 alpha:1];
}

static uint32_t FillColor(uint32_t rgb)
{
    return Blend(rgb, 0x202020, 0.35) & 0xFFFFFF; // the icon colours, toned down so light text stays readable
}

static void FillSolid(NSRect r, uint32_t c)
{
    [Color(c) setFill];
    NSRectFill(r);
}

static void CreateFonts()
{
    g_font = [NSFont monospacedDigitSystemFontOfSize:12 weight:NSFontWeightRegular];
    g_fontBold = [NSFont monospacedDigitSystemFontOfSize:12 weight:NSFontWeightBold];
}

static CGFloat TextWidth(NSString* s, NSFont* f) { return ceil([s sizeWithAttributes:@{ NSFontAttributeName : f }].width); }
static CGFloat LineHeight(NSFont* f) { return ceil(f.ascender - f.descender + f.leading); }

enum { kLeft, kRight, kCenter };

// s inside r, vertically centred, cut short with "…" if it does not fit. Needs a flipped context.
static void DrawString(NSString* s, NSRect r, NSFont* f, uint32_t c, int align)
{
    if (!s.length || r.size.width <= 0) return;
    NSMutableParagraphStyle* ps = [[NSMutableParagraphStyle alloc] init];
    ps.lineBreakMode = NSLineBreakByTruncatingTail;
    ps.alignment = align == kRight ? NSTextAlignmentRight : (align == kCenter ? NSTextAlignmentCenter : NSTextAlignmentLeft);
    CGFloat h = LineHeight(f);
    NSRect tr = NSMakeRect(r.origin.x, r.origin.y + floor((r.size.height - h) / 2), r.size.width, h);
    [s drawInRect:tr withAttributes:@{ NSFontAttributeName : f, NSForegroundColorAttributeName : Color(c), NSParagraphStyleAttributeName : ps }];
}

static void DrawPixelIcon(const char* const rows[], CGFloat x, CGFloat y, uint32_t c)
{
    [Color(c) setFill];
    for (int r = 0; r < kIconSize; r++)
        for (int col = 0; col < kIconSize; col++)
            if (rows[r][col] == '#') NSRectFill(NSMakeRect(x + col, y + r, 1, 1));
}

// Dark track with the coloured fill.
static void DrawLevel(NSRect r, double frac, uint32_t rgb, CGFloat scale)
{
    FillSolid(r, kCellTrack);
    if (!(frac > 0)) frac = 0;
    if (frac > 1) frac = 1;
    CGFloat w = round(frac * r.size.width * scale) / scale; // whole pixels
    if (w > 0) FillSolid(NSMakeRect(r.origin.x, r.origin.y, w, r.size.height), FillColor(rgb));
}

// Inside of a bar (no frame): the level, label left, value right.
static void DrawBar(NSRect r, double frac, uint32_t rgb, NSString* label, NSString* value, CGFloat textPad, CGFloat scale)
{
    DrawLevel(r, frac, rgb, scale);
    NSRect t = NSInsetRect(r, textPad, 0);
    CGFloat vw = value.length ? TextWidth(value, g_font) + textPad : 0;
    DrawString(value, t, g_font, kCellText, kRight);
    t.size.width -= vw;
    DrawString(label, t, g_font, kCellText, kLeft);
}

// One bar in a 1 pt frame.
static void DrawCell(NSRect r, double frac, uint32_t rgb, NSString* label, NSString* value, CGFloat textPad, CGFloat scale)
{
    FillSolid(r, kCellFrame);
    DrawBar(NSInsetRect(r, 1, 1), frac, rgb, label, value, textPad, scale);
}

// Title bar: "PerfTray" on the left, [Compact] | [On top] | [Pin] on the right, then a 1 pt
// line. Also sets g_titleH and the toggle rectangles for hit-testing.
static void TitleBar(bool draw, CGFloat W, CGFloat pad, CGFloat gap, CGFloat rowH)
{
    const CGFloat iconGap = 4, btnPad = 5, sepPad = 2;
    g_titleH = rowH + 2 * gap;

    struct Toggle { NSRect* rc; NSString* text; const char* const* icon; bool on; int id; };
    const Toggle toggles[] = { // right to left
        { &g_rcPin, @"Pin", g_pinned ? kIconPinned : kIconPin, g_pinned, kHoverPin },
        { &g_rcOnTop, @"On top", kIconOnTop, g_onTop, kHoverOnTop },
        { &g_rcCompact, @"Compact", kIconCompact, g_compact, kHoverCompact },
    };
    const int n = 3;
    const CGFloat sepW = TextWidth(@"|", g_font), top = gap, h = g_titleH - 2 * gap;
    CGFloat right = W - pad + btnPad; // the text lines up with the bars; the hover box may overhang
    CGFloat sepLeft[n] = {};
    for (int i = 0; i < n; i++)
    {
        // Measured in bold, so a toggle keeps its size when it switches on.
        CGFloat bw = 2 * btnPad + kIconSize + iconGap + TextWidth(toggles[i].text, g_fontBold);
        *toggles[i].rc = NSMakeRect(right - bw, top, bw, h);
        sepLeft[i] = NSMinX(*toggles[i].rc) - sepPad - sepW;
        right = sepLeft[i] - sepPad;
    }
    if (!draw) return;

    DrawString(@"PerfTray", NSMakeRect(pad, 0, NSMinX(*toggles[n - 1].rc) - pad, g_titleH), g_font, kTitleText, kLeft);
    for (int i = 0; i < n; i++)
    {
        const Toggle& tg = toggles[i];
        NSRect r = *tg.rc;
        if (i < n - 1) DrawString(@"|", NSMakeRect(sepLeft[i], 0, sepW, g_titleH), g_font, kSeparator, kCenter);
        if (g_hover == tg.id) FillSolid(r, kToggleHover);
        uint32_t c = tg.on ? kToggleOn : kToggleOff;
        CGFloat ix = r.origin.x + btnPad, iy = r.origin.y + floor((r.size.height - kIconSize) / 2);
        DrawPixelIcon(tg.icon, ix, iy, c);
        CGFloat tx = ix + kIconSize + iconGap;
        DrawString(tg.text, NSMakeRect(tx, r.origin.y, NSMaxX(r) - tx, r.size.height), tg.on ? g_fontBold : g_font, c, kLeft);
    }

    FillSolid(NSMakeRect(0, g_titleH - 1, W, 1), kCellFrame);
}

// Compact: the three toggles as icons in a box over the top-right corner (inside the 1 pt
// border), while g_overlay.
static void Overlay(bool draw, CGFloat W)
{
    const CGFloat btnPad = 4, bw = kIconSize + 2 * btnPad, right = W - 1, top = 1;
    g_rcPin = NSMakeRect(right - bw, top, bw, bw);
    g_rcOnTop = NSMakeRect(right - 2 * bw, top, bw, bw);
    g_rcCompact = NSMakeRect(right - 3 * bw, top, bw, bw);
    if (!draw || !g_overlay) return;

    FillSolid(NSMakeRect(NSMinX(g_rcCompact) - 1, top, 3 * bw + 1, bw + 1), kCellFrame); // 1 pt line left and below
    FillSolid(NSMakeRect(NSMinX(g_rcCompact), top, 3 * bw, bw), kPanelBg);
    auto icon = [&](NSRect r, int id, bool on, const char* const* rows) {
        if (g_hover == id) FillSolid(r, kToggleHover);
        DrawPixelIcon(rows, r.origin.x + btnPad, r.origin.y + btnPad, on ? kToggleOn : kToggleOff);
    };
    icon(g_rcCompact, kHoverCompact, g_compact, kIconCompact);
    icon(g_rcOnTop, kHoverOnTop, g_onTop, kIconOnTop);
    icon(g_rcPin, kHoverPin, g_pinned, g_pinned ? kIconPinned : kIconPin);
}

// Compact body: the same rows as bars only, 4 pt tall and 1 pt apart, 3 pt between groups, no
// frames, half the width.
static CGFloat CompactLayout(bool draw, CGFloat scale, CGFloat* width)
{
    const CGFloat barH = 4, gap = 1, groupGap = 3, pad = 1 + groupGap, W = 160, inner = W - 2 * pad;
    *width = W;
    g_titleH = 0;

    double f[kBars];
    Fractions(g_last, g_settings, f);
    CGFloat y = pad;
    auto row = [&](int cols, int col, double frac, uint32_t rgb) {
        if (!draw) return;
        CGFloat cw = floor((inner - (cols - 1) * gap) / cols);
        NSRect r = NSMakeRect(pad + col * (cw + gap), y, cw, barH);
        if (col == cols - 1) r.size.width = pad + inner - r.origin.x;
        DrawLevel(r, frac, rgb, scale);
    };

    row(1, 0, f[0], kBarColors[0]); // CPU
    y += barH + gap;
    std::vector<int> order = CpuOrder(g_coreLoad.size());
    int n = (int)order.size();
    for (int d = 0; d < n; d++)
    {
        row(4, d % 4, g_coreLoad[(size_t)order[(size_t)d]] / 100, kThreadColor);
        if (d % 4 == 3 || d == n - 1) y += barH + gap;
    }
    y += groupGap - gap;
    for (int i = 1; i <= 3; i++) // RAM, GPU, VRAM
    {
        row(1, 0, f[i], kBarColors[i]);
        y += barH + (i < 3 ? gap : groupGap);
    }
    row(2, 0, f[4], kBarColors[4]); // Disk R | W
    row(2, 1, f[5], kBarColors[5]);
    y += barH + gap;
    row(2, 0, f[6], kBarColors[6]); // Net up | down
    row(2, 1, f[7], kBarColors[7]);
    y += barH + pad;

    Overlay(draw, W); // last: it covers the bars
    return y;
}

// Lays out (and, with draw, paints) the flyout into the current (flipped) context.
// Returns the height; *width gets the width. Points.
static CGFloat FlyoutLayout(bool draw, CGFloat scale, CGFloat* width)
{
    if (g_compact) return CompactLayout(draw, scale, width);
    const CGFloat pad = 8, gap = 4, groupGap = 10, textPad = 5, W = 320, inner = W - 2 * pad;
    const CGFloat rowH = LineHeight(g_font) + 6;
    *width = W;

    TitleBar(draw, W, pad, gap, rowH);

    const Sample& s = g_last;
    double f[kBars];
    Fractions(s, g_settings, f);
    const double GiB = 1024.0 * 1024 * 1024;
    NSString *label = @"", *value = @"";
    CGFloat y = g_titleH + pad;

    auto row = [&](int cols, int col, double frac, uint32_t rgb) {
        if (!draw) return;
        CGFloat cw = floor((inner - (cols - 1) * gap) / cols);
        NSRect r = NSMakeRect(pad + col * (cw + gap), y, cw, rowH);
        if (col == cols - 1) r.size.width = pad + inner - r.origin.x; // absorb rounding in the last column
        DrawCell(r, frac, rgb, label, value, textPad, scale);
    };

    // CPU total ("CPU  8C 16T", or "CPU  6P+4E 10T" on Apple silicon)
    if (g_hybrid) label = [NSString stringWithFormat:@"CPU   %dP+%dE  %dT", g_pCores, g_eCores, g_threads];
    else if (g_physCores) label = [NSString stringWithFormat:@"CPU   %dC  %dT", g_physCores, g_threads];
    else label = @"CPU";
    value = [NSString stringWithFormat:@"%.0f%%", s.cpu];
    row(1, 0, f[0], kBarColors[0]);
    y += rowH + gap;

    // Threads, 4 per row: just the name ("C0 T1", "P0", "E0"); the bar length shows the load.
    value = @"";
    std::vector<int> order = CpuOrder(g_coreLoad.size());
    int n = (int)order.size();
    for (int d = 0; d < n; d++)
    {
        int i = order[(size_t)d];
        label = ThreadName(i);
        row(4, d % 4, g_coreLoad[(size_t)i] / 100, kThreadColor);
        if (d % 4 == 3 || d == n - 1) y += rowH + gap;
    }
    y += groupGap - gap;

    // RAM, GPU, VRAM
    label = @"RAM";
    value = [NSString stringWithFormat:@"%.1f / %.1f GB   %.0f%%", s.ramUsed / GiB, s.ramTotal / GiB, s.ram];
    row(1, 0, f[1], kBarColors[1]);
    y += rowH + gap;
    label = @"GPU";
    value = [NSString stringWithFormat:@"%.0f%%", s.gpu];
    row(1, 0, f[2], kBarColors[2]);
    y += rowH + gap;
    label = @"VRAM";
    if (s.vramTotal)
        value = [NSString stringWithFormat:@"%.1f / %.0f GB   %.0f%%", s.vramUsed / GiB, s.vramTotal / GiB, s.VramPercent()];
    else
        value = @"n/a";
    row(1, 0, f[3], kBarColors[3]);
    y += rowH + groupGap;

    // Disk read | write, Net up | down
    label = @"Disk R";
    value = @(Rate(s.diskRead).c_str());
    row(2, 0, f[4], kBarColors[4]);
    label = @"Disk W";
    value = @(Rate(s.diskWrite).c_str());
    row(2, 1, f[5], kBarColors[5]);
    y += rowH + gap;
    label = @"Net ↑";
    value = @(Rate(s.netUp).c_str());
    row(2, 0, f[6], kBarColors[6]);
    label = @"Net ↓";
    value = @(Rate(s.netDown).c_str());
    row(2, 1, f[7], kBarColors[7]);
    y += rowH + pad;

    return y;
}

static void PaintFlyout(NSSize size, CGFloat scale)
{
    NSRect all = NSMakeRect(0, 0, size.width, size.height);
    FillSolid(all, kPanelBg);
    CGFloat w;
    FlyoutLayout(true, scale, &w);
    [Color(kBorder) setFill];
    NSFrameRectWithWidth(all, 1);
}

// ---- views ----

@interface FlyoutView : NSView
@end

@implementation FlyoutView
- (BOOL)isFlipped { return YES; }
- (BOOL)acceptsFirstResponder { return YES; }
- (BOOL)acceptsFirstMouse:(NSEvent*)e { return YES; } // a pinned flyout's toggles work with one click
- (void)drawRect:(NSRect)dirty
{
    CGFloat scale = self.window.backingScaleFactor;
    PaintFlyout(self.bounds.size, scale > 0 ? scale : 2);
}
- (void)updateTrackingAreas
{
    [super updateTrackingAreas];
    for (NSTrackingArea* a in [self.trackingAreas copy]) [self removeTrackingArea:a];
    [self addTrackingArea:[[NSTrackingArea alloc] initWithRect:NSZeroRect
                                                       options:NSTrackingMouseMoved | NSTrackingMouseEnteredAndExited |
                                                               NSTrackingActiveAlways | NSTrackingInVisibleRect
                                                         owner:self
                                                      userInfo:nil]];
}
- (void)mouseMoved:(NSEvent*)e
{
    MouseOver(true);
    SetHover(HoverAt([self convertPoint:e.locationInWindow fromView:nil]));
}
- (void)mouseEntered:(NSEvent*)e { MouseOver(true); }
- (void)mouseExited:(NSEvent*)e
{
    SetHover(kHoverNone);
    MouseOver(false);
}
- (void)mouseDown:(NSEvent*)e
{
    NSPoint p = [self convertPoint:e.locationInWindow fromView:nil];
    int hit = HoverAt(p);
    if (hit == kHoverPin) TogglePin();
    else if (hit == kHoverOnTop) ToggleOnTop();
    else if (hit == kHoverCompact) ToggleCompact();
    else if (g_pinned) [self.window performWindowDragWithEvent:e]; // pinned: drag it from anywhere but the toggles
}
- (void)keyDown:(NSEvent*)e
{
    if (e.keyCode == 53) HideFlyout(); // Esc
    else [super keyDown:e];
}
@end

@interface FlyoutPanel : NSPanel
@end

@implementation FlyoutPanel
- (BOOL)canBecomeKeyWindow { return YES; }
- (void)cancelOperation:(id)sender { HideFlyout(); }
@end

// ---- remembered state (user defaults) ----

static void LoadFlyoutState()
{
    NSUserDefaults* d = Defaults();
    g_pinned = [d boolForKey:@"FlyoutPinned"];
    g_onTop = [d boolForKey:@"FlyoutOnTop"];
    g_compact = [d boolForKey:@"FlyoutCompact"];
    g_flyoutWasOpen = [d boolForKey:@"FlyoutOpen"];
    if ([d objectForKey:@"FlyoutX"] && [d objectForKey:@"FlyoutY"])
    {
        g_flyoutX = [d integerForKey:@"FlyoutX"];
        g_flyoutTop = [d integerForKey:@"FlyoutY"]; // the top edge (screen y grows upward)
        g_hasFlyoutPos = true;
    }
}

static void SaveFlyoutState()
{
    if (g_noSave) return;
    NSUserDefaults* d = Defaults();
    [d setBool:g_pinned forKey:@"FlyoutPinned"];
    [d setBool:g_onTop forKey:@"FlyoutOnTop"];
    [d setBool:g_compact forKey:@"FlyoutCompact"];
    [d setBool:(g_pinned && g_panel.visible) forKey:@"FlyoutOpen"];
}

static void SaveFlyoutPos()
{
    NSRect r = g_panel.frame;
    g_flyoutX = r.origin.x;
    g_flyoutTop = NSMaxY(r);
    g_hasFlyoutPos = true;
    if (g_noSave) return;
    [Defaults() setInteger:lround(g_flyoutX) forKey:@"FlyoutX"];
    [Defaults() setInteger:lround(g_flyoutTop) forKey:@"FlyoutY"];
}

// ---- showing, hiding, toggles ----

static NSStatusItem* g_item;

// Unpinned it floats above everything while open; pinned it follows "On top".
static NSWindowLevel FlyoutLevel()
{
    if (!g_pinned) return NSPopUpMenuWindowLevel;
    return g_onTop ? NSFloatingWindowLevel : NSNormalWindowLevel;
}

static double Now() { return [NSProcessInfo processInfo].systemUptime; }

static void HideFlyout()
{
    if (!g_panel.visible) return;
    [g_panel orderOut:nil];
    g_flyoutHiddenAt = Now();
    g_hover = kHoverNone;
    g_overlay = false;
    [g_overlayTimer invalidate];
    g_overlayTimer = nil;
    SaveFlyoutState();
}

static NSScreen* ScreenAt(NSPoint p)
{
    for (NSScreen* s in [NSScreen screens])
        if (NSPointInRect(p, s.frame)) return s;
    return [NSScreen mainScreen];
}

// activate: bring PerfTray forward and take the keyboard (a click on the icon). At start-up a
// pinned flyout comes back without taking the focus.
static void ShowFlyout(bool activate)
{
    CGFloat w = 0, h = FlyoutLayout(false, 2, &w);
    CGFloat x, top;
    NSRect wa;
    CGFloat margin = 8;

    if (g_pinned && g_hasFlyoutPos)
    {
        // Where it was left, kept on a screen that still exists.
        x = g_flyoutX;
        top = g_flyoutTop;
        wa = ScreenAt(NSMakePoint(x + 1, top - 1)).visibleFrame;
        margin = 0;
    }
    else
    {
        // Centred under the menu bar icon.
        NSWindow* iw = g_item.button.window;
        NSRect ir = iw ? iw.frame : NSZeroRect;
        NSScreen* sc = iw.screen ?: [NSScreen mainScreen];
        wa = sc.visibleFrame; // the screen minus the menu bar and the Dock
        if (NSIsEmptyRect(ir)) ir = NSMakeRect(NSMaxX(wa) - 40, NSMaxY(wa), 1, 1);
        x = NSMidX(ir) - w / 2;
        top = NSMinY(ir) - 4;
    }
    if (x > NSMaxX(wa) - w - margin) x = NSMaxX(wa) - w - margin;
    if (x < NSMinX(wa) + margin) x = NSMinX(wa) + margin;
    if (top > NSMaxY(wa)) top = NSMaxY(wa);
    if (top - h < NSMinY(wa) + margin) top = NSMinY(wa) + margin + h;

    [g_panel setFrame:NSMakeRect(round(x), round(top - h), w, h) display:NO];
    g_panel.level = FlyoutLevel();
    g_view.needsDisplay = YES;
    if (activate)
    {
        [NSApp activateIgnoringOtherApps:YES]; // so clicking anywhere else deactivates (and closes) it
        [g_panel makeKeyAndOrderFront:nil];
        [g_panel makeFirstResponder:g_view];
    }
    else
        [g_panel orderFrontRegardless];
    SaveFlyoutState();
}

static void ToggleFlyout()
{
    if (g_panel.visible)
    {
        HideFlyout();
        return;
    }
    // A click on the icon while an unpinned flyout is open may first deactivate (close) it;
    // that same click must not open it again.
    if (Now() - g_flyoutHiddenAt < 0.4) return;
    ShowFlyout(true);
}

static void TogglePin()
{
    g_pinned = !g_pinned;
    if (g_pinned) SaveFlyoutPos(); // reopen where it is now, until it is dragged elsewhere
    g_panel.level = FlyoutLevel();
    SaveFlyoutState();
    g_view.needsDisplay = YES;
}

static void ToggleOnTop()
{
    g_onTop = !g_onTop;
    g_panel.level = FlyoutLevel();
    SaveFlyoutState();
    g_view.needsDisplay = YES;
}

// Switching size keeps the top-left corner where it is, unless the panel would then stick out
// of the screen.
static void ToggleCompact()
{
    g_compact = !g_compact;
    g_overlay = g_compact; // the mouse is over the flyout
    g_hover = kHoverNone;
    NSRect fr = g_panel.frame;
    CGFloat w = 0, h = FlyoutLayout(false, 2, &w);
    CGFloat x = fr.origin.x, top = NSMaxY(fr);
    NSRect wa = (g_panel.screen ?: [NSScreen mainScreen]).visibleFrame;
    if (x > NSMaxX(wa) - w) x = NSMaxX(wa) - w;
    if (x < NSMinX(wa)) x = NSMinX(wa);
    if (top - h < NSMinY(wa)) top = NSMinY(wa) + h;
    if (top > NSMaxY(wa)) top = NSMaxY(wa);
    [g_panel setFrame:NSMakeRect(x, top - h, w, h) display:NO];
    if (g_pinned) SaveFlyoutPos();
    SaveFlyoutState();
    g_view.needsDisplay = YES;
}

// Compact: the toggles show while the mouse is over the flyout and go 1 s after it leaves.
static void MouseOver(bool inside)
{
    [g_overlayTimer invalidate];
    g_overlayTimer = nil;
    if (!g_compact) return;
    if (inside)
    {
        if (!g_overlay)
        {
            g_overlay = true;
            g_view.needsDisplay = YES;
        }
        return;
    }
    if (!g_overlay) return;
    g_overlayTimer = [NSTimer scheduledTimerWithTimeInterval:1.0 repeats:NO block:^(NSTimer* t) {
        (void)t;
        g_overlayTimer = nil;
        g_overlay = false;
        g_view.needsDisplay = YES;
    }];
}

static int HoverAt(NSPoint p)
{
    if (g_compact && !g_overlay) return kHoverNone;
    if (NSPointInRect(p, g_rcPin)) return kHoverPin;
    if (NSPointInRect(p, g_rcOnTop)) return kHoverOnTop;
    if (NSPointInRect(p, g_rcCompact)) return kHoverCompact;
    return kHoverNone;
}

static void SetHover(int h)
{
    if (h == g_hover) return;
    g_hover = h;
    g_view.needsDisplay = YES;
}

// ===================================================================== settings window
// Same fields as the Windows dialog. No Cancel: OK, the close button and Esc all save.

@interface FlippedView : NSView
@end
@implementation FlippedView
- (BOOL)isFlipped { return YES; }
@end

@interface SettingsWindow : NSWindow
@end
@implementation SettingsWindow
- (BOOL)performKeyEquivalent:(NSEvent*)e
{
    if (e.type == NSEventTypeKeyDown && e.keyCode == 53) // Esc, also while typing in a field
    {
        [self performClose:nil];
        return YES;
    }
    return [super performKeyEquivalent:e];
}
- (void)cancelOperation:(id)sender { [self performClose:nil]; }
@end

@interface SettingsDelegate : NSObject <NSWindowDelegate>
- (void)ok:(id)sender;
- (void)checkForUpdates:(id)sender;
- (void)about:(id)sender;
- (void)removeSettings:(id)sender;
@end

static SettingsWindow* g_settingsWin;
static SettingsDelegate* g_settingsDelegate;
static NSTextField *g_fInterval, *g_fNetDown, *g_fNetUp, *g_fDisk;
static NSButton *g_cbAutoStart, *g_btnUpdate;
static bool g_autoStartWhenOpened; // login items are only touched if the box was changed

// ---- update check ----
// Only when "Check for Updates" is clicked: one HTTPS request for the latest GitHub release.
// A newer version is not downloaded: the button turns into "Download", which opens the release
// page in the browser.

static NSString* const kReleasesUrl = @"https://github.com/zhouyi311/performance-monitor/releases/latest";
static NSString* const kLatestApi = @"https://api.github.com/repos/zhouyi311/performance-monitor/releases/latest";
static NSString* const kWebsiteUrl = @"https://ez2run.com";
static NSString* const kGitHubUrl = @"https://github.com/zhouyi311/performance-monitor";
static bool g_updateAvailable, g_checking;

static NSString* AppVersion()
{
    NSString* v = [NSBundle mainBundle].infoDictionary[@"CFBundleShortVersionString"];
    return v ?: @"?";
}

// "v1.12.3" -> 1, 12, 3 packed into one number that compares like the version.
static long PackVersion(NSString* s)
{
    int v[3] = {};
    const char* p = s.UTF8String;
    while (*p && (*p < '0' || *p > '9')) p++;
    sscanf(p, "%d.%d.%d", &v[0], &v[1], &v[2]);
    return (long)(v[0] & 0x3FF) << 20 | (long)(v[1] & 0x3FF) << 10 | (v[2] & 0x3FF);
}

// Calls done on the main thread with the latest release's tag ("v1.3.0"), or nil on failure.
static void FetchLatest(void (^done)(NSString* tag))
{
    NSMutableURLRequest* req = [NSMutableURLRequest requestWithURL:[NSURL URLWithString:kLatestApi]
                                                       cachePolicy:NSURLRequestReloadIgnoringLocalCacheData
                                                   timeoutInterval:10];
    [req setValue:@"application/vnd.github+json" forHTTPHeaderField:@"Accept"];
    [[[NSURLSession sharedSession] dataTaskWithRequest:req
                                     completionHandler:^(NSData* data, NSURLResponse* resp, NSError* err) {
                                         NSString* tag = nil;
                                         if (!err && [resp isKindOfClass:[NSHTTPURLResponse class]] &&
                                             ((NSHTTPURLResponse*)resp).statusCode == 200 && data)
                                         {
                                             id j = [NSJSONSerialization JSONObjectWithData:data options:0 error:nil];
                                             id t = [j isKindOfClass:[NSDictionary class]] ? j[@"tag_name"] : nil;
                                             if ([t isKindOfClass:[NSString class]]) tag = t;
                                         }
                                         dispatch_async(dispatch_get_main_queue(), ^{ done(tag); });
                                     }] resume];
}

// The result shows on the button itself: "Download 1.5.0" (opens the release page), "Up to Date",
// or "Check Failed" (a click tries again).
static void ShowUpdateResult(NSString* tag)
{
    g_checking = false;
    if (!g_settingsWin) return; // closed meanwhile
    g_btnUpdate.enabled = YES;
    if (!tag)
        g_btnUpdate.title = @"Check Failed";
    else if (PackVersion(tag) > PackVersion(AppVersion()))
    {
        NSString* v = [tag hasPrefix:@"v"] ? [tag substringFromIndex:1] : tag;
        g_btnUpdate.title = [NSString stringWithFormat:@"Download %@", v];
        g_updateAvailable = true;
    }
    else
        g_btnUpdate.title = @"Up to Date";
}

// About: the standard panel (icon, name, version) with one sentence and the links.
static void ShowAbout()
{
    NSMutableParagraphStyle* ps = [[NSMutableParagraphStyle alloc] init];
    ps.alignment = NSTextAlignmentCenter;
    NSDictionary* base = @{
        NSFontAttributeName : [NSFont systemFontOfSize:11],
        NSForegroundColorAttributeName : [NSColor labelColor],
        NSParagraphStyleAttributeName : ps
    };
    NSMutableAttributedString* t = [[NSMutableAttributedString alloc]
        initWithString:@"CPU, memory, GPU, disk and network load as small bars in the menu bar.\n\n"
            attributes:base];
    auto link = [&](NSString* text, NSString* url) {
        NSMutableDictionary* a = [base mutableCopy];
        a[NSLinkAttributeName] = [NSURL URLWithString:url];
        [t appendAttributedString:[[NSAttributedString alloc] initWithString:text attributes:a]];
    };
    link(@"ez2run.com", kWebsiteUrl);
    [t appendAttributedString:[[NSAttributedString alloc] initWithString:@"     " attributes:base]];
    link(@"GitHub", kGitHubUrl);
    [NSApp activateIgnoringOtherApps:YES];
    [NSApp orderFrontStandardAboutPanelWithOptions:@{
        NSAboutPanelOptionCredits : t,
        NSAboutPanelOptionApplicationIcon : [[NSWorkspace sharedWorkspace] iconForFile:[NSBundle mainBundle].bundlePath],
        NSAboutPanelOptionVersion : @"" // no "(build)" after the version
    }];
}

static void OpenUrl(NSString* url) { [[NSWorkspace sharedWorkspace] openURL:[NSURL URLWithString:url]]; }

@implementation SettingsDelegate
- (void)ok:(id)sender { [g_settingsWin performClose:nil]; }
- (void)checkForUpdates:(id)sender
{
    if (g_updateAvailable)
    {
        OpenUrl(kReleasesUrl);
        return;
    }
    if (g_checking) return;
    g_checking = true;
    g_btnUpdate.title = @"Checking…";
    g_btnUpdate.enabled = NO;
    FetchLatest(^(NSString* tag) { ShowUpdateResult(tag); });
}
- (void)about:(id)sender { ShowAbout(); }
// Removes the saved settings (the plist in ~/Library/Preferences) and the login item, then quits.
- (void)removeSettings:(id)sender
{
    NSAlert* a = [[NSAlert alloc] init];
    a.messageText = @"Remove PerfTray's settings and its login item, then quit?";
    a.informativeText = @"PerfTray starts with the default settings next time. To remove it completely, move "
                        @"PerfTray to the Trash afterwards.";
    [a addButtonWithTitle:@"Remove and Quit"];
    [a addButtonWithTitle:@"Cancel"];
    if ([a runModal] != NSAlertFirstButtonReturn) return;
    g_noSave = true;
    NSString* bid = [NSBundle mainBundle].bundleIdentifier;
    if (bid) [Defaults() removePersistentDomainForName:bid];
    SetAutoStart(false);
    [NSApp terminate:nil];
}
- (BOOL)windowShouldClose:(NSWindow*)w { return TrySaveSettings(); }
- (void)windowWillClose:(NSNotification*)n
{
    g_settingsWin = nil;
    g_fInterval = g_fNetDown = g_fNetUp = g_fDisk = nil;
    g_cbAutoStart = g_btnUpdate = nil;
}
@end

static void Warn(NSString* text)
{
    NSAlert* a = [[NSAlert alloc] init];
    a.alertStyle = NSAlertStyleWarning;
    a.messageText = @"PerfTray";
    a.informativeText = text;
    [NSApp activateIgnoringOtherApps:YES];
    [a runModal];
}

static bool ParseNumber(NSTextField* f, double* out)
{
    NSString* s = [f.stringValue stringByTrimmingCharactersInSet:[NSCharacterSet whitespaceCharacterSet]];
    NSScanner* sc = [NSScanner scannerWithString:s];
    double v = 0;
    if (![sc scanDouble:&v] || !sc.atEnd || !(v > 0) || v > 1e6) return false;
    *out = v;
    return true;
}

static void StartTimer();

static bool TrySaveSettings()
{
    if (!g_settingsWin) return true;
    Settings s;
    if (!ParseNumber(g_fInterval, &s.interval) || s.interval < kMinInterval || s.interval > kMaxInterval)
    {
        Warn(@"Update every: enter a number of seconds from 0.5 to 10.");
        return false;
    }
    if (!ParseNumber(g_fNetDown, &s.netDown) || !ParseNumber(g_fNetUp, &s.netUp) || !ParseNumber(g_fDisk, &s.disk))
    {
        Warn(@"Please enter numbers greater than 0.");
        return false;
    }
    g_settings = s;
    SaveSettings(s);
    StartTimer();

    bool autoStart = g_cbAutoStart.state == NSControlStateValueOn;
    if (autoStart != g_autoStartWhenOpened)
    {
        NSString* problem = SetAutoStart(autoStart);
        if (problem) Warn(problem);
    }
    return true;
}

static NSTextField* AddLabel(NSView* v, NSString* s, CGFloat x, CGFloat y, CGFloat w)
{
    NSTextField* l = [NSTextField labelWithString:s];
    l.frame = NSMakeRect(x, y + 3, w, 17);
    [v addSubview:l];
    return l;
}

static NSTextField* AddField(NSView* v, CGFloat x, CGFloat y, double value)
{
    NSTextField* f = [NSTextField textFieldWithString:[NSString stringWithFormat:@"%g", value]];
    f.frame = NSMakeRect(x, y, 70, 22);
    f.alignment = NSTextAlignmentRight;
    [v addSubview:f];
    return f;
}

static NSButton* AddButton(NSView* v, NSString* title, SEL action, CGFloat x, CGFloat y, CGFloat minW)
{
    NSButton* b = [NSButton buttonWithTitle:title target:g_settingsDelegate action:action];
    [b sizeToFit];
    CGFloat w = b.frame.size.width < minW ? minW : b.frame.size.width;
    b.frame = NSMakeRect(x, y, w, 28);
    [v addSubview:b];
    return b;
}

static void BuildSettingsWindow(bool firstRun)
{
    {
        const CGFloat W = 380, H = 292, fx = 150, ux = 228;
        g_settingsWin = [[SettingsWindow alloc] initWithContentRect:NSMakeRect(0, 0, W, H)
                                                          styleMask:NSWindowStyleMaskTitled | NSWindowStyleMaskClosable
                                                            backing:NSBackingStoreBuffered
                                                              defer:NO];
        g_settingsWin.title = [NSString stringWithFormat:@"PerfTray %@", AppVersion()];
        g_settingsWin.releasedWhenClosed = NO;
        if (!g_settingsDelegate) g_settingsDelegate = [[SettingsDelegate alloc] init];
        g_settingsWin.delegate = g_settingsDelegate;

        NSView* v = [[FlippedView alloc] initWithFrame:NSMakeRect(0, 0, W, H)];
        g_settingsWin.contentView = v;

        AddLabel(v, @"Update every:", 16, 16, 120);
        g_fInterval = AddField(v, fx, 16, g_settings.interval);
        AddLabel(v, @"seconds", ux, 16, 70);

        AddLabel(v, @"Full scale (100 Mbps = 12.5 MB/s):", 16, 50, W - 32);
        AddLabel(v, @"Network down:", 28, 76, 120);
        g_fNetDown = AddField(v, fx, 76, g_settings.netDown);
        AddLabel(v, @"MB/s", ux, 76, 60);
        AddLabel(v, @"Network up:", 28, 104, 120);
        g_fNetUp = AddField(v, fx, 104, g_settings.netUp);
        AddLabel(v, @"MB/s", ux, 104, 60);
        AddLabel(v, @"Disk read/write:", 28, 132, 120);
        g_fDisk = AddField(v, fx, 132, g_settings.disk);
        AddLabel(v, @"MB/s", ux, 132, 60);

        g_autoStartWhenOpened = IsAutoStart();
        g_cbAutoStart = [NSButton checkboxWithTitle:@"Start at login" target:nil action:nil];
        g_cbAutoStart.frame = NSMakeRect(16, 168, 200, 20);
        g_cbAutoStart.state = (firstRun || g_autoStartWhenOpened) ? NSControlStateValueOn : NSControlStateValueOff;
        [v addSubview:g_cbAutoStart];

        g_updateAvailable = g_checking = false;
        g_btnUpdate = AddButton(v, @"Check for Updates", @selector(checkForUpdates:), 16, 200, 150);
        AddButton(v, @"Remove Settings…", @selector(removeSettings:), NSMaxX(g_btnUpdate.frame) + 8, 200, 150);

        const CGFloat by = H - 16 - 28;
        AddButton(v, @"About", @selector(about:), 16, by, 80);
        NSButton* ok = AddButton(v, @"OK", @selector(ok:), W - 16 - 80, by, 80);
        ok.keyEquivalent = @"\r";

        [g_settingsWin center];
        [g_settingsWin makeFirstResponder:g_fInterval];
    }
}

// Closing the window always saves the settings, so the first-run window only ever appears once.
static void ShowSettings(bool firstRun)
{
    if (!g_settingsWin) BuildSettingsWindow(firstRun);
    [NSApp activateIgnoringOtherApps:YES];
    [g_settingsWin makeKeyAndOrderFront:nil];
}

// ===================================================================== menu bar item

static NSTimer* g_timer;

static void Tick()
{
    Sample s = {};
    SamplerRead(s);
    double f[kBars];
    Fractions(s, g_settings, f);
    g_item.button.image = MakeIcon(f);
    g_item.button.toolTip = FormatTooltip(s);
    g_last = s;
    if (g_panel.visible) g_view.needsDisplay = YES;
}

static void StartTimer()
{
    [g_timer invalidate];
    NSTimeInterval sec = IntervalSec(g_settings);
    g_timer = [NSTimer timerWithTimeInterval:sec repeats:YES block:^(NSTimer* t) { (void)t; Tick(); }];
    g_timer.tolerance = sec / 20; // lets macOS batch wake-ups
    [[NSRunLoop mainRunLoop] addTimer:g_timer forMode:NSRunLoopCommonModes]; // also while a menu is open
}

// No menu bar of its own (it is a menu bar extra), but text fields need the Edit shortcuts.
static void InstallEditMenu()
{
    NSMenu* bar = [[NSMenu alloc] init];
    NSMenuItem* editItem = [bar addItemWithTitle:@"Edit" action:nil keyEquivalent:@""];
    NSMenu* edit = [[NSMenu alloc] initWithTitle:@"Edit"];
    [edit addItemWithTitle:@"Undo" action:NSSelectorFromString(@"undo:") keyEquivalent:@"z"];
    [edit addItemWithTitle:@"Cut" action:@selector(cut:) keyEquivalent:@"x"];
    [edit addItemWithTitle:@"Copy" action:@selector(copy:) keyEquivalent:@"c"];
    [edit addItemWithTitle:@"Paste" action:@selector(paste:) keyEquivalent:@"v"];
    [edit addItemWithTitle:@"Select All" action:@selector(selectAll:) keyEquivalent:@"a"];
    editItem.submenu = edit;
    NSApp.mainMenu = bar;
}

@interface AppDelegate : NSObject <NSApplicationDelegate, NSWindowDelegate>
@end

static AppDelegate* g_delegate;

@implementation AppDelegate

- (void)applicationDidFinishLaunching:(NSNotification*)n
{
    // Only one PerfTray at a time.
    NSString* bid = [NSBundle mainBundle].bundleIdentifier;
    if (bid)
        for (NSRunningApplication* a in [NSRunningApplication runningApplicationsWithBundleIdentifier:bid])
            if (a.processIdentifier != getpid())
            {
                [NSApp terminate:nil];
                return;
            }

    LoadSettings(g_settings);
    ReadTopology();
    ReadCoreKinds();
    SamplerInit();
    CreateFonts();
    LoadFlyoutState();
    InstallEditMenu();

    int bar = (int)floor([NSStatusBar systemStatusBar].thickness);
    g_iconHeightPt = bar > 16 ? bar - 4 : 18; // 22 pt menu bar -> 18 pt bars

    g_item = [[NSStatusBar systemStatusBar] statusItemWithLength:NSVariableStatusItemLength];
    const double idle[kBars] = {};
    g_item.button.image = MakeIcon(idle);
    g_item.button.imagePosition = NSImageOnly;
    g_item.button.toolTip = @"PerfTray";
    g_item.button.target = self;
    g_item.button.action = @selector(iconClicked:);
    [g_item.button sendActionOn:NSEventMaskLeftMouseDown | NSEventMaskRightMouseDown];

    g_panel = [[FlyoutPanel alloc] initWithContentRect:NSMakeRect(0, 0, 320, 200)
                                             styleMask:NSWindowStyleMaskBorderless
                                               backing:NSBackingStoreBuffered
                                                 defer:YES];
    g_panel.hidesOnDeactivate = NO; // closing is handled here, and a pinned flyout stays
    g_panel.releasedWhenClosed = NO;
    g_panel.hasShadow = YES;
    g_panel.collectionBehavior = NSWindowCollectionBehaviorCanJoinAllSpaces | NSWindowCollectionBehaviorFullScreenAuxiliary |
                                 NSWindowCollectionBehaviorIgnoresCycle;
    g_view = [[FlyoutView alloc] initWithFrame:NSMakeRect(0, 0, 320, 200)];
    g_panel.contentView = g_view;
    g_panel.delegate = self;
    [[NSNotificationCenter defaultCenter] addObserver:self
                                             selector:@selector(appResigned:)
                                                 name:NSApplicationDidResignActiveNotification
                                               object:nil];

    StartTimer();

    // Start-up check: no saved settings yet -> open the settings.
    if (!SettingsSaved()) dispatch_async(dispatch_get_main_queue(), ^{ ShowSettings(true); });

    // A flyout that was pinned and open when PerfTray last quit comes back.
    if (g_pinned && g_flyoutWasOpen) ShowFlyout(false);
}

// Click = flyout, right-click or Control-click = menu. Hovering shows the tooltip.
- (void)iconClicked:(id)sender
{
    NSEvent* e = NSApp.currentEvent;
    if (e.type == NSEventTypeRightMouseDown || (e.modifierFlags & NSEventModifierFlagControl)) [self showMenu];
    else ToggleFlyout();
}

- (void)showMenu
{
    HideFlyout();
    NSMenu* m = [[NSMenu alloc] init];
    [m addItemWithTitle:@"Settings…" action:@selector(openSettings:) keyEquivalent:@""].target = self;
    [m addItem:[NSMenuItem separatorItem]];
    [m addItemWithTitle:@"Quit PerfTray" action:@selector(quit:) keyEquivalent:@""].target = self;
    g_item.menu = m; // shown under the icon like any menu bar extra's menu
    [g_item.button performClick:nil];
    g_item.menu = nil;
}

- (void)openSettings:(id)sender { ShowSettings(false); }

- (void)quit:(id)sender
{
    if (g_settingsWin && !TrySaveSettings()) return; // saves, like any close
    [NSApp terminate:nil];
}

- (void)windowDidResignKey:(NSNotification*)n
{
    if (n.object == g_panel && !g_pinned) HideFlyout();
}

- (void)windowDidMove:(NSNotification*)n
{
    if (n.object == g_panel && g_pinned && g_panel.visible) SaveFlyoutPos();
}

- (void)appResigned:(NSNotification*)n
{
    if (!g_pinned) HideFlyout();
}

@end

// ===================================================================== self-test
// Headless check: a few readings into selftest.txt, the icon as enlarged PNGs (one copy on a
// dark tile, one on a light tile), and the flyout as it would look.

static bool WritePng(NSString* path, const uint32_t* px, int w, int h)
{
    NSData* d = [RepFromPixels(px, w, h) representationUsingType:NSBitmapImageFileTypePNG properties:@{}];
    return [d writeToFile:path atomically:YES];
}

static bool WriteTiles(NSString* dir, NSString* name, const double f[kBars], int scale, int zoom)
{
    int barW = kBarWidthPt * scale, ih = g_iconHeightPt * scale, iw = barW * kBars;
    std::vector<uint32_t> src((size_t)iw * ih);
    Render(f, barW, ih, src.data());

    int pad = zoom * 2 * scale, tileW = iw * zoom + 2 * pad, W = 2 * tileW, H = ih * zoom + 2 * pad;
    std::vector<uint32_t> out((size_t)W * H);
    for (int y = 0; y < H; y++)
        for (int x = 0; x < W; x++)
        {
            int side = x / tileW;
            uint32_t bg = side ? 0xEEEEEE : 0x202020, c = bg;
            int lx = x - side * tileW - pad, ly = y - pad;
            if (lx >= 0 && lx < iw * zoom && ly >= 0 && ly < ih * zoom)
            {
                uint32_t p = src[(size_t)(ly / zoom) * iw + lx / zoom], a = p >> 24;
                c = 0;
                for (int sh = 0; sh <= 16; sh += 8)
                {
                    uint32_t s = (p >> sh) & 0xFF, b = (bg >> sh) & 0xFF;
                    c |= ((s * a + b * (255 - a) + 127) / 255) << sh;
                }
            }
            out[(size_t)y * W + x] = 0xFF000000u | c;
        }
    return WritePng([dir stringByAppendingPathComponent:name], out.data(), W, H);
}

static bool WriteFlyout(NSString* dir, NSString* name, CGFloat scale)
{
    CGFloat w = 0, h = FlyoutLayout(false, scale, &w);
    size_t pw = (size_t)(w * scale), ph = (size_t)(h * scale);
    CGColorSpaceRef cs = CGColorSpaceCreateWithName(kCGColorSpaceSRGB);
    CGContextRef ctx = CGBitmapContextCreate(nullptr, pw, ph, 8, 0, cs, (CGBitmapInfo)kCGImageAlphaPremultipliedLast);
    CGColorSpaceRelease(cs);
    if (!ctx) return false;
    CGContextTranslateCTM(ctx, 0, (CGFloat)ph); // flipped, in points
    CGContextScaleCTM(ctx, scale, -scale);

    [NSGraphicsContext saveGraphicsState];
    [NSGraphicsContext setCurrentContext:[NSGraphicsContext graphicsContextWithCGContext:ctx flipped:YES]];
    PaintFlyout(NSMakeSize(w, h), scale);
    [NSGraphicsContext restoreGraphicsState];

    CGImageRef img = CGBitmapContextCreateImage(ctx);
    CGContextRelease(ctx);
    if (!img) return false;
    NSBitmapImageRep* rep = [[NSBitmapImageRep alloc] initWithCGImage:img];
    CGImageRelease(img);
    NSData* d = [rep representationUsingType:NSBitmapImageFileTypePNG properties:@{}];
    return [d writeToFile:[dir stringByAppendingPathComponent:name] atomically:YES];
}

static int SelfTest(const char* dirArg)
{
    NSString* dir = @(dirArg);
    [[NSFileManager defaultManager] createDirectoryAtPath:dir withIntermediateDirectories:YES attributes:nil error:nil];
    [NSApplication sharedApplication];
    ReadTopology();
    ReadCoreKinds();
    SamplerInit();

    Settings st; // defaults
    NSMutableString* text = [NSMutableString string];
    Sample s = {};
    for (int i = 0; i < 3; i++)
    {
        [NSThread sleepForTimeInterval:1];
        SamplerRead(s);
        [text appendFormat:@"--- sample %d\n%@\n", i + 1, FormatTooltip(s)];
    }
    [text appendFormat:@"--- topology: %d cores (%d P, %d E), %d threads, %d per core\n", g_physCores, g_pCores, g_eCores,
                       g_threads, g_threadsPerCore];
    [text appendFormat:@"--- per-thread load (%zu):", g_coreLoad.size()];
    for (size_t i = 0; i < g_coreLoad.size(); i++) [text appendFormat:@" %@=%.0f%%", ThreadName((int)i), g_coreLoad[i]];
    [text appendFormat:@"\n--- GPUs: %zu, VRAM total %.2f GB, RAM total %.2f GB\n", g_gpus.size(), g_vramTotal / 1073741824.0,
                       g_ramTotal / 1073741824.0];
    [text appendFormat:@"--- menu bar icon: %d x %d pt\n", kBarWidthPt * kBars, g_iconHeightPt];
    [text writeToFile:[dir stringByAppendingPathComponent:@"selftest.txt"] atomically:YES encoding:NSUTF8StringEncoding error:nil];

    double live[kBars];
    Fractions(s, st, live);
    // CPU, RAM, GPU, VRAM, Disk R (1 zone step), Disk W (past max), Net up (2 zone steps), Net down (full)
    const double demo[kBars] = { 0.25, 0.60, 0.10, 0.35, 0.85, 1.3, 0.94, 1.0 };
    WriteTiles(dir, @"icon-live-2x.png", live, 2, 6);
    WriteTiles(dir, @"icon-demo-1x.png", demo, 1, 12);
    WriteTiles(dir, @"icon-demo-2x.png", demo, 2, 6);

    CreateFonts();
    g_last = s;
    WriteFlyout(dir, @"flyout.png", 2);
    g_pinned = g_onTop = true; // the title bar with both toggles on
    WriteFlyout(dir, @"flyout-pinned.png", 2);
    g_compact = true;
    WriteFlyout(dir, @"flyout-compact.png", 2);
    g_overlay = true; // the mouse over it
    g_hover = kHoverOnTop;
    WriteFlyout(dir, @"flyout-compact-hover.png", 2);
    g_compact = g_overlay = false;
    g_hover = kHoverNone;

    // The settings window, drawn without showing it.
    BuildSettingsWindow(false);
    NSView* sv = g_settingsWin.contentView.superview ?: g_settingsWin.contentView; // with the title bar
    NSBitmapImageRep* srep = [sv bitmapImageRepForCachingDisplayInRect:sv.bounds];
    [sv cacheDisplayInRect:sv.bounds toBitmapImageRep:srep];
    [[srep representationUsingType:NSBitmapImageFileTypePNG properties:@{}]
        writeToFile:[dir stringByAppendingPathComponent:@"settings.png"]
         atomically:YES];

    // The About panel.
    ShowAbout();
    for (NSWindow* w in NSApp.windows)
        if (w != g_settingsWin && w != g_panel && w.visible && w.contentView)
        {
            NSView* av = w.contentView.superview ?: w.contentView;
            NSBitmapImageRep* arep = [av bitmapImageRepForCachingDisplayInRect:av.bounds];
            [av cacheDisplayInRect:av.bounds toBitmapImageRep:arep];
            [[arep representationUsingType:NSBitmapImageFileTypePNG properties:@{}]
                writeToFile:[dir stringByAppendingPathComponent:@"about.png"]
                 atomically:YES];
            break;
        }

    // A made-up M1-like CPU: E-cores numbered first by the system, shown after the P-cores.
    g_hybrid = true;
    g_pCores = g_eCores = 4;
    g_physCores = g_threads = 8;
    g_threadsPerCore = 1;
    g_cpuKind = { 'E', 'E', 'E', 'E', 'P', 'P', 'P', 'P' };
    g_coreLoad = { 5, 10, 15, 20, 90, 70, 50, 30 };
    WriteFlyout(dir, @"flyout-hybrid.png", 2);

    // The update check, as the button runs it.
    __block bool done = false;
    __block NSString* latest = nil;
    FetchLatest(^(NSString* tag) {
        latest = tag;
        done = true;
    });
    for (int i = 0; i < 150 && !done; i++)
        [[NSRunLoop currentRunLoop] runMode:NSDefaultRunLoopMode beforeDate:[NSDate dateWithTimeIntervalSinceNow:0.1]];
    [text appendFormat:@"--- update check: latest %@, this %@, %@\n", latest ?: @"(failed)", AppVersion(),
                       !latest ? @"failed" : (PackVersion(latest) > PackVersion(AppVersion()) ? @"newer available" : @"up to date")];
    [text writeToFile:[dir stringByAppendingPathComponent:@"selftest.txt"] atomically:YES encoding:NSUTF8StringEncoding error:nil];
    printf("%s", text.UTF8String);
    return 0;
}

// ===================================================================== app icon
// --make-iconset <dir>: the letter P drawn with PerfTray's bars, as in tools/make-icon.ps1
// (the Windows .ico), at every size an .icns holds. build.sh turns it into AppIcon.icns.

static const int kRowLengths[16] = { 14, 15, 16, 16, 16, 16, 15, 14, 6, 6, 6, 6, 6, 6, 6, 6 };

static std::vector<uint32_t> RenderP(int n)
{
    std::vector<uint32_t> px((size_t)n * n, 0);
    int step = n / 16 > 0 ? n / 16 : 1, zoneStart = n - 3 * step;
    for (int y = 0; y < n; y++)
    {
        int m = y * 16 / n, bar = m / 2;
        int w = (int)lround(kRowLengths[m] / 16.0 * n);
        for (int x = 0; x < w; x++)
        {
            uint32_t c = x < zoneStart ? kBarColors[bar] : Blend(kBarColors[bar], kRed, ((x - zoneStart) / step + 1) / 3.0);
            px[(size_t)y * n + x] = 0xFF000000u | c;
        }
    }
    return px;
}

static int MakeIconset(const char* dirArg)
{
    NSString* dir = @(dirArg);
    [[NSFileManager defaultManager] createDirectoryAtPath:dir withIntermediateDirectories:YES attributes:nil error:nil];
    struct { int px; const char* name; } sizes[] = {
        { 16, "16x16" },     { 32, "16x16@2x" },   { 32, "32x32" },     { 64, "32x32@2x" },     { 128, "128x128" },
        { 256, "128x128@2x" }, { 256, "256x256" }, { 512, "256x256@2x" }, { 512, "512x512" }, { 1024, "512x512@2x" },
    };
    for (auto& s : sizes)
    {
        std::vector<uint32_t> px = RenderP(s.px);
        NSString* file = [NSString stringWithFormat:@"icon_%s.png", s.name];
        if (!WritePng([dir stringByAppendingPathComponent:file], px.data(), s.px, s.px)) return 1;
    }
    return 0;
}

// ===================================================================== entry

int main(int argc, const char* argv[])
{
    @autoreleasepool
    {
        if (argc >= 3 && !strcmp(argv[1], "--selftest")) return SelfTest(argv[2]);
        if (argc >= 3 && !strcmp(argv[1], "--make-iconset")) return MakeIconset(argv[2]);

        NSApplication* app = [NSApplication sharedApplication];
        app.activationPolicy = NSApplicationActivationPolicyAccessory; // menu bar only, no Dock icon
        g_delegate = [[AppDelegate alloc] init];
        app.delegate = g_delegate;
        [app run];
    }
    return 0;
}
