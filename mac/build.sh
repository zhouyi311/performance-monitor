#!/bin/sh
# Builds mac/build/PerfTray.app (Apple silicon + Intel) and mac/build/PerfTray-mac.zip.
# Needs the Xcode command line tools; no Xcode project. Run on macOS: sh mac/build.sh
set -eu
cd "$(dirname "$0")"

OUT=build
APP="$OUT/PerfTray.app"
rm -rf "$OUT"
mkdir -p "$APP/Contents/MacOS" "$APP/Contents/Resources"

clang++ -std=c++17 -fobjc-arc -O2 -Wall -Wextra -Wno-unused-parameter \
    -mmacosx-version-min=13.0 -arch arm64 -arch x86_64 \
    -framework Cocoa -framework IOKit -framework ServiceManagement \
    -o "$APP/Contents/MacOS/PerfTray" src/main.mm

cp Info.plist "$APP/Contents/Info.plist"

# App icon: the P from the Windows .ico, drawn by the app itself at every .icns size.
"$APP/Contents/MacOS/PerfTray" --make-iconset "$OUT/AppIcon.iconset"
iconutil -c icns -o "$APP/Contents/Resources/AppIcon.icns" "$OUT/AppIcon.iconset"

# Ad-hoc signature: required on Apple silicon. Not a Developer ID, so Gatekeeper asks once.
codesign --force --sign - "$APP"

ditto -c -k --keepParent "$APP" "$OUT/PerfTray-mac.zip"
ls -l "$APP/Contents/MacOS/PerfTray" "$OUT/PerfTray-mac.zip"
