@echo off
rem Builds cpp\build\PerfTray.exe with the MSVC tools from any installed Visual Studio / Build Tools.
setlocal
set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
if not exist "%VSWHERE%" (echo vswhere.exe not found: install Visual Studio or the Build Tools with C++. & exit /b 1)
set "PERFTRAY_VS="
for /f "usebackq delims=" %%i in (`call "%VSWHERE%" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set "PERFTRAY_VS=%%i"
if not defined PERFTRAY_VS (echo No Visual Studio with the C++ x64 tools found. & exit /b 1)
rem vcvars looks for vswhere on PATH itself
set "PATH=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer;%PATH%"
call "%PERFTRAY_VS%\VC\Auxiliary\Build\vcvars64.bat" >nul || exit /b 1

cd /d "%~dp0"
if not exist build mkdir build

rem "Hybrid CRT": the VC runtime is linked statically, the Universal CRT dynamically
rem (ucrtbase.dll ships with Windows 10/11). Small exe, no VC++ redistributable needed.
rc /nologo /i ..\assets /fo build\PerfTray.res src\PerfTray.rc || exit /b 1
cl /nologo /utf-8 /O1 /MT /W4 /DNDEBUG /DUNICODE /D_UNICODE ^
   src\main.cpp build\PerfTray.res /Fo:build\ /Fe:build\PerfTray.exe ^
   /link /SUBSYSTEM:WINDOWS /MANIFEST:NO /OPT:REF /OPT:ICF ^
   /NODEFAULTLIB:libucrt.lib ucrt.lib || exit /b 1

echo Built %~dp0build\PerfTray.exe
