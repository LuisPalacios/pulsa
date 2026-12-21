#!/usr/bin/env bash
# I use a temporary key, a local release and an isolated home.
set -euo pipefail

src=$(cd "$(dirname "$0")" && pwd)/install.sh
host=$(uname -s)
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
export HOME="$tmp/test home" XDG_CONFIG_HOME="$tmp/test config" FIXTURE="$tmp"
unset SSH_AUTH_SOCK
mkdir "$tmp/bin" "$tmp/files" "$HOME"
cd "$tmp"
ssh-keygen -q -t ed25519 -N '' -f key
pub=$(awk '{print $1, $2}' key.pub)
sed "s|^TRUSTED_KEY=.*|TRUSTED_KEY='$pub'|;s|^system_apps=.*|system_apps=\"\$HOME/Shared Apps\"|" "$src" >install.sh
grep -Fxq "system_apps=\"\$HOME/Shared Apps\"" install.sh

for name in pulsa pulsa-tray pulsa-settings; do
    printf '#!/bin/sh\necho fixture\n' >"files/$name"
    chmod +x "files/$name"
done
# A native stand-in gives /proc and ps the actual executable rather than the shell.
# I keep all its files under the temporary home. Removing the fixture ends it too.
live=false
if [[ "$host" == Linux || "$host" == Darwin ]] && command -v cc >/dev/null; then
    live=true
    cc -x c - -o files/pulsa-tray <<'EOF'
#include <stdio.h>
#include <stdlib.h>
#include <signal.h>
#include <unistd.h>
static void quit(int sig) { (void)sig; _exit(0); }
int main(void) {
    signal(SIGTERM, quit);
    if (chdir(getenv("FIXTURE"))) return 1;
    FILE *f = fopen("starts", "a");
    if (!f) return 1;
    fprintf(f, "%d\n", (int)getpid());
    fclose(f);
    for (int i = 0; i < 600 && access("starts", F_OK) == 0; i++) usleep(100000);
    return 0;
}
EOF
    cp files/pulsa-tray files/pulsa-settings
fi
printf '[Desktop Entry]\nExec=pulsa-tray\nIcon=pulsa\n' >files/pulsa.desktop
echo icon >files/pulsa.svg
asset=pulsa-linux-x86_64.tar.gz
tar -czf "$asset" -C files .
export REAL_TAR
REAL_TAR=$(command -v tar)
cat >bin/tar <<'EOF'
#!/usr/bin/env bash
touch "$FIXTURE/extracted"
exec "$REAL_TAR" "$@"
EOF
cat >bin/curl <<'EOF'
#!/usr/bin/env bash
set -eu
while [[ "$1" != -o ]]; do shift; done
case "${!#}" in
    https://github.com/LuisPalacios/pulsa/releases/latest)
        echo 'https://github.com/LuisPalacios/pulsa/releases/tag/v1.2.3' ;;
    https://github.com/LuisPalacios/pulsa/releases/download/*)
        url=${!#}
        cp "$FIXTURE/${url##*/}" "$2" ;;
    *) exit 1 ;;
esac
EOF
printf '#!/bin/sh\necho Linux x86_64\n' >bin/uname
printf '#!/bin/sh\necho "libgtk-4.so.1 => not found"\n' >bin/ldd
if ! command -v sha256sum >/dev/null; then
    printf '#!/bin/sh\nexec shasum -a 256 "$@"\n' >bin/sha256sum
