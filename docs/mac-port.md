# macOS port notes

How PerfTray maps onto macOS. Built on GitHub's macOS runners; tested on a
real Mac.

## What it would look like

- A menu bar item instead of a tray icon. Click it for the same dark flyout,
  drawn by hand as on Windows, with Pin and On top.
- **Vertical bars instead of horizontal ones.** The menu bar has a fixed
  height (22 pt, about 24 pt on MacBooks with a notch) but a free width. Eight
  bars of about 3 pt side by side, with gaps, come to roughly 30 pt wide and
  use the full height, which gives each bar more length than the 16 px of the
  Windows icon. Same order and colours: CPU, RAM, GPU, VRAM, disk read and
  write, network up and down, with the warning zone at the top end.
- Keep it narrow: on MacBooks with a notch, menu bar items that don't fit
  are hidden behind the notch.

## Windows to macOS

| Part | Windows (now) | macOS |
|---|---|---|
| Icon | Tray, `Shell_NotifyIcon` | Menu bar, `NSStatusItem`, image updated each tick |
| CPU, total and per core | PDH `% Processor Utility` | `host_processor_info`: tick counts per core, difference between two readings |
| Cores and threads, P/E | `GetLogicalProcessorInformationEx` | `sysctl` `hw.physicalcpu`, `hw.logicalcpu`; Apple Silicon core kinds from `hw.perflevelN.name` / `.physicalcpu` (counts only: no documented per-thread kind, so threads stay C0, C1 ...) |
| RAM | `GlobalMemoryStatusEx` | `host_statistics64` (`vm_statistics64`) and `hw.memsize` |
| GPU | PDH `GPU Engine` | IOKit `IOAccelerator` → `PerformanceStatistics` → device utilization. Not a documented API, but widely used |
| VRAM | PDH `GPU Adapter Memory` | IOAccelerator `PerformanceStatistics`: `In use system memory` (or `vramUsedBytes`). Total from `VRAM,totalMB`; Apple Silicon has unified memory, so the GPU's memory in use is measured against all of the RAM |
| Disk read and write | PDH `PhysicalDisk` | IOKit `IOBlockStorageDriver` statistics, bytes read and written, difference between readings |
| Network up and down | PDH `Network Interface` | `sysctl` `NET_RT_IFLIST2` for 64-bit byte counters. `getifaddrs` gives 32-bit counters that wrap |
| Flyout | Win32 popup window, GDI | `NSPanel`, CoreGraphics. Pin = floating panel level |
| Settings | `PerfTray.ini` in `%APPDATA%\PerfTray` or next to the exe | `NSUserDefaults` |
| Start at login | `HKCU\...\Run` | `SMAppService` login item (macOS 13 and later) |

## Code layout

Released with 1.2.0: `mac/src/main.mm`, one Objective-C++ file like
`cpp/src/main.cpp` on Windows.

- **Objective-C++, not Swift.** The system interfaces (`host_processor_info`,
  `sysctl`, IOKit) are C, and the pure parts of the Windows version (`Blend`,
  `Fractions`, the colours, the flyout layout numbers) carry over as they are.
- **Copied, not shared.** The Windows source is left untouched; a shared
  header can come later if both versions stay alike.
- **Build** with `mac/build.sh`: `clang++` for arm64 and x86_64 in one go, the
  `.app` folder put together by hand, an ad-hoc signature, a zip. No Xcode
  project. The GitHub Actions workflow `.github/workflows/mac.yml` runs it on a
  macOS runner, then `--selftest`, and uploads the zip and the self-test
  output (readings, icon and flyout PNGs).

## macOS-specific work

- **Signing and notarization.** Without them Gatekeeper blocks the app and
  users have to right-click > Open. Proper signing needs an Apple Developer
  account (99 USD a year).
- **Universal binary** for Apple Silicon and Intel.
- **Menu bar image:** colour, not a template image, since the colours carry
  meaning. Check it on light and dark menu bars.
