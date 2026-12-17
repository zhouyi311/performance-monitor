// PerfTray, C++ / Win32 version.
// Same icon, tooltip, menu and settings as the .NET version (frozen at 1.0.2), plus the click
// flyout with per-core CPU, the update-interval setting, and settings kept in PerfTray.ini
// (the .NET version's registry settings are moved there once).

#ifndef UNICODE
#define UNICODE
#endif
#ifndef _UNICODE
#define _UNICODE
#endif
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <shellapi.h>
#include <commctrl.h>
#include <shlobj.h>
#include <windowsx.h>
#include <pdh.h>
#include <pdhmsg.h>
#include <winhttp.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>
#include <math.h>
#include <algorithm>
#include "resource.h"

#pragma comment(lib, "pdh.lib")
#pragma comment(lib, "shell32.lib")
#pragma comment(lib, "user32.lib")
#pragma comment(lib, "gdi32.lib")
#pragma comment(lib, "advapi32.lib")
#pragma comment(lib, "winhttp.lib")
#pragma comment(lib, "comctl32.lib")

// ===================================================================== settings
// Full-scale values ("a bar is full at") for the bars with no natural 100%.
// MB/s, 1 MB = 1,000,000 bytes. A reading above it fills the bar.
// Saved in PerfTray.ini, [PerfTray] section: next to PerfTray.exe if a PerfTray.ini is there
// ("Keep settings next to PerfTray.exe"), else in %APPDATA%\PerfTray. Versions up to 1.3.1
// (and the .NET version) used HKCU\Software\PerfTray; those settings move into the file once.
// No saved settings = first run.

struct Settings
{
    double netDown = 12.5; // 100 Mbps
    double netUp = 12.5;   // 100 Mbps
    double disk = 600;     // SATA III
    double interval = 1;   // seconds between updates
};

static const double kMinInterval = 0.5, kMaxInterval = 10;
static const double kBytesPerMB = 1000000.0;

static UINT IntervalMs(const Settings& s)
{
    double v = s.interval < kMinInterval ? kMinInterval : (s.interval > kMaxInterval ? kMaxInterval : s.interval);
    return (UINT)lround(v * 1000);
}
static const wchar_t kSettingsKey[] = L"Software\\PerfTray"; // old versions only
static const wchar_t kIniSection[] = L"PerfTray";
static Settings g_settings;
static wchar_t g_ini[MAX_PATH * 2]; // the settings file in use
static bool g_portable;             // ... and it is the one next to the exe
static bool g_noSave;               // after Remove settings nothing is written any more

static bool ExeDirIni(wchar_t* out, size_t len)
{
    wchar_t exe[MAX_PATH * 2];
    DWORD n = GetModuleFileNameW(nullptr, exe, _countof(exe));
    if (n == 0 || n >= _countof(exe)) return false;
    wchar_t* slash = wcsrchr(exe, L'\\');
    if (!slash) return false;
    slash[1] = 0;
    _snwprintf_s(out, len, _TRUNCATE, L"%sPerfTray.ini", exe);
    return true;
}

static bool AppDataDir(wchar_t* out, size_t len)
{
    wchar_t base[MAX_PATH];
    if (FAILED(SHGetFolderPathW(nullptr, CSIDL_APPDATA, nullptr, SHGFP_TYPE_CURRENT, base))) return false;
    _snwprintf_s(out, len, _TRUNCATE, L"%s\\PerfTray", base);
    return true;
}

static bool AppDataIni(wchar_t* out, size_t len)
{
    wchar_t dir[MAX_PATH * 2];
    if (!AppDataDir(dir, _countof(dir))) return false;
    _snwprintf_s(out, len, _TRUNCATE, L"%s\\PerfTray.ini", dir);
    return true;
}

static bool FileExists(const wchar_t* path)
{
    DWORD a = GetFileAttributesW(path);
    return a != INVALID_FILE_ATTRIBUTES && !(a & FILE_ATTRIBUTE_DIRECTORY);
}

// A PerfTray.ini next to the exe wins; otherwise the one in AppData (created on the first save).
static void FindIni()
{
    wchar_t p[MAX_PATH * 2];
    g_portable = ExeDirIni(p, _countof(p)) && FileExists(p);
    if (g_portable) wcscpy_s(g_ini, p);
    else if (!AppDataIni(g_ini, _countof(g_ini))) g_ini[0] = 0;
}

static bool IniRead(const wchar_t* name, wchar_t* buf, DWORD len)
{
    buf[0] = 0;
    if (g_ini[0]) GetPrivateProfileStringW(kIniSection, name, L"", buf, len, g_ini);
    return buf[0] != 0;
}

static bool IniWrite(const wchar_t* name, const wchar_t* value)
{
    if (g_noSave || !g_ini[0]) return false;
    wchar_t dir[MAX_PATH * 2];
    if (!g_portable && AppDataDir(dir, _countof(dir))) CreateDirectoryW(dir, nullptr);
    return WritePrivateProfileStringW(kIniSection, name, value, g_ini) != FALSE;
}

static bool ReadNumber(const wchar_t* name, double* out)
{
    wchar_t buf[64];
    if (!IniRead(name, buf, _countof(buf))) return false;
    wchar_t* end = nullptr;
    double v = wcstod(buf, &end);
    if (end == buf || !(v > 0)) return false;
    *out = v;
    return true;
}

static bool WriteNumber(const wchar_t* name, double v)
{
    wchar_t buf[32];
    _snwprintf_s(buf, _TRUNCATE, L"%.10g", v);
    return IniWrite(name, buf);
}

static bool ReadInt(const wchar_t* name, int* out)
{
    wchar_t buf[32];
    if (!IniRead(name, buf, _countof(buf))) return false;
    wchar_t* end = nullptr;
    long v = wcstol(buf, &end, 10);
    if (end == buf) return false;
    *out = (int)v;
    return true;
}

static bool WriteInt(const wchar_t* name, int v)
{
    wchar_t buf[16];
    _snwprintf_s(buf, _TRUNCATE, L"%d", v);
    return IniWrite(name, buf);
}

static void LoadSettings(Settings& s)
{
    ReadNumber(L"NetDownMax", &s.netDown); // a missing or bad value keeps the default
    ReadNumber(L"NetUpMax", &s.netUp);
    ReadNumber(L"DiskMax", &s.disk);
    double v;
    if (ReadNumber(L"UpdateSeconds", &v) && v >= kMinInterval && v <= kMaxInterval) s.interval = v;
}

static bool SettingsSaved()
{
    double v;
    return ReadNumber(L"NetDownMax", &v);
}

static bool SaveSettings(const Settings& s)
{
    return WriteNumber(L"NetDownMax", s.netDown) && WriteNumber(L"NetUpMax", s.netUp) &&
           WriteNumber(L"DiskMax", s.disk) && WriteNumber(L"UpdateSeconds", s.interval);
}

// Settings from an older version: copied into the file (if there is none yet), then the key goes.
static void MigrateRegistry()
{
    HKEY k;
    if (FileExists(g_ini) || RegOpenKeyExW(HKEY_CURRENT_USER, kSettingsKey, 0, KEY_QUERY_VALUE, &k) != ERROR_SUCCESS)
        return;
    bool ok = true;
    for (DWORD i = 0;; i++)
    {
        wchar_t name[64], value[64];
        BYTE data[128] = {};
        DWORD nameLen = _countof(name), type = 0, size = sizeof data - sizeof(wchar_t);
        LSTATUS r = RegEnumValueW(k, i, name, &nameLen, nullptr, &type, data, &size);
        if (r == ERROR_NO_MORE_ITEMS) break;
        if (r != ERROR_SUCCESS) continue;
        if (type == REG_DWORD && size == sizeof(DWORD))
        {
            DWORD d;
            memcpy(&d, data, sizeof d);
            _snwprintf_s(value, _TRUNCATE, L"%d", (int)d); // positions may be negative
        }
        else if (type == REG_SZ)
            wcsncpy_s(value, reinterpret_cast<const wchar_t*>(data), _TRUNCATE);
        else
            continue;
        ok = IniWrite(name, value) && ok;
    }
    RegCloseKey(k);
    if (ok) RegDeleteTreeW(HKEY_CURRENT_USER, kSettingsKey);
}

// "Keep settings next to PerfTray.exe" switched: the file is copied over, then the old one deleted.
static bool MoveIni(bool portable)
{
    wchar_t to[MAX_PATH * 2], dir[MAX_PATH * 2];
    if (!(portable ? ExeDirIni(to, _countof(to)) : AppDataIni(to, _countof(to)))) return false;
    if (!portable && AppDataDir(dir, _countof(dir))) CreateDirectoryW(dir, nullptr);
    if (!CopyFileW(g_ini, to, FALSE)) return false;
    DeleteFileW(g_ini);
    if (portable && AppDataDir(dir, _countof(dir))) RemoveDirectoryW(dir); // only if empty
    wcscpy_s(g_ini, to);
    g_portable = portable;
    return true;
}

// ===================================================================== start with Windows
// A "PerfTray" value under HKCU\...\Run pointing at this exe. Per user, no admin rights,
// and visible (and switchable) in Task Manager's Startup apps. Shared with the .NET version.

static const wchar_t kRunKey[] = L"Software\\Microsoft\\Windows\\CurrentVersion\\Run";
static const wchar_t kRunValue[] = L"PerfTray";

static bool QuotedExePath(wchar_t* out, size_t len)
{
    wchar_t exe[MAX_PATH * 2];
    DWORD n = GetModuleFileNameW(nullptr, exe, _countof(exe));
    if (n == 0 || n >= _countof(exe)) return false;
    _snwprintf_s(out, len, _TRUNCATE, L"\"%s\"", exe);
    return true;
}

// True only if the entry exists and starts this exe (not another copy or the other version).
static bool IsAutoStart()
{
    wchar_t want[MAX_PATH * 2 + 4], have[MAX_PATH * 2 + 4];
    if (!QuotedExePath(want, _countof(want))) return false;
    DWORD size = sizeof have;
    if (RegGetValueW(HKEY_CURRENT_USER, kRunKey, kRunValue, RRF_RT_REG_SZ, nullptr, have, &size) != ERROR_SUCCESS)
        return false;
    if (!_wcsicmp(have, want)) return true;
    want[wcslen(want) - 1] = 0; // also accept the unquoted path
    return !_wcsicmp(have, want + 1);
}

static bool SetAutoStart(bool on)
{
    HKEY k;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, kRunKey, 0, nullptr, 0, KEY_SET_VALUE, nullptr, &k, nullptr) != ERROR_SUCCESS)
        return false;
    LSTATUS r;
    if (on)
    {
        wchar_t cmd[MAX_PATH * 2 + 4];
        r = QuotedExePath(cmd, _countof(cmd))
                ? RegSetValueExW(k, kRunValue, 0, REG_SZ, reinterpret_cast<const BYTE*>(cmd),
                                 (DWORD)((wcslen(cmd) + 1) * sizeof(wchar_t)))
                : ERROR_FILE_NOT_FOUND;
    }
    else
    {
        r = RegDeleteValueW(k, kRunValue);
        if (r == ERROR_FILE_NOT_FOUND) r = ERROR_SUCCESS;
    }
    RegCloseKey(k);
    return r == ERROR_SUCCESS;
}

// Start-up check: if Start with Windows is on but the entry points somewhere else
// (the exe was moved, or the other version was used last), point it at this exe.
static void FollowAutoStart()
{
    DWORD size = 0;
    bool present = RegGetValueW(HKEY_CURRENT_USER, kRunKey, kRunValue, RRF_RT_REG_SZ, nullptr, nullptr, &size) == ERROR_SUCCESS;
    if (present && !IsAutoStart()) SetAutoStart(true);
}