fi
chmod +x bin/*
export PATH="$tmp/bin:$PATH"

sign() {
    { printf 'pulsa %s\n' "${1:-v1.2.3}"; cat checksums.sha256; } |
        ssh-keygen -Y sign -q -n pulsa-release -f key >checksums.sha256.sig
}

# I mirror unchecking the box in Settings, then rerun the same installer.
receipt="$HOME/.local/share/pulsa/install.sha256"
disable_startup() {
    grep -q '  autostart$' "$receipt"
    rm "$1"
    sed '/  autostart$/d' "$receipt" >without-startup
    mv without-startup "$receipt"
    bash install.sh >log 2>&1 || { cat log; exit 1; }
    [[ ! -e "$1" ]]
}

refuse() {
    rm -f extracted
    if bash install.sh "$@" >log 2>&1; then echo "Unexpected success: $*"; exit 1; fi
    [[ ! -e extracted ]] || { echo 'Extracted before verifying'; exit 1; }
}

checksum() { printf '%s  %s\n' "$(sha256sum <"$asset" | awk '{print $1}')" "$asset" >checksums.sha256; }

wait_starts() {
    local i
    for ((i = 0; i < 50; i++)); do
        if [[ -f starts && $(wc -l <starts) -eq "$1" ]]; then return; fi
        sleep 0.1
    done
    echo "Expected $1 process starts"
    exit 1
}

check_running() {
    rm -f starts
    "$1" --config-dir "$tmp" &
    local custom=$!
    wait_starts 1
    if bash install.sh --uninstall >log 2>&1; then echo 'Removed a custom tray'; exit 1; fi
    grep -q 'custom options' log
    kill -TERM "$custom"
    wait "$custom" || true
    "$2" &
    local settings=$!
    wait_starts 2
    if bash install.sh --uninstall >log 2>&1; then echo 'Removed open Settings'; exit 1; fi
    grep -q 'close Pulsa Settings' log
    kill -TERM "$settings"
    wait "$settings" || true
    "$1" &
    original=$!
    wait_starts 3
    bash install.sh >log 2>&1 || { cat log; exit 1; }
    refuse --version v1.2.4
    kill -0 "$original"  # Same bytes and an invalid signature both leave it running.
}

checksum
refuse --version v1.2.3
sign
refuse --version v1.2.4
refuse --version 'v1.2.3/../x'
cp checksums.sha256 good
cat good >>checksums.sha256
sign
refuse
mv good checksums.sha256
sign
cp "$asset" good
echo corrupt >>"$asset"
refuse
mv good "$asset"

bash install.sh >log 2>&1 || { cat log; exit 1; }
grep -q 'GTK 4' log
bin="$HOME/.local/bin"
desktop="$HOME/.local/share/applications/pulsa.desktop"
startup="$XDG_CONFIG_HOME/autostart/pulsa.desktop"
[[ -f "$HOME/.local/share/icons/hicolor/scalable/apps/pulsa.svg" ]]
cmp "$desktop" "$startup"
grep -Fxq "Exec=\"$bin/pulsa-tray\"" "$desktop"
for name in pulsa pulsa-tray pulsa-settings; do cmp "$bin/$name" "files/$name"; done
if $live && [[ "$host" == Linux ]]; then check_running "$bin/pulsa-tray" "$bin/pulsa-settings"; fi
disable_startup "$startup"

# Fail late in an update and make sure all old programs remain usable.
cp files/pulsa old
echo 'echo updated' >>files/pulsa
"$REAL_TAR" -czf "$asset" -C files .
checksum
sign
touch "$tmp/blocked"
if XDG_CONFIG_HOME="$tmp/blocked" bash install.sh --autostart >log 2>&1; then echo 'Expected startup write failure'; exit 1; fi
cmp "$bin/pulsa" old
if $live && [[ "$host" == Linux ]]; then
    wait_starts 4
    grep -q 'Restarted Pulsa' log
fi
sign v1.2.4
bash install.sh --version v1.2.4 >log 2>&1 || { cat log; exit 1; }
if $live && [[ "$host" == Linux ]]; then wait_starts 5; fi
cmp "$bin/pulsa" files/pulsa
[[ ! -e "$startup" ]]
sign
bash install.sh --autostart >log 2>&1 || { cat log; exit 1; }
cmp "$desktop" "$startup"
rm "$startup"
ln -s "$desktop" "$startup"
if [[ -L "$startup" ]]; then refuse; fi
rm "$startup"
bash install.sh >log 2>&1 || { cat log; exit 1; }
[[ ! -e "$startup" ]]
if grep -q '  autostart$' "$HOME/.local/share/pulsa/install.sha256"; then exit 1; fi
bash install.sh --autostart >log 2>&1 || { cat log; exit 1; }
cmp "$desktop" "$startup"
echo unrelated >"$bin/pulsa"
refuse --uninstall
refuse
grep -qx unrelated "$bin/pulsa"
cp files/pulsa "$bin/pulsa"
bash install.sh --uninstall
[[ ! -e "$bin/pulsa" && ! -e "$desktop" && ! -e "$startup" ]]

if [[ "$host" == Darwin ]]; then
    # I use real ditto and plutil with a stand-in bundle. The packaging test
    # checks the actual app's signature and launches its settings program.
    printf '#!/bin/sh\necho Darwin arm64\n' >bin/uname
    printf '#!/bin/sh\nexit 0\n' >bin/codesign
    cat >bin/open <<'EOF'
#!/bin/sh
test "$1" = -g || exit 1
"$2/Contents/MacOS/pulsa-tray" </dev/null >/dev/null 2>&1 &
EOF
    chmod +x bin/codesign bin/open
    asset=pulsa-macos-arm64.zip
    helper=Pulsa.app/Contents/Helpers/pulsa-settings.app/Contents/MacOS
    mkdir -p Pulsa.app/Contents/MacOS "$helper"
    cp files/pulsa files/pulsa-tray Pulsa.app/Contents/MacOS/
    cp files/pulsa-settings "$helper/"
    ditto -c -k --norsrc --keepParent Pulsa.app "$asset"
    shasum -a 256 "$asset" >checksums.sha256
    sign
    for folder in "$HOME/Applications" "$HOME/Shared Apps"; do
        mkdir -p "$folder"
        bash install.sh
        plist="$HOME/Library/LaunchAgents/io.github.luispalacios.pulsa.plist"
        [[ $(plutil -extract ProgramArguments.1 raw -o - "$plist") == "$folder/Pulsa.app" ]]
        [[ $(readlink "$bin/pulsa") == "$folder/Pulsa.app/Contents/MacOS/pulsa" ]]
        if [[ "$folder" == "$HOME/Shared Apps" ]]; then disable_startup "$plist"; fi
        if $live; then
            check_running "$folder/Pulsa.app/Contents/MacOS/pulsa-tray" "$folder/$helper/pulsa-settings"
        fi
        echo 'echo changed' >>Pulsa.app/Contents/MacOS/pulsa
        ditto -c -k --norsrc --keepParent Pulsa.app "$asset"
        shasum -a 256 "$asset" >checksums.sha256
        sign v1.2.4
        bash install.sh --version v1.2.4
        if $live; then wait_starts 4; fi
        sign
        if [[ "$folder" == "$HOME/Applications" ]]; then rm "$plist"; fi
        [[ ! -e "$plist" ]]
        bash install.sh >log 2>&1 || { cat log; exit 1; }
        [[ ! -e "$plist" ]]
        bash install.sh --uninstall
        [[ ! -L "$bin/pulsa" && ! -e "$folder/Pulsa.app" && ! -e "$plist" ]]
    done
fi
echo 'install: all cases pass'
