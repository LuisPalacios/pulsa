#!/usr/bin/env bash
# Install Pulsa from a signed release, or remove only files I installed.
set -euo pipefail

TRUSTED_KEY='ssh-ed25519 AAAAC3NzaC1lZDI1NTE5AAAAIBNmJEAj33/oXqXX/fA6C8JvQk1ju0Jb5qD7K99qo2pK'
releases=https://github.com/LuisPalacios/pulsa/releases
usage='Usage: install.sh [--version vX.Y.Z] [--autostart] | --uninstall'
die() { printf 'pulsa: %s\n' "$*" >&2; exit 1; }

tag=
autostart=false
uninstall=false
while (($#)); do
    case "$1" in
        --version) [[ $# -ge 2 && -n "$2" ]] || die "$usage"; tag=$2; shift ;;
        --autostart) autostart=true ;;
        --uninstall) uninstall=true ;;
        -h|--help) echo "$usage"; exit 0 ;;
        *) die "$usage" ;;
    esac
    shift
done
[[ "$uninstall" == false || ( "$autostart" == false && -z "$tag" ) ]] || die "$usage"
[[ "$HOME" == /* && "$HOME" != / ]] || die 'HOME must be an absolute home directory'

bin="$HOME/.local/bin"
share="$HOME/.local/share"
receipt="$share/pulsa/install.sha256"
system_apps=/Applications
case "$(uname -sm)" in
    "Linux x86_64")
        asset=pulsa-linux-x86_64.tar.gz
        tray="$bin/pulsa-tray"
        settings="$bin/pulsa-settings"
        startup="${XDG_CONFIG_HOME:-$HOME/.config}/autostart/pulsa.desktop"
        [[ "$startup" == /* ]] || die 'XDG_CONFIG_HOME must be absolute'
        desktop="$share/applications/pulsa.desktop"
        icon="$share/icons/hicolor/scalable/apps/pulsa.svg"
        hash=(sha256sum)
        ;;
    "Darwin arm64")
        asset=pulsa-macos-arm64.zip
        startup="$HOME/Library/LaunchAgents/io.github.luispalacios.pulsa.plist"
        app="$HOME/Applications/Pulsa.app"
        if [[ -f "$receipt" ]]; then
            if grep -qx 'system-app' "$receipt"; then app="$system_apps/Pulsa.app"; fi
        elif [[ -w "$system_apps" && ! -e "$system_apps/Pulsa.app" ]]; then
            app="$system_apps/Pulsa.app"
        fi
        tray="$app/Contents/MacOS/pulsa-tray"
        settings="$app/Contents/Helpers/pulsa-settings.app/Contents/MacOS/pulsa-settings"
        hash=(shasum -a 256)
        ;;
    *) die 'Supported systems are Linux x86_64 and macOS on Apple silicon' ;;
esac

digest() { "${hash[@]}" <"$1" | awk '{print $1}'; }

# I check every destination before making the first change. The receipt only
# supplies hashes. It cannot supply arbitrary paths to install or remove.
check_file() {
    [[ -e "$1" || -L "$1" ]] || return 0
    if [[ ! -f "$1" || -L "$1" || ! -f "$receipt" ]] ||
        ! grep -Fqx "$(digest "$1")  $2" "$receipt"; then
        die "refusing to replace or remove $1"
    fi
}

if [[ -L "$receipt" || ( -e "$receipt" && ! -f "$receipt" ) ]]; then die "unexpected $receipt"; fi
initial_receipt=
if [[ -f "$receipt" ]]; then
    initial_receipt=$(digest "$receipt")
    # A missing entry means startup was disabled outside Pulsa.
    if [[ -e "$startup" || -L "$startup" ]] && grep -q '  autostart$' "$receipt"; then autostart=true; fi
elif ! $uninstall; then
    # I enable startup only on a fresh install. Updates honor the user's choice.
    autostart=true
fi
if $autostart; then check_file "$startup" autostart; fi
if [[ "$asset" == *.zip ]]; then
    if [[ -e "$app" || -L "$app" ]]; then
        [[ -d "$app" && ! -L "$app" && -x "$app/Contents/MacOS/pulsa-tray" ]] || die "unexpected $app"
        check_file "$app/Contents/MacOS/pulsa-tray" pulsa-tray
        codesign --verify --deep --strict "$app"
    fi
    if [[ -e "$bin/pulsa" || -L "$bin/pulsa" ]]; then
        [[ -f "$receipt" && -L "$bin/pulsa" && "$(readlink "$bin/pulsa")" == "$app/Contents/MacOS/pulsa" ]] ||
            die "unexpected $bin/pulsa"
    fi
else
    for name in pulsa pulsa-tray pulsa-settings; do check_file "$bin/$name" "$name"; done
    check_file "$desktop" pulsa.desktop
    check_file "$icon" pulsa.svg
fi

# I check the executable itself. A process name alone can match another installation.
running() {
    local pid proc
    [[ -f "$1" ]] || return 0
    if [[ "$asset" == *.zip ]]; then
        for pid in $(pgrep -u "$UID" -x "${1##*/}"); do
            if [[ $(ps -ww -p "$pid" -o comm=) -ef "$1" ]]; then echo "$pid"; fi
        done
    else
        for proc in /proc/[0-9]*; do
            if [[ -O "$proc" && "$proc/exe" -ef "$1" ]]; then echo "${proc##*/}"; fi
        done
    fi
}

