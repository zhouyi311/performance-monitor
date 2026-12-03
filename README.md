# PerfTray

A tiny Windows performance monitor that lives only in the system tray.
No window, no dashboard: the tray icon itself is the display.

- .NET Framework 4.8, which ships with Windows 10 and 11, so nothing to install
- One ~20 KB exe, about 28 MB of memory, updates once per second

## The icon

Eight horizontal bars, top to bottom, each 2 px tall at 100% scaling (16×16 icon):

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
100%, so they are measured against a maximum you set.

## Use

- **Hover** over the icon to see the exact numbers.
- **Double-click** to open the settings: network down, network up and
  disk maximums in MB/s. Defaults are 12.5 MB/s each way (100 Mbps)
  and 600 MB/s for disk (SATA III).
- **Right-click** for Settings and Exit.

Settings are saved to `%APPDATA%\PerfTray\settings.ini`.

On Windows 11, new tray icons start in the overflow (^) area. Drag the icon
onto the taskbar, or turn it on under Settings > Personalization > Taskbar >
Other system tray icons.

## Build

Needs the .NET SDK and the .NET Framework 4.8 targeting pack. Visual Studio
is not required.

```
dotnet build -c Release
```

Output: `bin\Release\net48\PerfTray.exe`

`PerfTray.exe --selftest <folder>` takes a few readings without showing
anything, then writes them to `selftest.txt`. It also saves enlarged PNG
previews of the icon to the same folder.
