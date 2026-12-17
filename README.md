# PerfTray

A tiny performance monitor that lives only in the Windows system tray or the
macOS menu bar. No window, no dashboard: the icon itself is the display.

| Idle | Under load |
|---|---|
| ![PerfTray idle](docs/tray-idle.png) | ![PerfTray under CPU, RAM and GPU load](docs/tray-load.png) |

The icon is the small square of coloured bars in the tray. The text above it
is the tooltip that appears when you hover over the icon.

Click the icon for a little more detail, including every CPU thread:

![PerfTray flyout](docs/flyout.png)

Or switch it to **Compact**: the same bars, without the text, at half the width.

![PerfTray compact flyout](docs/flyout-compact.png)

## Why

- **Takes up one tray icon.** No window, no widget, no gadget, and no taskbar
  button. Nothing sits on top of your other windows.
- **Always on.** Glance at the corner of the screen to see CPU, RAM, GPU,
  VRAM, disk and network, updated every second. Hover over the icon for exact
  numbers, or click it for per-thread CPU.
- **Very small and portable.** One 94 KB exe: unzip and run. No installer, no
  runtime to download, no services, no drivers, no admin rights.
- **Very light.** About 6 MB of memory and about 0.2% of one CPU core.
- **Plain.** Standard Windows controls in the system's own style, a few
  settings in one INI file, no telemetry and no automatic updates. It goes
  online only when you click **Check for updates** in its settings.

It is meant for the quick glance: is anything close to full right now? For
history, per-process detail or temperatures, open Task Manager, Resource
Monitor or a tool like HWiNFO when you need them.

## Download