restart=false
stop_running() {
    local pid args i
    [[ -z "$(running "$settings")" ]] || die 'Save your changes, close Pulsa Settings and try again.'
    pid=$(running "$tray")
    [[ -n "$pid" ]] || return 0
    [[ "$pid" =~ ^[0-9]+$ ]] || die 'Quit all running Pulsa trays and try again.'
    if [[ "$asset" == *.zip ]]; then
        args=$(ps -ww -p "$pid" -o args=)
    else
        args=$(tr '\0' ' ' <"/proc/$pid/cmdline")
    fi
    [[ "$args" != *' --config-dir '* && "$args" != *' --trace '* ]] ||
        die 'Quit Pulsa first so you can restart it with your custom options.'
    check_file "$tray" pulsa-tray
    [[ $(running "$tray") == "$pid" ]] || die 'Pulsa changed during the update. Try again.'
    kill -TERM "$pid" || die 'Could not ask Pulsa to quit.'
    for ((i = 0; i < 50; i++)); do
        if [[ -z "$(running "$tray")" ]]; then
            restart=true
            return 0
        fi
        sleep 0.1
    done
    die 'Pulsa did not quit. Close it and try again.'
}

if $uninstall; then
    if [[ ! -f "$receipt" ]]; then echo 'No Pulsa installation found'; exit 0; fi
    stop_running
    if $autostart; then rm -f "$startup"; fi
    if [[ "$asset" == *.zip ]]; then
        rm -rf "$app"
        rm -f "$bin/pulsa"
    else
        rm -f "$bin/pulsa" "$bin/pulsa-tray" "$bin/pulsa-settings" "$desktop" "$icon"
    fi
    rm -f "$receipt"
    echo 'Removed Pulsa. Configuration kept.'
    exit 0
fi