// Remove settings: both possible settings files, the old registry key and the Start with
// Windows entry. Nothing is written after this; PerfTray then quits.
static void RemoveAllSettings()
{
    g_noSave = true;
    wchar_t p[MAX_PATH * 2];
    if (ExeDirIni(p, _countof(p))) DeleteFileW(p);
    if (AppDataIni(p, _countof(p))) DeleteFileW(p);
    if (AppDataDir(p, _countof(p))) RemoveDirectoryW(p); // only if empty
    RegDeleteTreeW(HKEY_CURRENT_USER, kSettingsKey);
    SetAutoStart(false);
}

// ===================================================================== sampling
// CPU / GPU / network / disk through one PDH query (English counter names work on
// any UI language), RAM through GlobalMemoryStatusEx, total VRAM from the registry.

struct Sample
{
    double cpu, ram, gpu;           // %
    uint64_t ramUsed, ramTotal;     // bytes
    uint64_t vramUsed, vramTotal;   // bytes
    double netUp, netDown;          // bytes/s
    double diskRead, diskWrite;     // bytes/s

    double VramPercent() const { return vramTotal ? 100.0 * (double)vramUsed / (double)vramTotal : 0; }
};

static PDH_HQUERY g_query;
static PDH_HCOUNTER g_cCpu, g_cCores, g_cGpu, g_cVram, g_cNetUp, g_cNetDown, g_cDiskRead, g_cDiskWrite;
static BYTE* g_pdhBuf;       // reused between reads, grows to the largest instance list
static DWORD g_pdhBufSize;
static uint64_t g_vramTotal;

static PDH_HCOUNTER AddCounter(const wchar_t* path)
{
    PDH_HCOUNTER c = nullptr;
    return PdhAddEnglishCounterW(g_query, path, 0, &c) == ERROR_SUCCESS ? c : nullptr; // missing -> reads 0
}

// Formats every instance of a (possibly wildcard) counter into g_pdhBuf.
static PDH_FMT_COUNTERVALUE_ITEM_W* FetchArray(PDH_HCOUNTER c, DWORD* count)
{
    *count = 0;
    if (!c) return nullptr;
    for (int attempt = 0; attempt < 3; attempt++)
    {
        DWORD size = g_pdhBufSize;
        PDH_STATUS st = PdhGetFormattedCounterArrayW(c, PDH_FMT_DOUBLE, &size, count,
                                                     reinterpret_cast<PDH_FMT_COUNTERVALUE_ITEM_W*>(g_pdhBuf));
        if (st == (PDH_STATUS)PDH_MORE_DATA)
        {
            BYTE* nb = static_cast<BYTE*>(realloc(g_pdhBuf, size));
            if (!nb) break;
            g_pdhBuf = nb;
            g_pdhBufSize = size;
            continue;
        }
        if (st != ERROR_SUCCESS) break;
        return reinterpret_cast<PDH_FMT_COUNTERVALUE_ITEM_W*>(g_pdhBuf);
    }
    *count = 0;
    return nullptr;
}

static bool ValidItem(const PDH_FMT_COUNTERVALUE_ITEM_W& it)
{
    return it.FmtValue.CStatus == PDH_CSTATUS_VALID_DATA || it.FmtValue.CStatus == PDH_CSTATUS_NEW_DATA;
}

// Sum (or max) over all instances.
static double ReadCounter(PDH_HCOUNTER c, bool takeMax)
{
    DWORD count;
    PDH_FMT_COUNTERVALUE_ITEM_W* items = FetchArray(c, &count);
    double acc = 0;
    for (DWORD i = 0; i < count; i++)
    {
        if (!ValidItem(items[i])) continue;
        double v = items[i].FmtValue.doubleValue;
        acc = takeMax ? (v > acc ? v : acc) : acc + v;
    }
    return acc;
}

// CPU topology, read once at start-up: physical cores, threads, and which logical
// processors share a core (SMT siblings), from GetLogicalProcessorInformationEx.
static const int kMaxGroups = 32;
static short g_coreOf[kMaxGroups * 64]; // logical processor (group*64 + bit) -> physical core, -1 unknown
static bool g_coreIsE[kMaxGroups * 64]; // physical core -> efficiency core (only on hybrid CPUs)
static int g_physCores, g_threads, g_pCores, g_eCores;
static bool g_hybrid;                   // P- and E-cores (different efficiency classes)

static void ReadTopology()
{
    for (short& c : g_coreOf) c = -1;
    DWORD len = 0;
    GetLogicalProcessorInformationEx(RelationProcessorCore, nullptr, &len);
    if (GetLastError() != ERROR_INSUFFICIENT_BUFFER || !len) return;
    BYTE* buf = static_cast<BYTE*>(malloc(len));
    if (!buf) return;
    if (GetLogicalProcessorInformationEx(RelationProcessorCore,
                                         reinterpret_cast<PSYSTEM_LOGICAL_PROCESSOR_INFORMATION_EX>(buf), &len))
    {
        BYTE minClass = 255, maxClass = 0;
        for (BYTE* p = buf; p < buf + len; p += reinterpret_cast<PSYSTEM_LOGICAL_PROCESSOR_INFORMATION_EX>(p)->Size)
        {
            BYTE c = reinterpret_cast<PSYSTEM_LOGICAL_PROCESSOR_INFORMATION_EX>(p)->Processor.EfficiencyClass;
            if (c < minClass) minClass = c;
            if (c > maxClass) maxClass = c;
        }
        g_hybrid = maxClass > minClass;

        int core = 0;
        for (BYTE* p = buf; p < buf + len; p += reinterpret_cast<PSYSTEM_LOGICAL_PROCESSOR_INFORMATION_EX>(p)->Size)
        {
            const PROCESSOR_RELATIONSHIP& pr = reinterpret_cast<PSYSTEM_LOGICAL_PROCESSOR_INFORMATION_EX>(p)->Processor;
            for (WORD g = 0; g < pr.GroupCount; g++)
            {
                const GROUP_AFFINITY& ga = pr.GroupMask[g];
                for (int b = 0; b < 64; b++)
                {
                    if (!(ga.Mask & ((KAFFINITY)1 << b))) continue;
                    g_threads++;
                    if (ga.Group < kMaxGroups) g_coreOf[ga.Group * 64 + b] = (short)core;
                }
            }
            if (g_hybrid) (pr.EfficiencyClass == maxClass ? g_pCores : g_eCores)++;
            if (core < kMaxGroups * 64) g_coreIsE[core] = g_hybrid && pr.EfficiencyClass != maxClass;
            core++;
        }
        g_physCores = core;
    }
    free(buf);
}

// Per logical processor, ordered by physical core so that the threads of one core sit
// next to each other, P-cores before E-cores. Only read while the flyout is open.
static const int kMaxCores = 512;
static double g_cores[kMaxCores];   // %
static int g_coreLabel[kMaxCores];  // logical processor number (used when the topology is unknown)
static int g_coreGroup[kMaxCores];  // same value = same physical core
static char g_coreKind[kMaxCores];  // 'C' (all cores alike), 'P' or 'E' (hybrid CPUs)
static int g_coreCount;

// Flyout name of entry i: "C0 T0" / "C0 T1" for the threads of a core with SMT, "C3" for a
// core with one thread. On hybrid CPUs the letter is P or E and each kind counts on its own:
// "P0 T0" ... "P5 T1", then "E0" ... "E7". Counted from 0 like Windows and the CPU itself.
static void ThreadName(int i, wchar_t* out, size_t len)
{
    if (g_coreGroup[i] >= 100000) // topology unknown for this one
    {
        _snwprintf_s(out, len, _TRUNCATE, L"%d", g_coreLabel[i]);
        return;
    }
    int core = -1, first = 0;
    for (int j = 0; j <= i; j++)
        if (j == 0 || g_coreGroup[j] != g_coreGroup[j - 1]) // first thread of a core
        {
            if (g_coreKind[j] == g_coreKind[i]) core++;
            first = j;
        }
    bool smt = (i + 1 < g_coreCount && g_coreGroup[i + 1] == g_coreGroup[i]) || i > first;
    if (smt) _snwprintf_s(out, len, _TRUNCATE, L"%c%d T%d", g_coreKind[i], core, i - first);
    else _snwprintf_s(out, len, _TRUNCATE, L"%c%d", g_coreKind[i], core);
}

static void ReadCores()
{
    static long long sortKey[kMaxCores];
    DWORD count;
    PDH_FMT_COUNTERVALUE_ITEM_W* items = FetchArray(g_cCores, &count);
    int n = 0;
    for (DWORD i = 0; i < count && n < kMaxCores; i++)
    {
        // Instances are "group,index"; skip "_Total" and the per-group "0,_Total".
        const wchar_t* name = items[i].szName;
        int group = 0, index = 0;
        if (!name || wcsstr(name, L"_Total") || swscanf_s(name, L"%d,%d", &group, &index) != 2) continue;

        double v = ValidItem(items[i]) ? items[i].FmtValue.doubleValue : 0;
        v = v < 0 ? 0 : (v > 100 ? 100 : v);
        int logical = group * 64 + index;
        int core = (group >= 0 && group < kMaxGroups && index >= 0 && index < 64) ? g_coreOf[logical] : -1;
        int coreKey = core >= 0 ? core : 100000 + logical; // unknown: a core of its own
        char kind = (core >= 0 && g_hybrid) ? (g_coreIsE[core] ? 'E' : 'P') : 'C';
        long long key = (long long)(kind == 'E') << 40 | (long long)coreKey << 20 | logical;

        int j = n++;
        while (j > 0 && sortKey[j - 1] > key) // insertion sort by (E after P, core, logical)
        {
            sortKey[j] = sortKey[j - 1];
            g_cores[j] = g_cores[j - 1];
            g_coreLabel[j] = g_coreLabel[j - 1];
            g_coreGroup[j] = g_coreGroup[j - 1];
            g_coreKind[j] = g_coreKind[j - 1];
            j--;
        }
        sortKey[j] = key;
        g_cores[j] = v;
        g_coreLabel[j] = logical;
        g_coreGroup[j] = coreKey;
        g_coreKind[j] = kind;
    }
    g_coreCount = n;
}

static uint64_t RegBytes(HKEY k, const wchar_t* name)
{
    BYTE data[8] = {};
    DWORD size = sizeof data, type = 0;
    if (RegQueryValueExW(k, name, nullptr, &type, data, &size) != ERROR_SUCCESS) return 0;
    if (size >= 8) { uint64_t v; memcpy(&v, data, 8); return v; }
    if (size >= 4) { uint32_t v; memcpy(&v, data, 4); return v; }
    return 0;
}

// Largest dedicated video memory among display adapters, from the driver's registry entry.
static uint64_t ReadVramTotal()
{
    HKEY root;
    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE,
                      L"SYSTEM\\CurrentControlSet\\Control\\Class\\{4d36e968-e325-11ce-bfc1-08002be10318}",
                      0, KEY_READ, &root) != ERROR_SUCCESS)
        return 0;

    uint64_t best = 0;
    wchar_t name[256];
    for (DWORD i = 0;; i++)
    {
        DWORD len = _countof(name);
        if (RegEnumKeyExW(root, i, name, &len, nullptr, nullptr, nullptr, nullptr) != ERROR_SUCCESS) break;
        HKEY k;
        if (RegOpenKeyExW(root, name, 0, KEY_READ, &k) != ERROR_SUCCESS) continue; // e.g. "Properties"
        uint64_t v = RegBytes(k, L"HardwareInformation.qwMemorySize");
        if (!v) v = RegBytes(k, L"HardwareInformation.MemorySize");
        if (v > best) best = v;
        RegCloseKey(k);
    }
    RegCloseKey(root);
    return best;
}

