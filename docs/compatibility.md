# Compatibility notes

Notes on which Windows versions PerfTray runs on, and what it would take to go
further back. Nothing here is planned; it is a record for if the need comes up.

## Current state (C++ version)

- **Target:** Windows 10 and 11, 64-bit. This is the only configuration that
  is built and tested.
- **Architecture:** x64 only.
- **C runtime:** "hybrid CRT". The VC runtime (`vcruntime`) is linked
  statically. The Universal CRT is linked dynamically
  (`/NODEFAULTLIB:libucrt.lib ucrt.lib` in `cpp/build.cmd`).
- **Imports:** only DLLs that ship with Windows 10 and 11: `pdh.dll`,
  `user32.dll`, `gdi32.dll`, `shell32.dll`, `advapi32.dll`, `kernel32.dll` and
  the `api-ms-win-crt-*.dll` API sets, which forward to the in-box
  `ucrtbase.dll`. No `vcruntime140.dll`, so no VC++ redistributable is needed.
  Check with `dumpbin /dependents cpp\build\PerfTray.exe`.

On Windows 10 and 11 x64 the exe runs as-is.

## Older Windows

| Windows | Starts? | Readings |
|---|---|---|
| 10, 11 (x64) | Yes | All |
| 8.1 (x64) | Only with the Universal CRT installed (KB2999226) | GPU and VRAM read 0 |
| 7 SP1 (x64) | Only with the Universal CRT installed (KB2999226) | GPU and VRAM read 0. CPU also reads 0 (see below) |
| Vista, XP, any 32-bit Windows | No | |

A counter that does not exist is not an error: `AddCounter` returns null and
the reading stays 0.

### Counters by Windows version

| Counter | Used for | Available from |
|---|---|---|
| `\Processor Information(*)\% Processor Utility` | CPU total and per core | Windows 8 |
| `\Processor Information(*)\% Processor Time` | (fallback, not used yet) | Windows 7 |
| `\GPU Engine(*)\Utilization Percentage` | GPU | Windows 10 1709 |
| `\GPU Adapter Memory(*)\Dedicated Usage` | VRAM used | Windows 10 1709 |
| `\Network Interface(*)\Bytes Sent/sec`, `Bytes Received/sec` | Network | Long-standing |
| `\PhysicalDisk(_Total)\Disk Read/Write Bytes/sec` | Disk | Long-standing |

`% Processor Utility` matches Task Manager on Windows 8 and later because it
accounts for boost clocks. `% Processor Time` is what Task Manager used on
Windows 7.

### APIs that set the floor

- `PdhAddEnglishCounterW`, `RegGetValueW`, `GetTickCount64`: Vista.
- `Shell_NotifyIconGetRect` (flyout position): Windows 7.

## If older Windows is ever needed

1. **No UCRT dependency.** Remove `/NODEFAULTLIB:libucrt.lib ucrt.lib` from
   `cpp/build.cmd`, which links the whole CRT statically. The exe grows from
   about 77 KB to about 250 KB, and memory use grows by about 0.2 MB. Then
   Windows 7 and 8.1 need no update. The cost is that the CRT no longer gets
   fixes through Windows Update, which matters little for a tool that has no
   network access and reads no outside input.
2. **CPU on Windows 7.** If adding `% Processor Utility` fails, add
   `% Processor Time` instead, for both the `_Total` and the `*` counters.
   This is about five lines in `SamplerInit()`.
3. **32-bit Windows.** Build a second exe with the x86 tools (`vcvars32.bat`).
   The code needs no changes.
4. **Check the toolset.** It has not been verified that executables from the
   current MSVC toolset (Visual Studio 2026) still run on Windows 7. Test in a
   Windows 7 VM before claiming support.

GPU and VRAM cannot be read on Windows before 10 1709 through PDH. Showing them
there would need vendor APIs (NVML, ADL), which is out of scope.

## .NET version

Frozen at 1.0.2. It needs .NET Framework 4.8, which ships with Windows 10
(1903 and later) and 11, and can be installed on Windows 7 SP1 and 8.1. It uses
the same counters, so it has the same CPU and GPU gaps on older Windows. It
does not have the flyout or the update-interval setting.
