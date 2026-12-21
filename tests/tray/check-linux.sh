#!/usr/bin/env bash
# Scripted checks of pulsa-tray on Linux. It starts the real program on a throwaway configuration
# folder whose sites point at loopback, and speaks to it from outside with busctl, as a tray host
# does: it reads the item's properties and the menu layout, and sends the "clicked" event a host
# sends when a person chooses an entry.
#
# On a session that has a tray it uses that tray. With no session bus it makes a private one with
# dbus-run-session and brings up tests/tray/stand_in_watcher.cpp, which it also makes go away and
# come back. tests/tray/linux.sh runs it that way in a container, as a normal user with no capability.
#
# Usage: tests/tray/check-linux.sh [BUILD_DIR]   (default: build/health)
set -u

root="$(cd "$(dirname "$0")/../.." && pwd)"
build="${1:-$root/build/health}"
tray="$build/src/tray/pulsa-tray"
cli="$build/src/cli/pulsa"
for path in "$tray" "$cli"; do
  [ -x "$path" ] || { echo "build it first: $path is missing"; exit 2; }
done
for tool in busctl python3 nc; do
  command -v "$tool" >/dev/null || { echo "check-linux.sh needs $tool"; exit 2; }
done

if [ -z "${DBUS_SESSION_BUS_ADDRESS:-}" ] && [ -z "${PULSA_PRIVATE_BUS:-}" ]; then
  command -v dbus-run-session >/dev/null || { echo "no session bus, and no dbus-run-session to make one"; exit 2; }
  PULSA_PRIVATE_BUS=1 exec dbus-run-session -- bash "$0" "$build"
fi
private="${PULSA_PRIVATE_BUS:-}"

work="$(mktemp -d)"
folder="$work/config"
err="$work/stderr.log"
watcher_pid=""
tray_pid=""
temporary_listener=""

pass=0
fail=0
expect() { # name, 0 for success, detail
  if [ "$2" -eq 0 ]; then
    pass=$((pass + 1)); printf 'PASS  %s  %s\n' "$1" "${3:-}"
  else
    fail=$((fail + 1)); printf 'FAIL  %s  %s\n' "$1" "${3:-}"
  fi
}
until_true() { # a command, tries of 0.1 s
  local tries="${UNTIL_TRIES:-80}"
  while [ "$tries" -gt 0 ]; do
    "$@" && return 0
    sleep 0.1
    tries=$((tries - 1))
  done
  return 1
}

# Two sites on loopback: one whose probe port listens, one whose probe port nothing listens on.
open_port=$((40000 + $$ % 10000))
closed_port=$((open_port + 1))
nc -k -l 127.0.0.1 "$open_port" >/dev/null 2>&1 &
listener=$!

cleanup() {
  [ -n "$tray_pid" ] && kill "$tray_pid" 2>/dev/null
  [ -n "$watcher_pid" ] && kill "$watcher_pid" 2>/dev/null
  [ -n "$temporary_listener" ] && kill "$temporary_listener" 2>/dev/null
  kill "$listener" 2>/dev/null
  [ -n "$work" ] && [ -d "$work" ] && rm -rf "$work"
}
trap cleanup EXIT

"$cli" --config-dir "$folder" site add listening --host 127.0.0.1 --open 47001/udp --probe-port "$open_port" >/dev/null
"$cli" --config-dir "$folder" site add silent --host 127.0.0.1 --open 47001/udp,47002/udp \
  --delay 1s --close 47003/udp,47004/udp --probe-port "$closed_port" >/dev/null

if [ -n "$private" ]; then
  # shellcheck disable=SC2046 # pkg-config prints several flags that must split into words
  g++ -std=c++23 -O1 -Wall -Wextra -Werror "$root/tests/tray/stand_in_watcher.cpp" -o "$work/watcher" \
    $(pkg-config --cflags --libs libsystemd) || { echo "cannot build the stand-in watcher"; exit 2; }