static bool SamplerInit()
{
    if (PdhOpenQueryW(nullptr, 0, &g_query) != ERROR_SUCCESS) return false;
    g_cCpu       = AddCounter(L"\\Processor Information(_Total)\\% Processor Utility");
    g_cCores     = AddCounter(L"\\Processor Information(*)\\% Processor Utility");
    g_cGpu       = AddCounter(L"\\GPU Engine(*engtype_3D)\\Utilization Percentage");
    g_cVram      = AddCounter(L"\\GPU Adapter Memory(*)\\Dedicated Usage");
    g_cNetUp     = AddCounter(L"\\Network Interface(*)\\Bytes Sent/sec");
    g_cNetDown   = AddCounter(L"\\Network Interface(*)\\Bytes Received/sec");
    g_cDiskRead  = AddCounter(L"\\PhysicalDisk(_Total)\\Disk Read Bytes/sec");
    g_cDiskWrite = AddCounter(L"\\PhysicalDisk(_Total)\\Disk Write Bytes/sec");
    g_vramTotal  = ReadVramTotal();
    PdhCollectQueryData(g_query); // rate counters need two collections: prime the first
    return true;
}

static void SamplerRead(Sample& s)
{
    PdhCollectQueryData(g_query);

    MEMORYSTATUSEX m = { sizeof m };
    double ram = 0;
    if (GlobalMemoryStatusEx(&m) && m.ullTotalPhys)
        ram = 100.0 * (double)(m.ullTotalPhys - m.ullAvailPhys) / (double)m.ullTotalPhys;

    double cpu = ReadCounter(g_cCpu, false), gpu = ReadCounter(g_cGpu, false);
    s.cpu = cpu < 100 ? cpu : 100;
    s.ram = ram;
    s.ramTotal = m.ullTotalPhys;
    s.ramUsed = m.ullTotalPhys - m.ullAvailPhys;
    s.gpu = gpu < 100 ? gpu : 100;
    s.vramUsed = (uint64_t)ReadCounter(g_cVram, true);
    s.vramTotal = g_vramTotal;
    s.netUp = ReadCounter(g_cNetUp, false);
    s.netDown = ReadCounter(g_cNetDown, false);
    s.diskRead = ReadCounter(g_cDiskRead, false);
    s.diskWrite = ReadCounter(g_cDiskWrite, false);
}

static void SamplerClose()
{
    if (g_query) PdhCloseQuery(g_query);
    g_query = nullptr;
    free(g_pdhBuf);
    g_pdhBuf = nullptr;
    g_pdhBufSize = 0;
}

// Bar values in icon order (top to bottom). 1 = full; above 1 = past the configured maximum.
static void Fractions(const Sample& s, const Settings& st, double f[8])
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
// 8 horizontal bars, top to bottom: CPU, RAM, GPU, VRAM, Disk R, Disk W, Net up, Net down.
// Pairs share a hue (bright / dark). The last 3 columns are a warning zone: the final
// one is pure red, the two before it blend the bar colour toward red (1/3, 2/3).

static const int kBars = 8;
static const int kZoneSteps = 3;
static const uint32_t kBarColors[kBars] = {
    0x4CD964, 0x1F8F3A, // CPU / RAM      green
    0xFFB03A, 0xC86A00, // GPU / VRAM     orange
    0xD08CFF, 0x8A3FD1, // Disk R / W     purple
    0x5AB8FF, 0x1F6FD0, // Net up / down  blue
};
static const uint32_t kRed = 0xFF3030;
static const uint32_t kTrack = (70u << 24) | 0x808080; // faint, so idle bars stay visible on any taskbar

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

// Fills n*n pixels (0xAARRGGBB, top-down, straight alpha).
static void Render(const double f[kBars], int n, uint32_t* px)
{
    memset(px, 0, (size_t)n * n * 4);
    int barH = n / kBars > 0 ? n / kBars : 1;
    int top = (n - barH * kBars) / 2;            // e.g. 20 px -> 2 px bars, 2 px margin top and bottom
    int step = n / 16 > 0 ? n / 16 : 1;          // warning-zone column width: 1 px at 16, 2 px at 32
    int zoneStart = n - kZoneSteps * step;

    for (int i = 0; i < kBars; i++)
    {
        double v = f[i];
        if (!(v > 0)) v = 0;
        if (v > 1) v = 1;
        int w = (int)lround(v * n);
        if (w == 0 && v > 0) w = 1; // any activity shows at least 1 px

        uint32_t bar = 0xFF000000u | kBarColors[i];
        for (int x = 0; x < n; x++)
        {
            uint32_t c;
            if (x >= w) c = kTrack;
            else if (x < zoneStart) c = bar;
            else c = Blend(bar, kRed, (double)((x - zoneStart) / step + 1) / kZoneSteps);

            for (int y = top + i * barH; y < top + (i + 1) * barH && y < n; y++)
                px[y * n + x] = c;
        }
    }
}

static HBITMAP g_bmColor, g_bmMask;
static uint32_t* g_bits;
static int g_iconSize;

static HICON MakeIcon(const double f[kBars])
{
    int n = GetSystemMetrics(SM_CXSMICON);
    if (n <= 0) n = 16;
    if (n > 256) n = 256;

    if (n != g_iconSize)
    {
        if (g_bmColor) DeleteObject(g_bmColor);
        if (g_bmMask) DeleteObject(g_bmMask);

        BITMAPINFO bi = {};
        bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
        bi.bmiHeader.biWidth = n;
        bi.bmiHeader.biHeight = -n; // top-down
        bi.bmiHeader.biPlanes = 1;
        bi.bmiHeader.biBitCount = 32;
        bi.bmiHeader.biCompression = BI_RGB;
        g_bmColor = CreateDIBSection(nullptr, &bi, DIB_RGB_COLORS, reinterpret_cast<void**>(&g_bits), nullptr, 0);

        static const BYTE zeros[32 * 256] = {}; // 1-bpp mask, word-aligned rows, up to 256 px
        g_bmMask = CreateBitmap(n, n, 1, 1, zeros);
        g_iconSize = n;
    }
    if (!g_bmColor || !g_bmMask) return nullptr;

    Render(f, n, g_bits);
    GdiFlush();

    ICONINFO ii = { TRUE, 0, 0, g_bmMask, g_bmColor };
    return CreateIconIndirect(&ii); // copies the bitmaps; they are reused next tick
}

// ===================================================================== tooltip

static void Rate(double bps, wchar_t* out, size_t len)
{
    if (bps >= 1e6) _snwprintf_s(out, len, _TRUNCATE, L"%.1f MB/s", bps / 1e6);
    else _snwprintf_s(out, len, _TRUNCATE, L"%.0f KB/s", bps / 1e3);
}

static void FormatTooltip(const Sample& s, wchar_t* out, size_t len)
{
    const double GiB = 1024.0 * 1024 * 1024; // memory sizes in binary GB, like Task Manager
    wchar_t vram[48], dr[20], dw[20], nu[20], nd[20];
    if (s.vramTotal)
        _snwprintf_s(vram, _TRUNCATE, L"VRAM %.0f%% (%.1f/%.0f GB)", s.VramPercent(), s.vramUsed / GiB, s.vramTotal / GiB);
    else
        wcscpy_s(vram, L"VRAM n/a");
    Rate(s.diskRead, dr, _countof(dr));
    Rate(s.diskWrite, dw, _countof(dw));
    Rate(s.netUp, nu, _countof(nu));
    Rate(s.netDown, nd, _countof(nd));
    _snwprintf_s(out, len, _TRUNCATE,
                 L"CPU %.0f%%  RAM %.0f%%\nGPU %.0f%%  %s\nDisk R %s  W %s\nNet ↑%s  ↓%s",
                 s.cpu, s.ram, s.gpu, vram, dr, dw, nu, nd);
}

// ===================================================================== update check
// Only when "Check for updates" is clicked: one HTTPS request for the latest GitHub release.
// A newer version is not downloaded: the button turns into "Download", which opens the
// release page in the browser.

#define WIDEN2(x) L##x
#define WIDEN(x) WIDEN2(x)
static const wchar_t kVersion[] = WIDEN(PERFTRAY_VERSION);
static const wchar_t kReleasesUrl[] = L"https://github.com/zhouyi311/performance-monitor/releases/latest";
static const wchar_t kWebsiteUrl[] = L"https://ez2run.com";
static const wchar_t kGitHubUrl[] = L"https://github.com/zhouyi311/performance-monitor";
static const UINT WM_UPDATE_RESULT = WM_APP + 3; // to the dialog: wParam 0 up to date, 1 newer, 2 failed; lParam version
static volatile LONG g_checking;
static bool g_updateAvailable;

// "v1.12.3" -> 1, 12, 3 packed into one number that compares like the version.
static long PackVersion(const char* s)
{
    while (*s && (*s < '0' || *s > '9')) s++;
    int v[3] = {};
    sscanf_s(s, "%d.%d.%d", &v[0], &v[1], &v[2]);
    return (long)(v[0] & 0x3FF) << 20 | (long)(v[1] & 0x3FF) << 10 | (v[2] & 0x3FF);
}

// Finds "tag_name": "..." in the JSON reply; no JSON library needed for one string.
static bool FindTag(const char* json, char* tag, size_t len)
{
    const char* p = strstr(json, "\"tag_name\"");
    if (!p || !(p = strchr(p + 10, ':')) || !(p = strchr(p, '"'))) return false;
    const char* e = strchr(++p, '"');
    if (!e || (size_t)(e - p) >= len) return false;
    memcpy(tag, p, (size_t)(e - p));
    tag[e - p] = 0;
    return true;
}