[[ "$TRUSTED_KEY" == 'ssh-ed25519 '* ]] || die 'No trusted release key configured'
tmp=$(mktemp -d)
# Keep a backup beside each destination until the last move succeeds.
count=0
complete=false
cleanup() {
    local dest dir
    while ((count > 0)); do
        dest=${targets[count]}
        dir=${staging[count]}
        if ! $complete; then
            if [[ ! -e "$dir/new" && ! -L "$dir/new" ]]; then mv "$dest" "$dir/new"; fi
            if [[ -e "$dir/old" || -L "$dir/old" ]]; then mv "$dir/old" "$dest"; fi
        fi
        rm -rf "$dir"
        count=$((count - 1))
    done
    rm -rf "$tmp"
    # At this point either the new installation or the restored one is complete.
    if $restart; then
        if [[ "$asset" == *.zip ]]; then
            open -g "$app" || die 'Open Pulsa manually to restart the tray.'
        else
            nohup "$tray" </dev/null >/dev/null 2>&1 &
            local child=$!
            sleep 0.2
            kill -0 "$child" 2>/dev/null || die 'Open Pulsa manually to restart the tray.'
        fi
        echo 'Restarted Pulsa.'
    fi
}
trap cleanup EXIT
fetch() { curl -q -fsSL --proto '=https' --proto-redir '=https' "$@"; }
if [[ -z "$tag" ]]; then
    latest=$(fetch -o /dev/null -w '%{url_effective}' "$releases/latest")
    tag=${latest#"$releases/tag/"}
fi
[[ "$tag" =~ ^v[0-9]+\.[0-9]+\.[0-9]+$ ]] || die 'Expected a version like v1.2.3'
url="$releases/download/$tag"
printf 'pulsa-release namespaces="pulsa-release" %s\n' "$TRUSTED_KEY" >"$tmp/signers"
fetch -o "$tmp/sums" "$url/checksums.sha256"
fetch -o "$tmp/sig" "$url/checksums.sha256.sig"
{ printf 'pulsa %s\n' "$tag"; cat "$tmp/sums"; } |
    ssh-keygen -Y verify -f "$tmp/signers" -I pulsa-release -n pulsa-release -s "$tmp/sig" ||
    die 'Release signature verification failed'
expected=$(awk -v file="$asset" 'substr($0,65) == "  " file {print substr($0,1,64)}' "$tmp/sums")
[[ "$expected" =~ ^[a-f0-9]{64}$ ]] || die "Missing or ambiguous checksum for $asset"
fetch -o "$tmp/$asset" "$url/$asset"
[[ "$(digest "$tmp/$asset")" == "$expected" ]] || die "Checksum failed for $asset"
if [[ -n "$initial_receipt" || -e "$receipt" ]]; then
    [[ -f "$receipt" && ! -L "$receipt" && "$(digest "$receipt")" == "$initial_receipt" ]] ||
        die 'Installation or login preferences changed during download. Try again.'
fi

replace() {
    local dir
    mkdir -p "$(dirname "$2")"
    dir=$(mktemp -d "$2.XXXXXX")
    if ! mv "$1" "$dir/new"; then rm -rf "$dir"; die "Cannot stage $2"; fi
    count=$((count + 1))
    targets[count]=$2
    staging[count]=$dir
    if [[ -e "$2" || -L "$2" ]]; then mv "$2" "$dir/old"; fi
    mv "$dir/new" "$2"
}

put() {
    chmod "$3" "$1"
    digest_value=$(digest "$1")
    printf '%s  %s\n' "$digest_value" "$4" >>"$tmp/receipt"
    replace "$1" "$2"
}

mkdir -p "$bin" "$(dirname "$receipt")"
if [[ "$asset" == *.zip ]]; then
    if xattr -p com.apple.quarantine "$tmp/$asset" >/dev/null 2>&1; then
        xattr -d com.apple.quarantine "$tmp/$asset"
    fi
    ditto -x -k "$tmp/$asset" "$tmp/unpacked"
    bundle="$tmp/unpacked/Pulsa.app"
    codesign --verify --deep --strict "$bundle"
    for program in MacOS/pulsa MacOS/pulsa-tray Helpers/pulsa-settings.app/Contents/MacOS/pulsa-settings; do
        [[ -x "$bundle/Contents/$program" ]] || die 'Incomplete Pulsa.app'
    done
    if [[ ! -d "$app" ]] || ! diff -qr "$bundle" "$app" >/dev/null; then
        stop_running
        replace "$bundle" "$app"
    fi
    ln -s "$app/Contents/MacOS/pulsa" "$tmp/pulsa"
    replace "$tmp/pulsa" "$bin/pulsa"
    tray_hash=$(digest "$app/Contents/MacOS/pulsa-tray")
    printf '%s  pulsa-tray\n' "$tray_hash" >"$tmp/receipt"
    if [[ "$app" == "$system_apps/Pulsa.app" ]]; then echo system-app >>"$tmp/receipt"; fi
    if $autostart; then
        plist="$tmp/start.plist"
        plutil -create xml1 "$plist"
        plutil -insert Label -string io.github.luispalacios.pulsa "$plist"
        plutil -insert ProgramArguments -array "$plist"
        plutil -insert ProgramArguments.0 -string /usr/bin/open "$plist"
        plutil -insert ProgramArguments.1 -string "$app" "$plist"
        plutil -insert RunAtLoad -bool true "$plist"
        put "$plist" "$startup" 644 autostart
    fi
    location=$app
else
    mkdir "$tmp/unpacked"
    tar -xzf "$tmp/$asset" -C "$tmp/unpacked"
    for name in pulsa pulsa-tray pulsa-settings pulsa.desktop pulsa.svg; do
        [[ -f "$tmp/unpacked/$name" && ! -L "$tmp/unpacked/$name" ]] || die "Missing $name"
    done
    # The desktop session may not inherit the shell's PATH.
    [[ "$bin" != *$'\n'* && "$bin" != *$'\r'* ]] || die 'Invalid home directory for the desktop entry'
    escaped=$(printf '%s\n' "$bin/pulsa-tray" | sed 's/\\/\\\\\\\\/g; s/["`$]/\\\\&/g; s/%/%%/g')
    while IFS= read -r line || [[ -n "$line" ]]; do
        if [[ "$line" == Exec=pulsa-tray ]]; then printf 'Exec="%s"\n' "$escaped"; else printf '%s\n' "$line"; fi
    done <"$tmp/unpacked/pulsa.desktop" >"$tmp/desktop"
    # Keep the original inodes on an identical reinstall so /proc still identifies the tray.
    changed=false
    for name in pulsa pulsa-tray pulsa-settings; do
        if ! cmp -s "$tmp/unpacked/$name" "$bin/$name" || [[ ! -x "$bin/$name" ]]; then
            changed=true
            break
        fi
    done
    if $changed; then
        stop_running
        for name in pulsa pulsa-tray pulsa-settings; do put "$tmp/unpacked/$name" "$bin/$name" 755 "$name"; done
    else
        for name in pulsa pulsa-tray pulsa-settings; do
            printf '%s  %s\n' "$(digest "$bin/$name")" "$name" >>"$tmp/receipt"
        done
    fi
    put "$tmp/unpacked/pulsa.svg" "$icon" 644 pulsa.svg
    put "$tmp/desktop" "$desktop" 644 pulsa.desktop
    if $autostart; then
        cp "$desktop" "$tmp/start.desktop"
        put "$tmp/start.desktop" "$startup" 644 autostart
    fi
    if ! ldd "$bin/pulsa-settings" 2>&1 | grep 'libgtk-4\.so.*=>' | grep -v 'not found' >/dev/null; then
        echo 'Pulsa Settings needs the GTK 4 runtime. Install it with your distribution package manager.' >&2
    fi
    location=$bin
fi
replace "$tmp/receipt" "$receipt"
complete=true
echo "Installed Pulsa $tag at $location"
case ":$PATH:" in
    *":$bin:"*) ;;
    *) echo "Add $bin to PATH to run pulsa from the shell." ;;
esac