fi

"$tray" --config-dir "$folder" 2>"$err" &
tray_pid=$!
name="org.kde.StatusNotifierItem-$tray_pid-1"

has_name() { busctl --user list --acquired 2>/dev/null | grep -q "^$name "; }
until_true has_name
expect 'owns its StatusNotifierItem name' $? "$name"

caps="$(awk '/^CapEff:/ {print $2}' "/proc/$tray_pid/status" 2>/dev/null)"
[ "$(id -u)" -ne 0 ] && [ "$caps" = 0000000000000000 ]
no_caps=$?
expect 'runs as a normal user with no capability' "$no_caps" "uid $(id -u), CapEff $caps"

if [ -n "$private" ]; then
  until_true grep -q 'no tray on this session' "$err"
  expect 'with no watcher it says there is no tray' $? "$(head -1 "$err")"
  kill -0 "$tray_pid" 2>/dev/null
  expect 'and keeps running' $?
  "$work/watcher" &
  watcher_pid=$!
fi

registered() {
  busctl --user get-property org.kde.StatusNotifierWatcher /StatusNotifierWatcher org.kde.StatusNotifierWatcher \
    RegisteredStatusNotifierItems 2>/dev/null | grep -q "$name"
}
until_true registered
expect 'the watcher lists the item' $?

property() { busctl --user get-property "$name" /StatusNotifierItem org.kde.StatusNotifierItem "$1" 2>/dev/null; }
is_menu=1
[ "$(property ItemIsMenu)" = 'b true' ] && is_menu=0
expect 'ItemIsMenu: any click opens the menu' "$is_menu"
property IconPixmap | grep -q '^a(iiay) 5 16 16 '
expect 'the icon is a pixmap in five sizes' $?
property ToolTip | grep -q ' "Pulsa" ""$'
expect 'the tooltip says Pulsa once' $?

# Read the same fields as a host, and reject submenus even if they have no entries yet.
layout() {
  busctl --user --json=short call "$name" /MenuBar com.canonical.dbusmenu GetLayout -- iias 0 -1 0 2>/dev/null |
    python3 -c '
import json, sys
for row in json.load(sys.stdin)["data"][1][2]:
    nid, props, children = row["data"]
    if children or props.get("children-display", {}).get("data"):
        sys.exit("unexpected submenu")
    label = props.get("label", {}).get("data", "---" if props.get("type", {}).get("data") == "separator" else "")
    enabled = props.get("enabled", {}).get("data", True)
    toggle = props.get("toggle-type", {}).get("data", "")
    state = props.get("toggle-state", {}).get("data", "")
    print(f"{nid}\t{label}\t{enabled}\t{toggle}\t{state}")'
}
layout_has() { layout | grep -q -- "$1"; }
id_of() { layout | awk -F '\t' -v want="$1" '$2 == want {print $1; exit}'; }
menu_call() { busctl --user call "$name" /MenuBar com.canonical.dbusmenu "$@"; }
click() { menu_call Event -- isvu "$1" clicked s '' 0 >/dev/null; }
revision() { menu_call GetLayout -- iias 0 0 0 | awk '{print $2}'; }
frame_changed() {
  local next
  next="$(property IconPixmap)" && [ "$next" != "$1" ]
}

until_true layout_has $'\tsilent\tTrue\tcheckmark\t0$'
expect 'the silent site starts off' $?
layout | sed 's/^/        /'
version="$("$cli" --version | awk '{print $2}')"
[ "$(layout | cut -f2)" = "Pulsa $version"$'\n---\nlistening\nsilent\n---\nSettings…\nAbout…\nQuit' ]
flat=$?
expect 'the menu shows the CLI version, one row per site, Settings, About and Quit' "$flat"
layout_has $'\tlistening\tFalse\tcheckmark\t1$'
expect 'a confirmed site without a close sequence is on and disabled' $?

