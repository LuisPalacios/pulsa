#!/usr/bin/env bash
# Builds the macOS settings prototype for Apple silicon: one clang command and a small bundle around it.
# No CMake and no Xcode project. The bundle is what lets LaunchServices start it, keep one copy of it
# and tell the tray prototype when it ends.
set -euo pipefail

here="$(cd "$(dirname "$0")" && pwd)"
app="$here/build/PulsaSettingsPrototype.app"
binary="$app/Contents/MacOS/pulsa-settings-prototype"

rm -rf "$here/build/PulsaSettingsPrototype.app"
mkdir -p "$app/Contents/MacOS"

# Apple's clang by path: another clang earlier on PATH would pick another SDK.
/usr/bin/clang++ -std=c++23 -O2 -Wall -Wextra -Wpedantic -Werror \
  -arch arm64 -mmacosx-version-min=14.0 -fobjc-arc \
  "$here/main.mm" -o "$binary" \
  -framework AppKit

cat > "$app/Contents/Info.plist" <<'PLIST'
<?xml version="1.0" encoding="UTF-8"?>
<!DOCTYPE plist PUBLIC "-//Apple//DTD PLIST 1.0//EN" "http://www.apple.com/DTDs/PropertyList-1.0.dtd">
<plist version="1.0">
<dict>
  <key>CFBundleIdentifier</key>
  <string>io.github.luispalacios.pulsa-settings-prototype</string>
  <key>CFBundleName</key>
  <string>Pulsa settings prototype</string>
  <key>CFBundleExecutable</key>
  <string>pulsa-settings-prototype</string>
  <key>CFBundlePackageType</key>
  <string>APPL</string>
  <key>CFBundleShortVersionString</key>
  <string>0.0.0</string>
  <key>LSMinimumSystemVersion</key>
  <string>14.0</string>
  <key>NSHighResolutionCapable</key>
  <true/>
</dict>
</plist>
PLIST

# Apple silicon runs no unsigned code. An ad-hoc signature is enough for a prototype.
codesign --force --sign - "$app" 2>/dev/null

echo "built $app"
lipo -archs "$binary"