// 0 up to date, 1 newer, 2 failed. *latest gets the latest version (packed).
static int FetchLatest(long* latest)
{
    int result = 2;
    *latest = 0;
    HINTERNET s = WinHttpOpen(L"PerfTray/" WIDEN(PERFTRAY_VERSION), WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY,
                              WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    HINTERNET c = s ? WinHttpConnect(s, L"api.github.com", INTERNET_DEFAULT_HTTPS_PORT, 0) : nullptr;
    HINTERNET r = c ? WinHttpOpenRequest(c, L"GET", L"/repos/zhouyi311/performance-monitor/releases/latest", nullptr,
                                         WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_SECURE)
                    : nullptr;
    if (r)
    {
        WinHttpSetTimeouts(s, 8000, 8000, 8000, 8000);
        DWORD code = 0, size = sizeof code;
        if (WinHttpSendRequest(r, L"Accept: application/vnd.github+json\r\n", (DWORD)-1L, WINHTTP_NO_REQUEST_DATA, 0, 0, 0) &&
            WinHttpReceiveResponse(r, nullptr) &&
            WinHttpQueryHeaders(r, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, WINHTTP_HEADER_NAME_BY_INDEX,
                                &code, &size, WINHTTP_NO_HEADER_INDEX) &&
            code == 200)
        {
            const DWORD cap = 256 * 1024; // the reply is a few KB; tag_name comes early
            char* body = static_cast<char*>(malloc(cap + 1));
            DWORD got = 0, n = 0;
            while (body && got < cap && WinHttpReadData(r, body + got, cap - got, &n) && n) got += n;
            char tag[64];
            if (body)
            {
                body[got] = 0;
                if (FindTag(body, tag, sizeof tag))
                {
                    long v = PackVersion(tag), mine = PackVersion(PERFTRAY_VERSION);
                    result = v > mine ? 1 : 0;
                    *latest = v;
                }
                free(body);
            }
        }
    }
    if (r) WinHttpCloseHandle(r);
    if (c) WinHttpCloseHandle(c);
    if (s) WinHttpCloseHandle(s);
    return result;
}

static DWORD WINAPI UpdateThread(void* param)
{
    long latest = 0;
    int result = FetchLatest(&latest);
    PostMessageW(static_cast<HWND>(param), WM_UPDATE_RESULT, (WPARAM)result, (LPARAM)latest); // fails harmlessly if the dialog is gone
    InterlockedExchange(&g_checking, 0);
    return 0;
}

// The result shows on the button itself: "Download 1.5.0" (opens the release page), "Up to date",
// or "Check failed" (a click tries again).
static void ShowUpdateResult(HWND d, WPARAM result, LPARAM v)
{
    wchar_t text[64];
    if (result == 1)
    {
        _snwprintf_s(text, _TRUNCATE, L"Download %ld.%ld.%ld", (long)(v >> 20), (long)((v >> 10) & 0x3FF), (long)(v & 0x3FF));
        g_updateAvailable = true;
    }
    else
        wcscpy_s(text, result == 0 ? L"Up to date" : L"Check failed");
    SetDlgItemTextW(d, IDC_CHECK_UPDATE, text);
    EnableWindow(GetDlgItem(d, IDC_CHECK_UPDATE), TRUE);
}


static void OpenUrl(const wchar_t* url) { ShellExecuteW(nullptr, L"open", url, nullptr, nullptr, SW_SHOWNORMAL); }

// ===================================================================== settings dialog

static HWND g_wnd, g_dlg;
static HINSTANCE g_inst;
static bool g_autoStartWhenOpened; // the Run entry is only touched if the box was changed

static void SetNumber(HWND d, int id, double v)
{
    wchar_t buf[32];
    _snwprintf_s(buf, _TRUNCATE, L"%g", v);
    SetDlgItemTextW(d, id, buf);
}

static bool GetNumber(HWND d, int id, double* out)
{
    wchar_t buf[64];
    GetDlgItemTextW(d, id, buf, _countof(buf));
    wchar_t* end = nullptr;
    double v = wcstod(buf, &end);
    while (*end == L' ') end++;
    if (end == buf || *end || !(v > 0) || v > 1e6) return false;
    *out = v;
    return true;
}

static const wchar_t* g_aboutShotDir; // self-test: capture the About box into this folder
static bool g_aboutShotOk;
static bool CaptureWindow(HWND d, const wchar_t* dir, const wchar_t* name);

static HRESULT CALLBACK AboutCallback(HWND h, UINT note, WPARAM wp, LPARAM lp, LONG_PTR)
{
    if (note == TDN_HYPERLINK_CLICKED) OpenUrl(reinterpret_cast<const wchar_t*>(lp));
    if (note == TDN_CREATED) // the PerfTray icon in the title bar (there is none in the box itself)
        SendMessageW(h, WM_SETICON, ICON_SMALL,
                     (LPARAM)LoadImageW(g_inst, MAKEINTRESOURCEW(IDI_APP), IMAGE_ICON, GetSystemMetrics(SM_CXSMICON),
                                        GetSystemMetrics(SM_CYSMICON), LR_SHARED));
    if (g_aboutShotDir && note == TDN_CREATED)
        SetWindowPos(h, nullptr, -32000, -32000, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
    if (g_aboutShotDir && note == TDN_TIMER && wp >= 600) // ms since it opened: painted by now
    {
        RedrawWindow(h, nullptr, nullptr, RDW_INVALIDATE | RDW_UPDATENOW | RDW_ALLCHILDREN);
        g_aboutShotOk = CaptureWindow(h, g_aboutShotDir, L"about.bmp");
        g_aboutShotDir = nullptr;
        SendMessageW(h, TDM_CLICK_BUTTON, IDOK, 0);
    }
    return S_OK;
}

// About: the version, one sentence and the links, in a system task dialog.
static void ShowAbout(HWND owner)
{
    wchar_t title[48], text[512];
    _snwprintf_s(title, _TRUNCATE, L"PerfTray %s", kVersion);
    _snwprintf_s(text, _TRUNCATE,
                 L"CPU, memory, GPU, disk and network load as small bars in the system tray.\n\n"
                 L"<a href=\"%s\">ez2run.com</a>     <a href=\"%s\">GitHub</a>",
                 kWebsiteUrl, kGitHubUrl);
    TASKDIALOGCONFIG c = { sizeof c };
    c.hwndParent = owner;
    c.hInstance = g_inst;
    c.dwFlags = TDF_ENABLE_HYPERLINKS | TDF_ALLOW_DIALOG_CANCELLATION | TDF_POSITION_RELATIVE_TO_WINDOW |
                (g_aboutShotDir ? TDF_CALLBACK_TIMER : 0);
    c.pszWindowTitle = L"About PerfTray";
    c.pszMainInstruction = title;
    c.pszContent = text;
    c.dwCommonButtons = TDCBF_OK_BUTTON;
    c.pfCallback = AboutCallback;
    TaskDialogIndirect(&c, nullptr, nullptr, nullptr);
}

// lp: nonzero on first run, where "Start with Windows" starts ticked.
static INT_PTR CALLBACK SettingsProc(HWND d, UINT msg, WPARAM wp, LPARAM lp)
{
    switch (msg)
    {
    case WM_INITDIALOG:
    {
        g_dlg = d;
        // Title bar / taskbar / Alt+Tab icon. LR_SHARED: the system owns and frees them.
        HICON iconBig = (HICON)LoadImageW(g_inst, MAKEINTRESOURCEW(IDI_APP), IMAGE_ICON,
                                          GetSystemMetrics(SM_CXICON), GetSystemMetrics(SM_CYICON), LR_SHARED);
        HICON iconSmall = (HICON)LoadImageW(g_inst, MAKEINTRESOURCEW(IDI_APP), IMAGE_ICON,
                                            GetSystemMetrics(SM_CXSMICON), GetSystemMetrics(SM_CYSMICON), LR_SHARED);
        SendMessageW(d, WM_SETICON, ICON_BIG, (LPARAM)iconBig);
        SendMessageW(d, WM_SETICON, ICON_SMALL, (LPARAM)iconSmall);
        SetNumber(d, IDC_INTERVAL, g_settings.interval);
        SetNumber(d, IDC_NET_DOWN, g_settings.netDown);
        SetNumber(d, IDC_NET_UP, g_settings.netUp);
        SetNumber(d, IDC_DISK, g_settings.disk);
        g_autoStartWhenOpened = IsAutoStart();
        CheckDlgButton(d, IDC_AUTOSTART, (lp || g_autoStartWhenOpened) ? BST_CHECKED : BST_UNCHECKED);
        CheckDlgButton(d, IDC_PORTABLE, g_portable ? BST_CHECKED : BST_UNCHECKED);
        wchar_t title[48];
        _snwprintf_s(title, _TRUNCATE, L"PerfTray %s", kVersion);
        SetWindowTextW(d, title);
        g_updateAvailable = false;
        SetForegroundWindow(d);
        return TRUE;
    }

    case WM_UPDATE_RESULT:
        ShowUpdateResult(d, wp, lp);
        return TRUE;

    case WM_COMMAND:
        if (LOWORD(wp) == IDC_ABOUT)
        {
            ShowAbout(d);
            return TRUE;
        }
        if (LOWORD(wp) == IDC_REMOVE)
        {
            if (MessageBoxW(d,
                            L"Remove PerfTray's settings and its Start with Windows entry, then quit?\n\n"
                            L"PerfTray starts with the default settings next time. To remove it completely, "
                            L"delete PerfTray.exe afterwards.",
                            L"PerfTray", MB_OKCANCEL | MB_ICONQUESTION | MB_DEFBUTTON2) != IDOK)
                return TRUE;
            RemoveAllSettings();
            EndDialog(d, IDCANCEL); // not through IDCANCEL below, which would save again
            if (g_wnd) PostMessageW(g_wnd, WM_CLOSE, 0, 0);
            return TRUE;
        }
        if (LOWORD(wp) == IDC_CHECK_UPDATE)
        {
            if (g_updateAvailable) OpenUrl(kReleasesUrl);
            else if (!InterlockedExchange(&g_checking, 1))
            {
                HANDLE t = CreateThread(nullptr, 0, UpdateThread, d, 0, nullptr);
                if (t)
                {
                    CloseHandle(t);
                    SetDlgItemTextW(d, IDC_CHECK_UPDATE, L"Checking...");
                    EnableWindow(GetDlgItem(d, IDC_CHECK_UPDATE), FALSE);
                }
                else InterlockedExchange(&g_checking, 0);
            }
            return TRUE;
        }
        // No Cancel: OK, the close box and Esc (IDCANCEL) all save.
        if (LOWORD(wp) == IDOK || LOWORD(wp) == IDCANCEL)
        {
            Settings s;
            if (!GetNumber(d, IDC_INTERVAL, &s.interval) || s.interval < kMinInterval || s.interval > kMaxInterval)
            {
                MessageBoxW(d, L"Update every: enter a number of seconds from 0.5 to 10.", L"PerfTray", MB_OK | MB_ICONWARNING);
                return TRUE;
            }
            if (!GetNumber(d, IDC_NET_DOWN, &s.netDown) || !GetNumber(d, IDC_NET_UP, &s.netUp) ||
                !GetNumber(d, IDC_DISK, &s.disk))
            {
                MessageBoxW(d, L"Please enter numbers greater than 0.", L"PerfTray", MB_OK | MB_ICONWARNING);
                return TRUE;
            }
            g_settings = s;
            if (!SaveSettings(s))
                MessageBoxW(d, L"Could not save the settings.", L"PerfTray", MB_OK | MB_ICONWARNING);
            if (g_wnd) SetTimer(g_wnd, 1, IntervalMs(s), nullptr); // same timer ID: replaces the old interval

            bool portable = IsDlgButtonChecked(d, IDC_PORTABLE) == BST_CHECKED;
            if (portable != g_portable && !MoveIni(portable))
                MessageBoxW(d, portable ? L"Could not write PerfTray.ini next to PerfTray.exe (is the folder read-only?). "
                                          L"The settings stay in AppData."
                                        : L"Could not move the settings to AppData.",
                            L"PerfTray", MB_OK | MB_ICONWARNING);

            bool autoStart = IsDlgButtonChecked(d, IDC_AUTOSTART) == BST_CHECKED;
            if (autoStart != g_autoStartWhenOpened && !SetAutoStart(autoStart))
                MessageBoxW(d, L"Could not change the Start with Windows setting.", L"PerfTray", MB_OK | MB_ICONWARNING);
            EndDialog(d, IDOK);
            return TRUE;
        }
        break;
    }
    return FALSE;
}

// Closing the dialog always saves the settings, so the first-run dialog only ever appears once.
static void ShowSettings(bool firstRun = false)
{
    if (g_dlg)
    {
        SetForegroundWindow(g_dlg);
        return;
    }
    DialogBoxParamW(g_inst, MAKEINTRESOURCEW(IDD_SETTINGS), nullptr, SettingsProc, firstRun ? 1 : 0);
    g_dlg = nullptr;
}

// ===================================================================== flyout
// Single click on the tray icon: a small dark panel next to the icon, like the Windows
// volume or network flyouts. It closes when it loses focus, on Esc, or when the icon is
// clicked again. Its title bar holds three toggles, grey when off and white bold when on:
//   Compact  bars only: no text, no frames, half the width. There is no title bar; the
//            toggles appear as icons over the top-right corner while the mouse is over
//            the flyout, and go 1 s after it leaves.
//   On top   keeps a pinned flyout above other windows.
//   Pin      keeps it open: it no longer closes on losing focus and can be dragged from
//            anywhere. Esc or a click on the tray icon still closes it.
// The toggles, the position, and whether a pinned flyout is open are remembered; a
// flyout that was pinned and open when PerfTray exited opens again at start.
// Body: plain bars, label left and value right, no warning zone. Threads are yellow-green,
// a shade apart from the CPU total.
//
//   CPU (total)                  1 bar
//   threads                      4 per row
//   RAM / GPU / VRAM             1 bar each
//   Disk read | Disk write       2 per row
//   Net up    | Net down         2 per row

static HWND g_flyout;
static HFONT g_font, g_fontBold;
static Sample g_last;               // latest reading, drawn by the flyout
static ULONGLONG g_flyoutHiddenAt;  // to tell "click that closed it" from "click to open"

static bool g_pinned, g_onTop, g_compact;
static bool g_flyoutWasOpen;        // read at start: pinned and open when PerfTray last exited
static bool g_hasFlyoutPos;
static POINT g_flyoutPos;           // top-left of a pinned flyout, screen coordinates
static RECT g_rcCompact, g_rcOnTop, g_rcPin; // toggles, client coordinates (set by the layout)
static int g_titleH;
enum { kHoverNone, kHoverCompact, kHoverOnTop, kHoverPin };
static int g_hover;
static bool g_overlay;              // compact: the toggles are showing
static const UINT_PTR kOverlayTimer = 2;
static const UINT kOverlayHideMs = 1000;
static const uint32_t kThreadColor = 0xA8D84C; // yellow-green: CPU's family, apart from the total

// Dark panel colours.
static const COLORREF kPanelBg = RGB(0x20, 0x20, 0x20);
static const COLORREF kCellFrame = RGB(0x3C, 0x3C, 0x3C);
static const COLORREF kCellTrack = RGB(0x2B, 0x2B, 0x2B);
static const COLORREF kCellText = RGB(0xE8, 0xE8, 0xE8);
static const COLORREF kTitleText = RGB(0xC8, 0xC8, 0xC8);
static const COLORREF kToggleOff = RGB(0x80, 0x80, 0x80);
static const COLORREF kToggleOn = RGB(0xFF, 0xFF, 0xFF);
static const COLORREF kToggleHover = RGB(0x33, 0x33, 0x33);
static const COLORREF kSeparator = RGB(0x55, 0x55, 0x55);

// 11 x 11 pixel icons, '#' = one dot, drawn at a whole-number scale so they stay crisp.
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

static COLORREF FillColor(uint32_t rgb)
{
    uint32_t c = Blend(rgb, 0x202020, 0.35); // the icon colours, toned down so light text stays readable
    return RGB((c >> 16) & 0xFF, (c >> 8) & 0xFF, c & 0xFF);
}

static void FillSolid(HDC hdc, const RECT& r, COLORREF c)
{
    HBRUSH b = CreateSolidBrush(c);
    FillRect(hdc, &r, b);
    DeleteObject(b);
}

static void DrawPixelIcon(HDC hdc, const char* const rows[], int x, int y, int scale, COLORREF c)
{
    HBRUSH b = CreateSolidBrush(c);
    for (int r = 0; r < kIconSize; r++)
        for (int col = 0; col < kIconSize; col++)
            if (rows[r][col] == '#')
            {
                RECT d = { x + col * scale, y + r * scale, x + (col + 1) * scale, y + (r + 1) * scale };
                FillRect(hdc, &d, b);
            }
    DeleteObject(b);
}

// Dark track with the coloured fill.
static void DrawLevel(HDC hdc, const RECT& r, double frac, uint32_t rgb)
{
    FillSolid(hdc, r, kCellTrack);
    if (!(frac > 0)) frac = 0;
    if (frac > 1) frac = 1;
    int w = (int)lround(frac * (r.right - r.left));
    if (w > 0)
    {
        RECT f = r;
        f.right = r.left + w;
        FillSolid(hdc, f, FillColor(rgb));
    }
}

// Inside of a bar (no frame): the level, label left, value right.
static void DrawBar(HDC hdc, RECT r, double frac, uint32_t rgb, const wchar_t* label, const wchar_t* value, int textPad)
{
    DrawLevel(hdc, r, frac, rgb);
    RECT t = r;
    t.left += textPad;
    t.right -= textPad;
    SetBkMode(hdc, TRANSPARENT);
    SetTextColor(hdc, kCellText);
    const UINT fmt = DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX;
    DrawTextW(hdc, value, -1, &t, DT_RIGHT | fmt);
    DrawTextW(hdc, label, -1, &t, DT_LEFT | DT_END_ELLIPSIS | fmt);
}

// One bar in a 1 px frame.
static void DrawCell(HDC hdc, RECT r, double frac, uint32_t rgb, const wchar_t* label, const wchar_t* value, int textPad)
{
    FillSolid(hdc, r, kCellFrame);
    InflateRect(&r, -1, -1);
    DrawBar(hdc, r, frac, rgb, label, value, textPad);
}

static int IconScale(int dpi) { return (dpi + 48) / 96 > 0 ? (dpi + 48) / 96 : 1; } // nearest whole 100%

// Title bar: "PerfTray" on the left, [Compact] | [On top] | [Pin] on the right, then a 1 px
// line. Also sets g_titleH and the toggle rectangles for hit-testing.
static void TitleBar(HDC hdc, bool draw, int dpi, int W, int pad, int gap, int rowH)
{
    const int scale = IconScale(dpi);
    const int iconPx = kIconSize * scale, iconGap = MulDiv(4, dpi, 96), btnPad = MulDiv(5, dpi, 96);
    const int sepPad = MulDiv(2, dpi, 96);
    g_titleH = rowH + 2 * gap;

    struct Toggle { RECT* rc; const wchar_t* text; const char* const* icon; bool on; int id; };
    const Toggle toggles[] = { // right to left
        { &g_rcPin, L"Pin", g_pinned ? kIconPinned : kIconPin, g_pinned, kHoverPin },
        { &g_rcOnTop, L"On top", kIconOnTop, g_onTop, kHoverOnTop },
        { &g_rcCompact, L"Compact", kIconCompact, g_compact, kHoverCompact },
    };
    const int n = _countof(toggles);
    SIZE sepSz;
    GetTextExtentPoint32W(hdc, L"|", 1, &sepSz);
    const int top = gap, bottom = g_titleH - gap;
    int right = W - pad + btnPad; // the text lines up with the bars; the hover box may overhang
    int sepLeft[n] = {};
    for (int i = 0; i < n; i++)
    {
        SIZE sz; // measured in bold, so a toggle keeps its size when it switches on
        HGDIOBJ prev = SelectObject(hdc, g_fontBold);
        GetTextExtentPoint32W(hdc, toggles[i].text, (int)wcslen(toggles[i].text), &sz);
        SelectObject(hdc, prev);
        *toggles[i].rc = { right - (2 * btnPad + iconPx + iconGap + sz.cx), top, right, bottom };
        sepLeft[i] = toggles[i].rc->left - sepPad - sepSz.cx;
        right = sepLeft[i] - sepPad;
    }
    if (!draw) return;

    SetBkMode(hdc, TRANSPARENT);
    const UINT fmt = DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX;
    RECT t = { pad, 0, toggles[n - 1].rc->left, g_titleH };
    SetTextColor(hdc, kTitleText);
    DrawTextW(hdc, L"PerfTray", -1, &t, DT_LEFT | fmt);
    for (int i = 0; i < n; i++)
    {
        const Toggle& tg = toggles[i];
        const RECT& r = *tg.rc;
        if (i < n - 1) // separator to the left of all but the leftmost toggle
        {
            RECT sr = { sepLeft[i], 0, sepLeft[i] + sepSz.cx, g_titleH };
            SetTextColor(hdc, kSeparator);
            DrawTextW(hdc, L"|", -1, &sr, DT_CENTER | fmt);
        }
        if (g_hover == tg.id) FillSolid(hdc, r, kToggleHover);
        COLORREF c = tg.on ? kToggleOn : kToggleOff;
        int ix = r.left + btnPad, iy = (r.top + r.bottom - iconPx) / 2;
        DrawPixelIcon(hdc, tg.icon, ix, iy, scale, c);
        RECT tr = { ix + iconPx + iconGap, r.top, r.right, r.bottom };
        HGDIOBJ p = SelectObject(hdc, tg.on ? g_fontBold : g_font);
        SetTextColor(hdc, c);
        DrawTextW(hdc, tg.text, -1, &tr, DT_LEFT | fmt);
        SelectObject(hdc, p);
    }

    RECT line = { 0, g_titleH - 1, W, g_titleH };
    FillSolid(hdc, line, kCellFrame);
}

// Compact: the three toggles as icons in a box over the top-right corner, while g_overlay.
static void Overlay(HDC hdc, bool draw, int dpi, int W)
{
    const int scale = IconScale(dpi), iconPx = kIconSize * scale, btnPad = MulDiv(4, dpi, 96);
    const int bw = iconPx + 2 * btnPad;
    g_rcPin = { W - bw, 0, W, bw };
    g_rcOnTop = { W - 2 * bw, 0, W - bw, bw };
    g_rcCompact = { W - 3 * bw, 0, W - 2 * bw, bw };
    if (!draw || !g_overlay) return;

    RECT edge = { g_rcCompact.left - 1, 0, W, bw + 1 }; // 1 px line on the left and bottom
    FillSolid(hdc, edge, kCellFrame);
    RECT box = { g_rcCompact.left, 0, W, bw };
    FillSolid(hdc, box, kPanelBg);
    auto icon = [&](const RECT& r, int id, bool on, const char* const* rows) {
        if (g_hover == id) FillSolid(hdc, r, kToggleHover);
        DrawPixelIcon(hdc, rows, r.left + btnPad, r.top + btnPad, scale, on ? kToggleOn : kToggleOff);
    };
    icon(g_rcCompact, kHoverCompact, g_compact, kIconCompact);
    icon(g_rcOnTop, kHoverOnTop, g_onTop, kIconOnTop);
    icon(g_rcPin, kHoverPin, g_pinned, g_pinned ? kIconPinned : kIconPin);
}

// Compact body: the same rows as bars only, 4 px tall and 1 px apart, 3 px between groups,
// no frames, half the width.
static int CompactLayout(HDC hdc, bool draw, int dpi, int* width)
{
    const int barH = MulDiv(4, dpi, 96), gap = std::max(1, MulDiv(1, dpi, 96)), groupGap = MulDiv(3, dpi, 96);
    const int pad = groupGap, W = MulDiv(160, dpi, 96), inner = W - 2 * pad;
    *width = W;
    g_titleH = 0;

    double f[kBars];
    Fractions(g_last, g_settings, f);
    int y = pad;
    auto row = [&](int cols, int col, double frac, uint32_t rgb) {
        if (!draw) return;
        int cw = (inner - (cols - 1) * gap) / cols;
        RECT r = { pad + col * (cw + gap), y, pad + col * (cw + gap) + cw, y + barH };
        if (col == cols - 1) r.right = pad + inner;
        DrawLevel(hdc, r, frac, rgb);
    };

    row(1, 0, f[0], kBarColors[0]); // CPU
    y += barH + gap;
    for (int i = 0; i < g_coreCount; i++)
    {
        row(4, i % 4, g_cores[i] / 100, kThreadColor);
        if (i % 4 == 3 || i == g_coreCount - 1) y += barH + gap;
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

    Overlay(hdc, draw, dpi, W); // last: it covers the bars
    return y;
}

// Lays out (and, with draw, paints) the flyout into hdc, which has g_font selected.
// Returns the client height; *width gets the client width.
static int FlyoutLayout(HDC hdc, bool draw, int* width)
{
    int dpi = GetDeviceCaps(hdc, LOGPIXELSY);
    if (g_compact) return CompactLayout(hdc, draw, dpi, width);
    TEXTMETRICW tm;
    GetTextMetricsW(hdc, &tm);
    const int pad = MulDiv(8, dpi, 96), gap = MulDiv(4, dpi, 96), groupGap = MulDiv(10, dpi, 96);
    const int rowH = tm.tmHeight + MulDiv(6, dpi, 96), textPad = MulDiv(5, dpi, 96);
    const int W = MulDiv(320, dpi, 96), inner = W - 2 * pad;
    *width = W;

    TitleBar(hdc, draw, dpi, W, pad, gap, rowH);

    const Sample& s = g_last;
    double f[kBars];
    Fractions(s, g_settings, f);
    const double GiB = 1024.0 * 1024 * 1024;
    wchar_t label[32], value[64];
    int y = g_titleH + pad;

    auto row = [&](int cols, int col, double frac, uint32_t rgb) {
        if (!draw) return;
        int cw = (inner - (cols - 1) * gap) / cols;
        RECT r = { pad + col * (cw + gap), y, pad + col * (cw + gap) + cw, y + rowH };
        if (col == cols - 1) r.right = pad + inner; // absorb rounding in the last column
        DrawCell(hdc, r, frac, rgb, label, value, textPad);
    };

    // CPU total ("CPU  8C 16T", or "CPU  6P+8E 20T" on hybrid CPUs)
    if (g_hybrid) _snwprintf_s(label, _TRUNCATE, L"CPU   %dP+%dE  %dT", g_pCores, g_eCores, g_threads);
    else if (g_physCores) _snwprintf_s(label, _TRUNCATE, L"CPU   %dC  %dT", g_physCores, g_threads);
    else wcscpy_s(label, L"CPU");
    _snwprintf_s(value, _TRUNCATE, L"%.0f%%", s.cpu);
    row(1, 0, f[0], kBarColors[0]);
    y += rowH + gap;

    // Threads, 4 per row: just the name ("C0 T1"); the bar length shows the load.
    value[0] = 0;
    for (int i = 0; i < g_coreCount; i++)
    {
        ThreadName(i, label, _countof(label));
        row(4, i % 4, g_cores[i] / 100, kThreadColor);
        if (i % 4 == 3 || i == g_coreCount - 1) y += rowH + gap;
    }
    y += groupGap - gap;

    // RAM, GPU, VRAM
    wcscpy_s(label, L"RAM");
    _snwprintf_s(value, _TRUNCATE, L"%.1f / %.1f GB   %.0f%%", s.ramUsed / GiB, s.ramTotal / GiB, s.ram);
    row(1, 0, f[1], kBarColors[1]);
    y += rowH + gap;
    wcscpy_s(label, L"GPU");
    _snwprintf_s(value, _TRUNCATE, L"%.0f%%", s.gpu);
    row(1, 0, f[2], kBarColors[2]);
    y += rowH + gap;
    wcscpy_s(label, L"VRAM");
    if (s.vramTotal)
        _snwprintf_s(value, _TRUNCATE, L"%.1f / %.0f GB   %.0f%%", s.vramUsed / GiB, s.vramTotal / GiB, s.VramPercent());
    else
        wcscpy_s(value, L"n/a");
    row(1, 0, f[3], kBarColors[3]);
    y += rowH + groupGap;

    // Disk read | write, Net up | down
    wcscpy_s(label, L"Disk R");
    Rate(s.diskRead, value, _countof(value));
    row(2, 0, f[4], kBarColors[4]);
    wcscpy_s(label, L"Disk W");
    Rate(s.diskWrite, value, _countof(value));
    row(2, 1, f[5], kBarColors[5]);
    y += rowH + gap;
    wcscpy_s(label, L"Net ↑");
    Rate(s.netUp, value, _countof(value));
    row(2, 0, f[6], kBarColors[6]);
    wcscpy_s(label, L"Net ↓");
    Rate(s.netDown, value, _countof(value));
    row(2, 1, f[7], kBarColors[7]);
    y += rowH + pad;

    return y;
}

// ---- remembered state (PerfTray.ini) ----

static void LoadFlyoutState()
{
    int v, x, y;
    if (ReadInt(L"FlyoutPinned", &v)) g_pinned = v != 0;
    if (ReadInt(L"FlyoutOnTop", &v)) g_onTop = v != 0;
    if (ReadInt(L"FlyoutCompact", &v)) g_compact = v != 0;
    if (ReadInt(L"FlyoutOpen", &v)) g_flyoutWasOpen = v != 0;
    if (ReadInt(L"FlyoutX", &x) && ReadInt(L"FlyoutY", &y))
    {
        g_flyoutPos = { x, y }; // may be negative on multi-monitor setups
        g_hasFlyoutPos = true;
    }
}

static void SaveFlyoutState()
{
    WriteInt(L"FlyoutPinned", g_pinned);
    WriteInt(L"FlyoutOnTop", g_onTop);
    WriteInt(L"FlyoutCompact", g_compact);
    WriteInt(L"FlyoutOpen", g_pinned && IsWindowVisible(g_flyout));
}

static void SaveFlyoutPos()
{
    RECT r;
    GetWindowRect(g_flyout, &r);
    g_flyoutPos = { r.left, r.top };
    g_hasFlyoutPos = true;
    WriteInt(L"FlyoutX", r.left);
    WriteInt(L"FlyoutY", r.top);
}

// ---- showing, hiding, toggles ----

// Unpinned it floats above everything while open; pinned it follows "On top".
static HWND FlyoutZOrder() { return (!g_pinned || g_onTop) ? HWND_TOPMOST : HWND_NOTOPMOST; }

static void HideFlyout()
{
    if (!IsWindowVisible(g_flyout)) return;
    ShowWindow(g_flyout, SW_HIDE);
    g_flyoutHiddenAt = GetTickCount64();
    g_hover = kHoverNone;
    g_overlay = false;
    KillTimer(g_flyout, kOverlayTimer);
    SaveFlyoutState();
}

static const DWORD kFlyoutStyle = WS_POPUP | WS_BORDER, kFlyoutExStyle = WS_EX_TOOLWINDOW | WS_EX_TOPMOST;

// Window size for the current layout; *margin gets the gap kept from the screen edges.
static void FlyoutSize(int* w, int* h, int* margin)
{
    HDC sdc = GetDC(nullptr);
    HGDIOBJ oldFont = SelectObject(sdc, g_font);
    int cw = 0, ch = FlyoutLayout(sdc, false, &cw);
    *margin = MulDiv(8, GetDeviceCaps(sdc, LOGPIXELSY), 96);
    SelectObject(sdc, oldFont);
    ReleaseDC(nullptr, sdc);
    RECT wr = { 0, 0, cw, ch };
    AdjustWindowRectEx(&wr, kFlyoutStyle, FALSE, kFlyoutExStyle);
    *w = wr.right - wr.left;
    *h = wr.bottom - wr.top;
}

static void ShowFlyout()
{
    ReadCores();
    int w, h, margin;
    FlyoutSize(&w, &h, &margin);
    int x, y;
    MONITORINFO mi = { sizeof mi };

    if (g_pinned && g_hasFlyoutPos)
    {
        // Where it was left, kept on a screen that still exists.
        x = g_flyoutPos.x;
        y = g_flyoutPos.y;
        GetMonitorInfoW(MonitorFromPoint(g_flyoutPos, MONITOR_DEFAULTTONEAREST), &mi);
        margin = 0;
    }
    else
    {
        // Anchor at the tray icon (or the cursor if the shell can't say where it is).
        NOTIFYICONIDENTIFIER id = { sizeof id };
        id.hWnd = g_wnd;
        id.uID = 1;
        RECT ir;
        if (FAILED(Shell_NotifyIconGetRect(&id, &ir)))
        {
            POINT pt;
            GetCursorPos(&pt);
            ir = { pt.x, pt.y, pt.x + 1, pt.y + 1 };
        }
        GetMonitorInfoW(MonitorFromRect(&ir, MONITOR_DEFAULTTONEAREST), &mi);
        const RECT& wa = mi.rcWork; // the screen minus the taskbar
        x = (ir.left + ir.right) / 2 - w / 2;
        y = (ir.top + ir.bottom) / 2 - h / 2;
        if (ir.top >= wa.bottom) y = wa.bottom - h - margin;        // taskbar at the bottom
        else if (ir.bottom <= wa.top) y = wa.top + margin;          // at the top
        else if (ir.left >= wa.right) x = wa.right - w - margin;    // on the right
        else if (ir.right <= wa.left) x = wa.left + margin;         // on the left
        else y = wa.bottom - h - margin;                            // e.g. in the overflow panel
    }
    const RECT& wa = mi.rcWork;
    if (x > wa.right - w - margin) x = wa.right - w - margin;
    if (x < wa.left + margin) x = wa.left + margin;
    if (y > wa.bottom - h - margin) y = wa.bottom - h - margin;
    if (y < wa.top + margin) y = wa.top + margin;

    SetWindowPos(g_flyout, FlyoutZOrder(), x, y, w, h, SWP_SHOWWINDOW);
    SetForegroundWindow(g_flyout); // so clicking anywhere else deactivates (and closes) it
    InvalidateRect(g_flyout, nullptr, FALSE);
    SaveFlyoutState();
}

static void ToggleFlyout()
{
    if (IsWindowVisible(g_flyout))
    {
        HideFlyout();
        return;
    }
    // Clicking the icon while an unpinned flyout is open first deactivates (closes) it;
    // that same click must not open it again.
    if (GetTickCount64() - g_flyoutHiddenAt < 400) return;
    ShowFlyout();
}

static void TogglePin()
{
    g_pinned = !g_pinned;
    if (g_pinned) SaveFlyoutPos(); // reopen where it is now, until it is dragged elsewhere
    SetWindowPos(g_flyout, FlyoutZOrder(), 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
    SaveFlyoutState();
    InvalidateRect(g_flyout, nullptr, FALSE);
}

static void ToggleOnTop()
{
    g_onTop = !g_onTop;
    SetWindowPos(g_flyout, FlyoutZOrder(), 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
    SaveFlyoutState();
    InvalidateRect(g_flyout, nullptr, FALSE);
}

// Switching size keeps the top-left corner where it is, unless the panel would then stick
// out of the screen.
static void ToggleCompact()
{
    g_compact = !g_compact;
    g_overlay = g_compact; // the mouse is over the flyout
    g_hover = kHoverNone;
    RECT r;
    GetWindowRect(g_flyout, &r);
    int w, h, margin;
    FlyoutSize(&w, &h, &margin);
    MONITORINFO mi = { sizeof mi };
    GetMonitorInfoW(MonitorFromRect(&r, MONITOR_DEFAULTTONEAREST), &mi);
    const RECT& wa = mi.rcWork;
    int x = std::max((int)wa.left, std::min((int)r.left, (int)wa.right - w));
    int y = std::max((int)wa.top, std::min((int)r.top, (int)wa.bottom - h));
    SetWindowPos(g_flyout, nullptr, x, y, w, h, SWP_NOZORDER | SWP_NOACTIVATE);
    if (g_pinned) SaveFlyoutPos();
    SaveFlyoutState();
    InvalidateRect(g_flyout, nullptr, FALSE);
}

static int HoverAt(POINT pt)
{
    if (g_compact && !g_overlay) return kHoverNone;
    if (PtInRect(&g_rcPin, pt)) return kHoverPin;
    if (PtInRect(&g_rcOnTop, pt)) return kHoverOnTop;
    if (PtInRect(&g_rcCompact, pt)) return kHoverCompact;
    return kHoverNone;
}

static LRESULT CALLBACK FlyoutProc(HWND h, UINT msg, WPARAM wp, LPARAM lp)
{
    switch (msg)
    {
    case WM_ACTIVATE:
        if (LOWORD(wp) == WA_INACTIVE && !g_pinned) HideFlyout();
        break;
    case WM_KEYDOWN:
        if (wp == VK_ESCAPE) HideFlyout();
        return 0;
    case WM_NCLBUTTONDBLCLK:
        return 0; // no maximize from a double click while dragging
    case WM_EXITSIZEMOVE:
        SaveFlyoutPos();
        return 0;
    case WM_LBUTTONDOWN:
    {
        POINT pt = { GET_X_LPARAM(lp), GET_Y_LPARAM(lp) };
        int hit = HoverAt(pt);
        if (hit == kHoverPin) TogglePin();
        else if (hit == kHoverOnTop) ToggleOnTop();
        else if (hit == kHoverCompact) ToggleCompact();
        else if (g_pinned) // pinned: drag it from anywhere but the toggles
        {
            ReleaseCapture();
            SendMessageW(h, WM_NCLBUTTONDOWN, HTCAPTION, 0);
        }
        return 0;
    }
    case WM_MOUSEMOVE:
    {
        POINT pt = { GET_X_LPARAM(lp), GET_Y_LPARAM(lp) };
        KillTimer(h, kOverlayTimer);
        bool redraw = false;
        if (g_compact && !g_overlay) g_overlay = redraw = true;
        int hv = HoverAt(pt);
        if (hv != g_hover)
        {
            g_hover = hv;
            redraw = true;
        }
        if (redraw) InvalidateRect(h, nullptr, FALSE);
        TRACKMOUSEEVENT tme = { sizeof tme, TME_LEAVE, h, 0 };
        TrackMouseEvent(&tme);
        return 0;
    }
    case WM_MOUSELEAVE:
        if (g_hover != kHoverNone)
        {
            g_hover = kHoverNone;
            InvalidateRect(h, nullptr, FALSE);
        }
        if (g_overlay) SetTimer(h, kOverlayTimer, kOverlayHideMs, nullptr);
        return 0;
    case WM_TIMER:
        if (wp == kOverlayTimer)
        {
            KillTimer(h, kOverlayTimer);
            g_overlay = false;
            InvalidateRect(h, nullptr, FALSE);
        }
        return 0;
    case WM_ERASEBKGND:
        return 1; // painted in full by WM_PAINT
    case WM_PAINT:
    {
        PAINTSTRUCT ps;
        HDC hdc = BeginPaint(h, &ps);
        RECT rc;
        GetClientRect(h, &rc);
        HDC mem = CreateCompatibleDC(hdc); // double-buffered: no flicker on updates
        HBITMAP bmp = CreateCompatibleBitmap(hdc, rc.right, rc.bottom);
        HGDIOBJ oldBmp = SelectObject(mem, bmp);
        HGDIOBJ oldFont = SelectObject(mem, g_font);
        FillSolid(mem, rc, kPanelBg);
        int unused;
        FlyoutLayout(mem, true, &unused);
        BitBlt(hdc, 0, 0, rc.right, rc.bottom, mem, 0, 0, SRCCOPY);
        SelectObject(mem, oldFont);
        SelectObject(mem, oldBmp);
        DeleteObject(bmp);
        DeleteDC(mem);
        EndPaint(h, &ps);
        return 0;
    }
    }
    return DefWindowProcW(h, msg, wp, lp);
}

// UI font (the system's) and its bold version, for the flyout.
static void CreateFonts()
{
    NONCLIENTMETRICSW ncm = { sizeof ncm };
    if (SystemParametersInfoW(SPI_GETNONCLIENTMETRICS, sizeof ncm, &ncm, 0))
    {
        g_font = CreateFontIndirectW(&ncm.lfMessageFont);
        LOGFONTW bold = ncm.lfMessageFont;
        bold.lfWeight = FW_BOLD;
        g_fontBold = CreateFontIndirectW(&bold);
    }
    if (!g_font) g_font = (HFONT)GetStockObject(DEFAULT_GUI_FONT);
    if (!g_fontBold) g_fontBold = g_font;
}

static void DeleteFonts()
{
    if (g_fontBold && g_fontBold != g_font) DeleteObject(g_fontBold);
    if (g_font) DeleteObject(g_font); // a no-op for the stock fallback font
    g_font = g_fontBold = nullptr;
}

// ===================================================================== tray

static const UINT WM_TRAY = WM_APP + 1;
static const UINT WM_FIRST_RUN = WM_APP + 2;
static UINT g_msgTaskbarCreated;
static NOTIFYICONDATAW g_nid;
static HICON g_icon;

static void AddTrayIcon()
{
    g_nid.cbSize = sizeof g_nid;
    g_nid.hWnd = g_wnd;
    g_nid.uID = 1;
    g_nid.uFlags = NIF_ICON | NIF_TIP | NIF_MESSAGE;
    g_nid.uCallbackMessage = WM_TRAY;
    g_nid.hIcon = g_icon;
    if (!g_nid.szTip[0]) wcscpy_s(g_nid.szTip, L"PerfTray");
    Shell_NotifyIconW(NIM_ADD, &g_nid);
}

static void Tick()
{
    Sample s = {};
    SamplerRead(s);
    double f[kBars];
    Fractions(s, g_settings, f);

    HICON old = g_icon;
    HICON icon = MakeIcon(f);
    if (icon)
    {
        g_icon = icon;
        g_nid.hIcon = icon;
    }
    FormatTooltip(s, g_nid.szTip, _countof(g_nid.szTip));
    g_nid.uFlags = NIF_ICON | NIF_TIP | NIF_MESSAGE;
    Shell_NotifyIconW(NIM_MODIFY, &g_nid);
    if (icon && old) DestroyIcon(old);

    g_last = s;
    if (IsWindowVisible(g_flyout)) // per-core data is only read while someone is looking
    {
        ReadCores();
        InvalidateRect(g_flyout, nullptr, FALSE);
    }
}

static void ShowMenu()
{
    HMENU m = CreatePopupMenu();
    AppendMenuW(m, MF_STRING, ID_SETTINGS, L"&Settings...");
    AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(m, MF_STRING, ID_EXIT, L"E&xit");
    SetMenuDefaultItem(m, ID_SETTINGS, FALSE);

    POINT pt;
    GetCursorPos(&pt);
    SetForegroundWindow(g_wnd); // so the menu closes when clicking elsewhere
    UINT cmd = (UINT)TrackPopupMenu(m, TPM_RIGHTBUTTON | TPM_RETURNCMD | TPM_NONOTIFY, pt.x, pt.y, 0, g_wnd, nullptr);
    PostMessageW(g_wnd, WM_NULL, 0, 0);
    DestroyMenu(m);

    if (cmd == ID_SETTINGS) ShowSettings();
    else if (cmd == ID_EXIT)
    {
        if (g_dlg) SendMessageW(g_dlg, WM_COMMAND, IDOK, 0); // saves, like any close
        DestroyWindow(g_wnd);
    }
}

static LRESULT CALLBACK WndProc(HWND h, UINT msg, WPARAM wp, LPARAM lp)
{
    if (msg == g_msgTaskbarCreated && g_msgTaskbarCreated) // Explorer restarted: add the icon again
    {
        AddTrayIcon();
        return 0;
    }
    switch (msg)
    {
    case WM_TIMER:
        Tick();
        return 0;
    case WM_TRAY: // hover keeps the system tooltip; click = flyout, right-click = menu
        if (LOWORD(lp) == WM_LBUTTONUP) ToggleFlyout();
        else if (LOWORD(lp) == WM_RBUTTONUP) ShowMenu();
        return 0;
    case WM_FIRST_RUN:
        ShowSettings(true);
        return 0;
    case WM_DESTROY:
        KillTimer(h, 1);
        Shell_NotifyIconW(NIM_DELETE, &g_nid);
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(h, msg, wp, lp);
}

// ===================================================================== self-test
// Headless check: a few readings into selftest.txt, plus the icon as enlarged BMPs
// (one copy on a dark tile, one on a light tile).

// 32-bpp top-down BMP of W*H pixels (0xAARRGGBB).
static bool WriteBmp(const wchar_t* dir, const wchar_t* name, const uint32_t* px, int W, int H)
{
    wchar_t path[MAX_PATH * 2];
    _snwprintf_s(path, _TRUNCATE, L"%s\\%s", dir, name);
    FILE* fp = nullptr;
    if (_wfopen_s(&fp, path, L"wb") != 0 || !fp) return false;
    BITMAPINFOHEADER bh = {};
    bh.biSize = sizeof bh;
    bh.biWidth = W;
    bh.biHeight = -H;
    bh.biPlanes = 1;
    bh.biBitCount = 32;
    bh.biCompression = BI_RGB;
    BITMAPFILEHEADER bf = {};
    bf.bfType = 0x4D42;
    bf.bfOffBits = sizeof bf + sizeof bh;
    bf.bfSize = bf.bfOffBits + (DWORD)W * H * 4;
    bool ok = fwrite(&bf, sizeof bf, 1, fp) == 1 && fwrite(&bh, sizeof bh, 1, fp) == 1 &&
              fwrite(px, 4, (size_t)W * H, fp) == (size_t)W * H;
    return (fclose(fp) == 0) && ok;
}

static bool WriteTiles(const wchar_t* dir, const wchar_t* name, const double f[kBars], int n, int zoom)
{
    uint32_t* src = static_cast<uint32_t*>(malloc((size_t)n * n * 4));
    if (!src) return false;
    Render(f, n, src);

    int tile = n * zoom, pad = zoom * 2, half = tile + 2 * pad, W = 2 * half, H = half;
    uint32_t* out = static_cast<uint32_t*>(malloc((size_t)W * H * 4));
    if (!out) { free(src); return false; }

    for (int y = 0; y < H; y++)
        for (int x = 0; x < W; x++)
        {
            int side = x / half;
            uint32_t bg = side ? 0xEEEEEE : 0x202020;
            uint32_t c = bg;
            int lx = x - side * half - pad, ly = y - pad;
            if (lx >= 0 && lx < tile && ly >= 0 && ly < tile)
            {
                uint32_t p = src[(ly / zoom) * n + lx / zoom];
                uint32_t a = p >> 24;
                c = 0;
                for (int sh = 0; sh <= 16; sh += 8)
                {
                    uint32_t s = (p >> sh) & 0xFF, b = (bg >> sh) & 0xFF;
                    c |= ((s * a + b * (255 - a) + 127) / 255) << sh;
                }
            }
            out[y * W + x] = 0xFF000000u | c;
        }

    bool ok = WriteBmp(dir, name, out, W, H);
    free(out);
    free(src);
    return ok;
}

// The flyout as it would look with the latest reading.
static bool WriteFlyout(const wchar_t* dir, const wchar_t* name)
{
    HDC sdc = GetDC(nullptr);
    HDC mem = CreateCompatibleDC(sdc);
    ReleaseDC(nullptr, sdc);
    HGDIOBJ oldFont = SelectObject(mem, g_font);
    int w = 0, h = FlyoutLayout(mem, false, &w);

    BITMAPINFO bi = {};
    bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bi.bmiHeader.biWidth = w;
    bi.bmiHeader.biHeight = -h;
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    bi.bmiHeader.biCompression = BI_RGB;
    uint32_t* bits = nullptr;
    HBITMAP bmp = CreateDIBSection(mem, &bi, DIB_RGB_COLORS, reinterpret_cast<void**>(&bits), nullptr, 0);
    bool ok = false;
    if (bmp)
    {
        HGDIOBJ oldBmp = SelectObject(mem, bmp);
        RECT rc = { 0, 0, w, h };
        FillSolid(mem, rc, kPanelBg);
        FlyoutLayout(mem, true, &w);
        GdiFlush();
        for (int i = 0; i < w * h; i++) bits[i] |= 0xFF000000u; // GDI leaves alpha at 0
        ok = WriteBmp(dir, name, bits, w, h);
        SelectObject(mem, oldBmp);
        DeleteObject(bmp);
    }
    SelectObject(mem, oldFont);
    DeleteDC(mem);
    return ok;
}

#ifndef PW_RENDERFULLCONTENT
#define PW_RENDERFULLCONTENT 0x00000002
#endif

// A window (moved off-screen beforehand) as a BMP.
static bool CaptureWindow(HWND d, const wchar_t* dir, const wchar_t* name)
{
    RECT r;
    GetWindowRect(d, &r);
    int w = r.right - r.left, h = r.bottom - r.top;

    HDC sdc = GetDC(nullptr);
    HDC mem = CreateCompatibleDC(sdc);
    ReleaseDC(nullptr, sdc);
    BITMAPINFO bi = {};
    bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bi.bmiHeader.biWidth = w;
    bi.bmiHeader.biHeight = -h;
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    bi.bmiHeader.biCompression = BI_RGB;
    uint32_t* bits = nullptr;
    HBITMAP bmp = CreateDIBSection(mem, &bi, DIB_RGB_COLORS, reinterpret_cast<void**>(&bits), nullptr, 0);
    bool ok = false;
    if (bmp)
    {
        HGDIOBJ old = SelectObject(mem, bmp);
        PrintWindow(d, mem, PW_RENDERFULLCONTENT);
        // Link controls (the About box's text) are left out of that: drawn again on top.
        struct Ctx { HDC dc; RECT win; } ctx = { mem, r };
        EnumChildWindows(d, [](HWND c, LPARAM p) -> BOOL {
            wchar_t cls[16];
            const Ctx* x = reinterpret_cast<const Ctx*>(p);
            if (IsWindowVisible(c) && GetClassNameW(c, cls, _countof(cls)) && !wcscmp(cls, L"SysLink"))
            {
                RECT cr;
                GetWindowRect(c, &cr);
                POINT old;
                SetViewportOrgEx(x->dc, cr.left - x->win.left, cr.top - x->win.top, &old);
                PrintWindow(c, x->dc, 0);
                SetViewportOrgEx(x->dc, old.x, old.y, nullptr);
            }
            return TRUE;
        }, reinterpret_cast<LPARAM>(&ctx));
        GdiFlush();
        for (int i = 0; i < w * h; i++) bits[i] |= 0xFF000000u;
        ok = WriteBmp(dir, name, bits, w, h);
        SelectObject(mem, old);
        DeleteObject(bmp);
    }
    DeleteDC(mem);
    return ok;
}

static void PumpMessages()
{
    for (int i = 0; i < 10; i++) // let the controls paint
    {
        MSG m;
        while (PeekMessageW(&m, nullptr, 0, 0, PM_REMOVE))
        {
            TranslateMessage(&m);
            DispatchMessageW(&m);
        }
        Sleep(30);
    }
}

// The settings dialog, opened off-screen and captured.
static bool WriteDialog(const wchar_t* dir, const wchar_t* name)
{
    HWND d = CreateDialogParamW(g_inst, MAKEINTRESOURCEW(IDD_SETTINGS), nullptr, SettingsProc, 0);
    if (!d) return false;
    SetWindowPos(d, nullptr, -32000, -32000, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_SHOWWINDOW);
    PumpMessages();
    bool ok = CaptureWindow(d, dir, name);
    DestroyWindow(d);
    g_dlg = nullptr;
    return ok;
}

// A made-up 6P+8E CPU (P-cores with two threads each), to check the P/E names.
static void FakeHybrid()
{
    g_hybrid = true;
    g_pCores = 6;
    g_eCores = 8;
    g_physCores = 14;
    g_threads = 20;
    g_coreCount = 0;
    for (int core = 0; core < 14; core++)
        for (int t = 0; t < (core < 6 ? 2 : 1); t++)
        {
            int i = g_coreCount++;
            g_coreGroup[i] = core;
            g_coreKind[i] = core < 6 ? 'P' : 'E';
            g_coreLabel[i] = i;
            g_cores[i] = (i * 37) % 100;
        }
}

static int SelfTest(const wchar_t* dir)
{
    SHCreateDirectoryExW(nullptr, dir, nullptr); // creates missing parent folders too
    ReadTopology();
    if (!SamplerInit()) return 1;

    Settings st; // defaults, like the .NET self-test
    static wchar_t text[4096];
    size_t used = 0;
    Sample s = {};
    for (int i = 0; i < 3; i++)
    {
        Sleep(1000);
        SamplerRead(s);
        wchar_t tip[128];
        FormatTooltip(s, tip, _countof(tip));
        int k = _snwprintf_s(text + used, _countof(text) - used, _TRUNCATE, L"--- sample %d\r\n%s\r\n", i + 1, tip);
        if (k > 0) used += (size_t)k;
    }
    int k = _snwprintf_s(text + used, _countof(text) - used, _TRUNCATE,
                         L"--- small icon size: %d\r\n--- topology: %d cores (%d P, %d E), %d threads\r\n",
                         GetSystemMetrics(SM_CXSMICON), g_physCores, g_pCores, g_eCores, g_threads);
    if (k > 0) used += (size_t)k;

    char utf8[8192];
    int bytes = WideCharToMultiByte(CP_UTF8, 0, text, (int)used, utf8, sizeof utf8, nullptr, nullptr);
    wchar_t path[MAX_PATH * 2];
    _snwprintf_s(path, _TRUNCATE, L"%s\\selftest.txt", dir);
    FILE* fp = nullptr;
    if (_wfopen_s(&fp, path, L"wb") == 0 && fp)
    {
        fwrite(utf8, 1, (size_t)(bytes > 0 ? bytes : 0), fp);
        fclose(fp);
    }

    double live[kBars];
    Fractions(s, st, live);
    // CPU, RAM, GPU, VRAM, Disk R (1 zone col), Disk W (past max), Net up (2 zone cols), Net down (full)
    const double demo[kBars] = { 0.25, 0.60, 0.10, 0.35, 0.85, 1.3, 0.94, 1.0 };
    WriteTiles(dir, L"icon-live-16.bmp", live, 16, 10);
    WriteTiles(dir, L"icon-demo-16.bmp", demo, 16, 10);
    WriteTiles(dir, L"icon-demo-20.bmp", demo, 20, 8);
    WriteTiles(dir, L"icon-demo-24.bmp", demo, 24, 7);

    CreateFonts();
    g_last = s;
    ReadCores();
    WriteFlyout(dir, L"flyout.bmp");
    g_pinned = g_onTop = true; // the title bar with both toggles on
    WriteFlyout(dir, L"flyout-pinned.bmp");
    g_compact = true;
    WriteFlyout(dir, L"flyout-compact.bmp");
    g_overlay = true; // the mouse over it
    g_hover = kHoverOnTop;
    WriteFlyout(dir, L"flyout-compact-hover.bmp");
    g_compact = g_overlay = false;
    g_hover = kHoverNone;
    WriteDialog(dir, L"settings.bmp");
    g_aboutShotDir = dir;
    ShowAbout(nullptr);
    FakeHybrid();
    WriteFlyout(dir, L"flyout-hybrid.bmp");
    DeleteFonts();

    long latest = 0;
    int r = FetchLatest(&latest);
    char line[96];
    int k2 = _snprintf_s(line, _TRUNCATE, "--- update check: %s, latest %ld.%ld.%ld, this %s\r\n",
                         r == 0 ? "up to date" : (r == 1 ? "newer available" : "failed"), latest >> 20,
                         (latest >> 10) & 0x3FF, latest & 0x3FF, PERFTRAY_VERSION);
    wchar_t path2[MAX_PATH * 2];
    _snwprintf_s(path2, _TRUNCATE, L"%s\\selftest.txt", dir);
    FILE* fa = nullptr;
    if (k2 > 0 && _wfopen_s(&fa, path2, L"ab") == 0 && fa)
    {
        fwrite(line, 1, (size_t)k2, fa);
        fclose(fa);
    }

    SamplerClose();
    return 0;
}

// ===================================================================== entry

int WINAPI wWinMain(HINSTANCE inst, HINSTANCE, PWSTR, int)
{
    g_inst = inst;

    int argc = 0;
    wchar_t** argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    if (argv && argc >= 3 && !wcscmp(argv[1], L"--selftest"))
    {
        int r = SelfTest(argv[2]);
        LocalFree(argv);
        return r;
    }
    if (argv) LocalFree(argv);

    // Same name as the .NET version: only one PerfTray runs at a time.
    SetLastError(0);
    HANDLE mutex = CreateMutexW(nullptr, TRUE, L"Local\\PerfTray.SingleInstance");
    if (GetLastError() == ERROR_ALREADY_EXISTS)
    {
        if (mutex) CloseHandle(mutex);
        return 0;
    }

    FindIni();
    MigrateRegistry();
    LoadSettings(g_settings);
    FollowAutoStart();
    ReadTopology();
    if (!SamplerInit())
    {
        MessageBoxW(nullptr, L"Could not open the performance counters.", L"PerfTray", MB_OK | MB_ICONERROR);
        return 1;
    }

    g_msgTaskbarCreated = RegisterWindowMessageW(L"TaskbarCreated");

    WNDCLASSEXW wc = { sizeof wc };
    wc.lpfnWndProc = WndProc;
    wc.hInstance = inst;
    wc.lpszClassName = L"PerfTrayWnd";
    RegisterClassExW(&wc);

    // Hidden, never shown: it only receives tray callbacks, the timer and TaskbarCreated.
    g_wnd = CreateWindowExW(0, wc.lpszClassName, L"PerfTray", WS_OVERLAPPED, 0, 0, 0, 0,
                            nullptr, nullptr, inst, nullptr);
    if (!g_wnd) return 1;

    // Flyout: owned by the hidden window, kept hidden until the icon is clicked.
    CreateFonts();
    LoadFlyoutState();

    WNDCLASSEXW fc = { sizeof fc };
    fc.lpfnWndProc = FlyoutProc;
    fc.hInstance = inst;
    fc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    fc.lpszClassName = L"PerfTrayFlyout";
    RegisterClassExW(&fc);
    g_flyout = CreateWindowExW(kFlyoutExStyle, fc.lpszClassName, L"PerfTray",
                               kFlyoutStyle, 0, 0, 0, 0, g_wnd, nullptr, inst, nullptr);

    const double idle[kBars] = {};
    g_icon = MakeIcon(idle);
    AddTrayIcon();
    SetTimer(g_wnd, 1, IntervalMs(g_settings), nullptr);

    // Start-up check: no saved settings yet -> open the settings once the message loop runs.
    if (!SettingsSaved()) PostMessageW(g_wnd, WM_FIRST_RUN, 0, 0);

    // A flyout that was pinned and open when PerfTray last exited comes back.
    if (g_pinned && g_flyoutWasOpen) ShowFlyout();

    MSG msg;
    while (GetMessageW(&msg, nullptr, 0, 0) > 0)
    {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }

    SamplerClose();
    if (g_icon) DestroyIcon(g_icon);
    if (g_bmColor) DeleteObject(g_bmColor);
    if (g_bmMask) DeleteObject(g_bmMask);
    DeleteFonts();
    if (mutex) CloseHandle(mutex);
    return 0;
}