Get `PerfTray-1.4.0-cpp-x64.zip` from
[Releases](https://github.com/zhouyi311/performance-monitor/releases), unzip
it anywhere and run `PerfTray.exe`. It needs Windows 10 or 11, 64-bit, and
nothing else. The first time it runs, the settings open by themselves, with
**Start with Windows** already ticked.

PerfTray is portable: there is no installer. It writes two things at most:
its settings file, `PerfTray.ini` (in `%APPDATA%\PerfTray`, or next to the exe
if you choose), and, if Start with Windows is ticked, one entry under
`HKCU\Software\Microsoft\Windows\CurrentVersion\Run`. **Remove settings...**
deletes both.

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

- **Hover** over the icon for the exact numbers.
- **Click** the icon for the flyout. It shows CPU with the number of cores and
  threads (`8C 16T`, or `6P+8E 20T` on CPUs with performance and efficiency
  cores), a bar for every thread, then RAM, GPU, VRAM, disk read and write,
  and network up and down. Thread bars are named by core and thread, counting
  from 0 like Windows does: `C0 T0` and `C0 T1` are the two threads of the
  first core. On CPUs with performance and efficiency cores the letter says
  which kind it is, and each kind counts on its own: `P0 T0` ... `P5 T1`, then
  `E0` ... `E7`, P-cores first. Thread bars are yellow-green, a shade apart
  from the CPU total. The flyout updates while it is open and closes when you click
  anywhere else, press Esc or click the icon again. While it is closed,
  per-thread data is not read at all.
- **Compact**, **On top** and **Pin**, in the flyout's title bar, are grey
  when off and white bold when on.
  - **Compact** shows only the bars: 4 px tall, no text, no frames, half the
    width. It has no title bar: the three toggles appear as icons over the
    top-right corner while the mouse is over the flyout, and go a second
    after it leaves. Switching keeps the flyout's top-left corner in place.
  - **Pin** keeps the flyout open when you click elsewhere and lets you drag
    it from anywhere to anywhere on the screen. A pinned flyout still closes
    with Esc or a click on the tray icon.
  - **On top** keeps a pinned flyout above other windows.

  PerfTray remembers the toggles and where you left the flyout, and a flyout
  that was pinned and open when PerfTray exited opens again the next time it
  starts.
- **Right-click** for Settings and Exit.

The settings:

- **Update every:** 0.5 to 10 seconds. Default 1.
- **Full scale:** the speeds in MB/s at which the network down, network up
  and disk read/write bars are full. The defaults are 12.5 MB/s each way for
  the network (100 Mbps) and 600 MB/s for the disk (SATA III).
- **Start with Windows** starts PerfTray when you sign in. It adds a
  `PerfTray` entry for your user under
  `HKCU\Software\Microsoft\Windows\CurrentVersion\Run`, which needs no admin
  rights and also appears in Task Manager under Startup apps. If you move the
  exe, run it once from the new place: on every start PerfTray checks the
  entry and points it at itself.
- **Keep settings next to PerfTray.exe** moves `PerfTray.ini` from
  `%APPDATA%\PerfTray` into the exe's folder, so the settings travel with it.
  If that folder can't be written to, such as `C:\Program Files`, the
  settings stay in AppData. PerfTray uses the file next to the exe whenever
  there is one, so you can also make it portable by putting an empty
  `PerfTray.ini` there yourself.

Below them:

- **Check for updates** asks GitHub for the latest release and shows the
  answer on the button: **Up to date**, **Check failed** (click to try again)
  or **Download 1.x.x**, which opens the release page in your browser:
  download the zip, exit PerfTray and replace the exe. PerfTray never checks
  by itself and never downloads anything.
- **Remove settings...** deletes the settings file and the Start with Windows
  entry, then exits. PerfTray starts with the default settings next time. To
  remove it completely, delete the exe afterwards.
- **About** shows the version, with links to
  [ez2run.com](https://ez2run.com) and this repository.

There is no Cancel: closing the settings in any way saves them.

The settings file has one `[PerfTray]` section with `UpdateSeconds`,
`NetDownMax`, `NetUpMax` and `DiskMax`, and the flyout's state as
`FlyoutPinned`, `FlyoutOnTop`, `FlyoutCompact`, `FlyoutOpen`, `FlyoutX` and
`FlyoutY`. If there are no saved settings, PerfTray treats the start as its
first run and opens the settings.

Versions up to 1.3.1 kept their settings in the registry under
`HKCU\Software\PerfTray`. The first time 1.4.0 starts, it moves them into
`PerfTray.ini` and deletes that key.

On Windows 11, new tray icons start in the overflow (^) area. Drag the icon
onto the taskbar, or turn it on under Settings > Personalization > Taskbar >
Other system tray icons.

## macOS

Get `PerfTray-1.4.0-mac.zip` from
[Releases](https://github.com/zhouyi311/performance-monitor/releases). It
needs macOS 13 or later and runs natively on Apple silicon and Intel Macs.
Unzip it and drag `PerfTray.app` into Applications.

The app is not notarized by Apple, so the first start is blocked once: open
it, click Done, then go to System Settings > Privacy & Security and click
**Open Anyway**. After that it opens normally.

It works like the Windows version, with the same bars, colours, flyout,
settings and first run. The differences:

- **The icon stands its bars up.** The menu bar is short but wide, so the
  eight bars are vertical, 2 pt wide and 18 pt tall (16 pt in all), in the same order from
  left to right. They fill from the bottom, and the warning zone is at the
  top.
- **Right-click or Control-click** for Settings and Quit.
- **Start at login** adds PerfTray to System Settings > General > Login Items.
  Move the app to Applications before you tick it.
- **VRAM:** Apple silicon has no separate video memory. The bar shows the
  memory the GPU is using, out of all the RAM.
- **Thread names** stay `C0`, `C1` ... on Apple silicon: macOS has no
  documented way to tell which thread runs on which kind of core. The CPU row
  shows the kinds as macOS names them: `8P+4E 12T` (performance and
  efficiency) up to M4, `4S+6E` or `6S+12P` (super, performance, efficiency)
  on M5 chips.
- **Settings** are saved in the app's preferences
  (`defaults read io.github.zhouyi311.PerfTray`) under the same names as in
  the Windows `PerfTray.ini`. A Mac app can't write inside its own bundle, so
  there is no option to keep them next to the app. **Remove Settings...**
  deletes them and the login item, then quits.

On MacBooks with a notch, menu bar icons that don't fit are hidden. Hold ⌘
and drag PerfTray toward the right of the menu bar to keep it visible.

## The .NET version

The repository also holds a .NET Framework 4.8 version in `dotnet/`. It is
frozen at 1.0.2: it has the icon, tooltip, settings and Start with Windows,
but not the flyout or the update interval. It uses about 35 MB of memory
against about 6 MB for the C++ version, because the .NET runtime, Windows
Forms and GDI+ load before PerfTray does anything. It is kept as a
reference that is easier to read and change. Its last build is in the
[1.0.2 release](https://github.com/zhouyi311/performance-monitor/releases/tag/v1.0.2).

Both versions share the same Start with Windows entry, and only one runs at a
time. The .NET version keeps its settings in the registry; the C++ version
moves them into `PerfTray.ini` the first time 1.4.0 or later starts.

## Build

Visual Studio's IDE is not needed.

**C++** (`cpp/`): needs Visual Studio or the Build Tools with the C++ x64
tools and a Windows SDK. Run:

```
cpp\build.cmd
```

Output: `cpp\build\PerfTray.exe`. The script finds Visual Studio with
`vswhere`. It links the VC runtime statically and the Universal CRT
dynamically, which ships with Windows 10 and 11, so no redistributable is
needed. [docs/compatibility.md](docs/compatibility.md) covers older Windows.

**.NET** (`dotnet/`): needs the .NET SDK and the .NET Framework 4.8
targeting pack. Run:

```
dotnet build dotnet\PerfTray.csproj -c Release
```

Output: `dotnet\bin\Release\net48\PerfTray.exe`

**macOS** (`mac/`): needs the Xcode command line tools; no Xcode project. Run:

```
sh mac/build.sh
```

Output: `mac/build/PerfTray.app` and `mac/build/PerfTray-mac.zip`, one
universal app for Apple silicon and Intel with an ad-hoc signature. GitHub
Actions builds it on every push that changes `mac/`
([.github/workflows/mac.yml](.github/workflows/mac.yml)) and runs its
self-test. [docs/mac-port.md](docs/mac-port.md) has notes on the port.

`PerfTray.exe --selftest <folder>` takes a few readings without showing
anything and writes them to `selftest.txt`, with enlarged previews of the
icon. The C++ version writes BMP files and also renders the flyout (full and
compact), the settings and the About box; the .NET version writes PNG files.
The macOS app takes the same option
(`PerfTray.app/Contents/MacOS/PerfTray --selftest <folder>`) and writes PNG
files of the same views.

The app icon, `assets\PerfTray.ico`, is a rounded letter P drawn with PerfTray's own
bars: the red at its right edge is the warning zone. `tools\make-icon.ps1`
regenerates it.

## License

[MIT](LICENSE)
