# PerfTray

A tiny Windows performance monitor that lives only in the system tray.
No window, no dashboard: the tray icon itself is the display.

| Idle | Under load |
|---|---|
| ![PerfTray idle](docs/tray-idle.png) | ![PerfTray under CPU, RAM and GPU load](docs/tray-load.png) |

The icon is the small square of coloured bars in the tray. The text above it
is the tooltip that appears when you hover over the icon.

## Why

- **Takes up one tray icon.** No window, no widget, no gadget, and no taskbar
  button. Nothing sits on top of your other windows.
- **Always on.** Glance at the corner of the screen to see CPU, RAM, GPU,
  VRAM, disk and network, updated every second. Hover over the icon for exact
  numbers.
- **Very small.** One exe of 20 to 46 KB. No installer, no runtime to
  download, no services, no drivers, no admin rights.
- **Very light.** The C++ version uses about 6 MB of memory and about 0.2% of
  one CPU core.
- **Plain.** Classic Windows controls, a 3-line settings file, and no
  network access, telemetry or updater.

## Download

Get the zip from [Releases](https://github.com/zhouyi311/performance-monitor/releases),
unzip it anywhere and run `PerfTray.exe`. To have it start with Windows, tick
**Start with Windows** in its settings.

There are two versions. They look and behave the same and share the same
settings file. Only one runs at a time.

| | C++ (recommended) | .NET |
|---|---|---|
| Zip | `PerfTray-1.0.0-cpp-x64.zip` | `PerfTray-1.0.0-dotnet.zip` |
| exe size | 46 KB | 20 KB |
| Memory (private) | about 6 MB | about 35 MB |
| CPU | about 0.2% of one core | about 0.2% of one core |
| Needs | Windows 10 or 11, 64-bit | .NET Framework 4.8 (included in Windows 10 and 11) |

Measured on a 16-thread machine with an RTX 3090.

### Which one?

Both versions read the same Windows performance counters once a second and
draw the same icon, so the numbers and the CPU cost are the same. The
differences:

- **Memory.** The C++ version is plain Win32 and loads nothing extra. The
  .NET version starts the .NET runtime, Windows Forms and GDI+, and that
  takes about 30 MB before PerfTray does anything. For something that runs
  all day, the C++ version is the better choice.
- **Dependencies.** The C++ exe uses only DLLs that come with Windows 10 and
  11. The .NET exe needs .NET Framework 4.8, which is also part of Windows 10
  and 11. Neither needs anything installed.
- **Changing the code.** The .NET version is C# and Windows Forms, which is
  easier to read and modify. The C++ version is one `main.cpp` of about 750
  lines plus a dialog resource.
- **Small details.** The .NET settings dialog uses spin boxes for the
  numbers. The C++ dialog uses plain text boxes. The self-test writes PNG
  previews in .NET and BMP previews in C++.

## The icon

Eight horizontal bars, top to bottom, each 2 px tall at 100% scaling
(16×16 icon). They grow from left to right.

| Row | Metric | Colour |
|---|---|---|
| 1 | CPU | green |
| 2 | RAM | dark green |
| 3 | GPU (3D engine) | orange |
| 4 | VRAM (dedicated) | dark orange |
| 5 | Disk read | purple |
| 6 | Disk write | dark purple |
| 7 | Network up | blue |
| 8 | Network down | dark blue |

The last three columns are a warning zone. The final column turns pure red,
and the two before it blend the bar's colour toward red, so a bar that is
nearly full is easy to spot.

CPU, RAM, GPU and VRAM are percentages. Disk and network have no natural
100%, so you set the speed at which their bars are full. A faster reading
simply keeps the bar full.

## Use

- **Hover** over the icon to see the exact numbers.
- **Double-click** to open the settings. Under "A bar is full at", enter
  the speeds in MB/s for network down, network up and disk read/write.
  The defaults are 12.5 MB/s each way for the network (100 Mbps) and
  600 MB/s for the disk (SATA III).
- **Start with Windows** in the same dialog starts PerfTray when you sign
  in. It adds a `PerfTray` entry for your user under
  `HKCU\Software\Microsoft\Windows\CurrentVersion\Run`, which needs no admin
  rights and also appears in Task Manager under Startup apps. If you move the
  exe, tick the box again so the entry points to the new location.
- **Right-click** for Settings and Exit.

Settings are saved to `%APPDATA%\PerfTray\settings.ini`.

On Windows 11, new tray icons start in the overflow (^) area. Drag the icon
onto the taskbar, or turn it on under Settings > Personalization > Taskbar >
Other system tray icons.

## Build

Visual Studio's IDE is not needed for either version.

**C++** (`cpp/`): needs Visual Studio or the Build Tools with the C++ x64
tools and a Windows SDK. Run:

```
cpp\build.cmd
```

Output: `cpp\build\PerfTray.exe`. The script finds Visual Studio with
`vswhere`. It links the VC runtime statically and the Universal CRT
dynamically, which ships with Windows 10 and 11, so no redistributable is
needed.

**.NET** (`dotnet/`): needs the .NET SDK and the .NET Framework 4.8
targeting pack. Run:

```
dotnet build dotnet\PerfTray.csproj -c Release
```

Output: `dotnet\bin\Release\net48\PerfTray.exe`

Both versions accept `PerfTray.exe --selftest <folder>`. It takes a few
readings without showing anything and writes them to `selftest.txt`. It also
saves enlarged previews of the icon to the same folder: BMP from the C++
version, PNG from the .NET version.

## License

[MIT](LICENSE)