open_id="$(id_of silent)"
[ "$(menu_call GetProperty -- is "$open_id" toggle-type)" = 'v s "checkmark"' ] &&
  [ "$(menu_call GetProperty -- is "$open_id" toggle-state)" = 'v i 0' ]
properties=$?
expect 'GetProperty exposes the switch and its state' "$properties"
menu_call GetGroupProperties -- aias 1 "$open_id" 1 toggle-state | grep -q ' 1 "toggle-state" i 0$'
expect 'GetGroupProperties returns only the requested state' $?
click "$open_id"
expect 'a host sends "clicked" directly on the site' $? "id $open_id"
connecting=$'\tsilent · Connecting…\tFalse\tcheckmark\t-1$'
until_true layout_has "$connecting"
expect 'the switch shows Connecting and stays indeterminate and disabled' $?
busy_revision="$(revision)"
busy_icon="$(property IconPixmap)"
UNTIL_TRIES=6 until_true frame_changed "$busy_icon" &&
  [ "$(revision)" = "$busy_revision" ] && layout_has "$connecting"
expect 'the busy logo animates without republishing the menu' $?
UNTIL_TRIES=150 until_true layout_has $'\tsilent\tTrue\tcheckmark\t-1$'
expect 'an unconfirmed open leaves the switch indeterminate and available to retry' $?
idle_icon="$(property IconPixmap)"
sleep 0.2
[ -n "$idle_icon" ] && [ "$(property IconPixmap)" = "$idle_icon" ]
steady=$?
expect 'the logo stops animating once the probe finishes' "$steady"

# Let the open probe succeed, then stop the listener during the close sequence.
nc -k -l 127.0.0.1 "$closed_port" >/dev/null 2>&1 &
temporary_listener=$!
until_true nc -z 127.0.0.1 "$closed_port" && click "$open_id" &&
  until_true layout_has $'\tsilent\tTrue\tcheckmark\t1$'
expect 'a click turns the switch on after the probe succeeds' $?
close_id="$(id_of silent)"
[ "$close_id" != "$open_id" ] && ! menu_call GetProperty -- is "$open_id" label >/dev/null 2>&1
expect 'the old open id cannot activate close' $?
click "$close_id" && until_true layout_has $'\tsilent · Disconnecting…\tFalse\tcheckmark\t-1$'
expect 'a click on the same row shows Disconnecting with the switch disabled' $?
kill "$temporary_listener"
wait "$temporary_listener" 2>/dev/null
temporary_listener=""
until_true layout_has $'\tsilent\tTrue\tcheckmark\t0$'
expect 'the switch turns off and clears its progress when the probe stops answering' $?

"$cli" --config-dir "$folder" site add later --host 127.0.0.1 --open 47003/udp --probe-port "$closed_port" >/dev/null
until_true layout_has $'\tlater\tTrue\tcheckmark\t0$'
expect 'an edit appears automatically without a reload command' $?
"$cli" --config-dir "$folder" site remove later >/dev/null
kill -HUP "$tray_pid"
later_removed() { local rows; rows="$(layout)" && ! grep -q $'\tlater\t' <<<"$rows"; }
until_true later_removed
expect 'SIGHUP still rereads the configuration' $?

if [ -n "$private" ]; then
  kill "$watcher_pid"
  wait "$watcher_pid" 2>/dev/null
  "$work/watcher" &
  watcher_pid=$!
  until_true registered
  expect 'it registers again when the watcher returns' $?
fi

click "$(id_of Quit)"
gone=1
for _ in $(seq 1 50); do
  if ! kill -0 "$tray_pid" 2>/dev/null; then gone=0; break; fi
  sleep 0.1
done
expect 'Quit ends the program' "$gone"
has_name
released=$?
[ "$released" -ne 0 ]
expect 'and releases its name' $?
tray_pid=""

printf '\n%s passed, %s failed\n' "$pass" "$fail"
[ "$fail" -eq 0 ]
