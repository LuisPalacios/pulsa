#!/usr/bin/env bash
# Usage: bash scripts/package-macos.sh BUILD_DIR OUTPUT_DIR VERSION COMMIT
set -euo pipefail

if [[ $# != 4 || ! $3 =~ ^v[0-9]+\.[0-9]+\.[0-9]+$ || ! $4 =~ ^[0-9a-f]{40}$ ]]; then
    echo "usage: $0 BUILD_DIR OUTPUT_DIR VERSION COMMIT" >&2
    exit 2
fi
build=$1
out=$2

work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
app="$work/Pulsa.app"
helper=Contents/Helpers/pulsa-settings.app
cli=Contents/MacOS/pulsa
asset=pulsa-macos-arm64.zip

ditto "$build/src/tray/pulsa-tray.app" "$app"
mkdir -p "$app/Contents/Helpers" "$app/Contents/Resources"
ditto "$build/src/tray/pulsa-settings.app" "$app/$helper"
cp "$build/src/cli/pulsa" "$app/$cli"
cp LICENSE NOTICE "$app/Contents/Resources/"
plutil -insert PulsaBundledSettings -bool true "$app/Contents/Info.plist"

# Sign inside out so the outer seal covers the CLI and the complete settings bundle.
codesign --force --sign - "$app/$cli"
codesign --force --sign - "$app/$helper"
codesign --force --sign - "$app"
ditto -c -k --norsrc --keepParent "$app" "$work/$asset"
ditto -x -k "$work/$asset" "$work/extracted"
app="$work/extracted/Pulsa.app"
codesign --verify --deep --strict "$app"
for exe in "$app/$cli" "$app/Contents/MacOS/pulsa-tray" "$app/$helper/Contents/MacOS/pulsa-settings"; do
    [[ -x "$exe" && $(lipo -archs "$exe") == arm64 ]] || { echo "Expected arm64 executable: $exe" >&2; exit 1; }
    LC_ALL=C grep -aFq "Pulsa $3 $4" "$exe"
done
for file in LICENSE NOTICE; do
    cmp "$file" "$app/Contents/Resources/$file"
done
stamp=$("$app/$cli" --version)
[[ "$stamp" == "pulsa $3 (${4:0:7})" ]]
echo "$stamp"
for bundle in "$app" "$app/$helper"; do
    version=$(plutil -extract CFBundleShortVersionString raw -o - "$bundle/Contents/Info.plist")
    [[ $stamp == "pulsa v$version ("*")" ]] || { echo "Bundle and CLI versions differ" >&2; exit 1; }
done

bash tests/settings/check-macos.sh --package "$app"
mkdir -p "$out"
mv "$work/$asset" "$out/$asset"
