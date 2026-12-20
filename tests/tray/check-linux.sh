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
  kill "$listener" 2>/dev/null
  [ -n "$work" ] && [ -d "$work" ] && rm -rf "$work"
}
trap cleanup EXIT

"$cli" --config-dir "$folder" site add listening --host 127.0.0.1 --open 47001/udp --probe-port "$open_port" >/dev/null
"$cli" --config-dir "$folder" site add silent --host 127.0.0.1 --open 47001/udp,47002/udp --probe-port "$closed_port" >/dev/null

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

# The layout as JSON, flattened to "id<TAB>label<TAB>enabled" lines, children after their parent.
layout() {
  busctl --user --json=short call "$name" /MenuBar com.canonical.dbusmenu GetLayout -- iias 0 -1 0 2>/dev/null |
    python3 -c '
import json, sys
def walk(node, depth):
    nid, props, children = node
    label = props.get("label", {}).get("data", "---" if props.get("type", {}).get("data") == "separator" else "")
    enabled = props.get("enabled", {}).get("data", True)
    if depth > 0:
        indent = "  " * (depth - 1)
        print(f"{nid}\t{indent}{label}\t{enabled}")
    for child in children:
        walk(child["data"], depth + 1)
walk(json.load(sys.stdin)["data"][1], 0)'
}
layout_has() { layout | grep -q -- "$1"; }
id_of() { # the id of the first entry whose label matches, after the first entry that matches $1
  layout | awk -F '\t' -v after="$1" -v want="$2" '$2 ~ after {seen=1; next} seen && $2 ~ want {print $1; exit}'
}

until_true layout_has 'Pulsa: 1 open, 1 closed, 0 unknown'
expect 'the check at start gives one open and one closed' $?
layout | sed 's/^/        /'
layout_has $'\tlistening: open\t'
expect 'the listening site is open' $?
no_close=1
children="$(layout | grep -A2 $'\tlistening: open' | tail -2)"
[ -n "$children" ] && ! grep -q 'Close' <<<"$children" && no_close=0
expect 'and offers no Close without a close sequence' "$no_close" "$(tr '\n\t' ', ' <<<"$children")"
layout_has $'\tsilent: closed\t'
expect 'the other site is closed' $?

open_id="$(id_of '^silent: closed' '^  Open$')"
busctl --user call "$name" /MenuBar com.canonical.dbusmenu Event -- isvu "${open_id:-0}" clicked s '' 0 >/dev/null 2>&1
expect 'a host sends "clicked" on Open' $? "id ${open_id:-none}"
UNTIL_TRIES=150 until_true layout_has $'\tsilent: failed: probe refused\t'
expect 'an open the probe does not confirm fails, never shows open' $? "$(layout | grep $'\tsilent' | head -1)"

"$cli" --config-dir "$folder" site add later --host 127.0.0.1 --open 47003/udp --probe-port "$closed_port" >/dev/null
kill -HUP "$tray_pid"
until_true layout_has $'\tlater: closed\t'
expect 'SIGHUP reloads and shows a site added meanwhile' $?

if [ -n "$private" ]; then
  kill "$watcher_pid"
  wait "$watcher_pid" 2>/dev/null
  "$work/watcher" &
  watcher_pid=$!
  until_true registered
  expect 'it registers again when the watcher returns' $?
fi

quit_id="$(id_of '^Reload configuration$' '^Quit$')"
busctl --user call "$name" /MenuBar com.canonical.dbusmenu Event -- isvu "${quit_id:-0}" clicked s '' 0 >/dev/null 2>&1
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
