#!/usr/bin/env bash
# Scripted checks of pulsa-settings on Linux. It starts the real program on a throwaway configuration
# folder and reads its trace, which names sites and status lines and never a value of the form. On a
# private display it also works the form with real keys from outside the program, with xdotool. A
# second part starts it from the tray's "Settings" entry, sent as a host sends it, and reads what the
# tray does when the window closes.
#
# With no display it makes a private one with xvfb-run, a small window manager and a private session
# bus; tests/tray/linux.sh runs it that way in a container, as a normal user with no capability. On a
# desktop session it sends no key, and the window appears while it runs.
#
# Usage: tests/settings/check-linux.sh [BUILD_DIR]   (default: build/health)
set -u

root="$(cd "$(dirname "$0")/../.." && pwd)"
build="${1:-$root/build/health}"
settings="$build/src/tray/pulsa-settings"
tray="$build/src/tray/pulsa-tray"
cli="$build/src/cli/pulsa"
for path in "$settings" "$tray" "$cli"; do
  [ -x "$path" ] || { echo "build it first: $path is missing"; exit 2; }
done
for tool in busctl python3; do
  command -v "$tool" >/dev/null || { echo "check-linux.sh needs $tool"; exit 2; }
done

if [ -z "${DISPLAY:-}${WAYLAND_DISPLAY:-}" ] && [ -z "${PULSA_PRIVATE_DISPLAY:-}" ]; then
  command -v xvfb-run >/dev/null || { echo "no display, and no xvfb-run to make one"; exit 2; }
  PULSA_PRIVATE_DISPLAY=1 exec xvfb-run -a -s '-screen 0 1280x800x24' dbus-run-session -- bash "$0" "$build"
fi
private="${PULSA_PRIVATE_DISPLAY:-}"
real_keys=0
window_manager=""
if [ -n "$private" ]; then
  # The private bus has no accessibility bus, and nothing here reads one.
  export GTK_A11Y=none GDK_BACKEND=x11 GSK_RENDERER=cairo
  if command -v openbox >/dev/null && command -v xdotool >/dev/null; then
    openbox >/dev/null 2>&1 &
    window_manager=$!
    real_keys=1
    sleep 0.5
  fi
fi

work="$(mktemp -d)" || exit 1
# Keep the login entry and the default profile inside the throwaway home.
export HOME="$work/home" XDG_CONFIG_HOME="$work/xdg"
folder="$XDG_CONFIG_HOME/pulsa"
startup="$XDG_CONFIG_HOME/autostart/pulsa.desktop"
trace="$work/settings.log"
err="$work/tray.err"
: > "$trace"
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
has() { # file, extended regular expression, tries of 0.1 s
  local tries="${3:-80}"
  while [ "$tries" -gt 0 ]; do
    grep -E -q -- "$2" "$1" 2>/dev/null && return 0
    sleep 0.1
    tries=$((tries - 1))
  done
  return 1
}
settings_pids() { pgrep -f "/pulsa-settings --config-dir $folder( |$)"; }
settings_running() { settings_pids >/dev/null; }
activate_settings() {
  timeout 5 xdotool search --sync --onlyvisible --name 'Settings$' windowactivate --sync
}
about_closed() { ! xdotool search --onlyvisible --name '^About Pulsa$' >/dev/null; }
gone() { # a command that prints pids; waits until it prints none
  for _ in $(seq 1 50); do
    [ -z "$("$@")" ] && return 0
    sleep 0.1
  done
  return 1
}
keys() { # xdotool key names, sent to the window that has the focus
  for key in "$@"; do
    xdotool key --clearmodifiers "$key"
    sleep 0.15
  done
}
type_text() { xdotool type --delay 20 -- "$1"; sleep 0.15; }
own_file() { cat "$folder/sites.yaml" 2>/dev/null; }

cleanup() {
  for pid in $(settings_pids) $tray_pid $watcher_pid $window_manager; do kill "$pid" 2>/dev/null; done
  [ -n "$work" ] && [ -d "$work" ] && rm -rf "$work"
}
trap cleanup EXIT

# A hand-written site and one of Pulsa's own. Invented values only.
mkdir -p "$HOME" "$folder" || exit 1
printf 'version: 1\nsites:\n  - name: "home"\n    host: "192.0.2.20"\n    open: ["47201/udp"]\n' > "$folder/pulsa.yaml"
"$cli" --config-dir "$folder" site add lab --host 192.0.2.10 --open 47101/udp,47102/tcp >/dev/null

echo '== the settings program by itself'
"$settings" --config-dir "$folder" --trace "$trace" &
has "$trace" '^window: shown root=0$'
expect 'its window appears, as a normal user' $?
grep -q -x -F 'list: home (pulsa.yaml), lab' "$trace"
expect 'it lists both files, the hand-written site marked' $? "$(grep '^list:' "$trace" | head -1)"
pid="$(settings_pids | head -1)"
caps="$(awk '/^CapEff:/ {print $2}' "/proc/${pid:-0}/status" 2>/dev/null)"
no_caps=1
[ "$caps" = 0000000000000000 ] && no_caps=0
expect 'with no capability' "$no_caps" "CapEff $caps"

"$settings" --config-dir "$folder" >/dev/null 2>&1
second=$?
has "$trace" '^window: asked again$'
expect 'a second copy hands over to the first and leaves' $? "exit status $second"
one=1
[ "$(settings_pids | wc -l)" -eq 1 ] && one=0
expect 'and one process is left' "$one"

if [ "$real_keys" -eq 1 ]; then
  activate_settings || exit 1
  version="$("$cli" --version | awk '{print $2}')"
  title="$(xdotool getactivewindow getwindowname)"
  matches=1
  [ "$title" = "Pulsa $version — Settings" ] && matches=0
  expect 'the title shows the CLI version' "$matches" "$title"
  before="$(own_file)"
  grep -Fxq 'startup: disabled' "$trace" && [ ! -e "$startup" ]
  expect 'start at sign-in defaults to off' $?
  keys alt+a
  has "$trace" '^status: New site: fill it in and save\.$'
  expect 'Alt+A starts a new site' $?
  type_text extra
  keys alt+h; type_text 192.0.2.30
  keys alt+o; type_text '47301/udp 47302'
  keys alt+i
  has "$trace" '^startup: enabled$' && grep -Fxq "Exec=\"$(realpath "$tray")\"" "$startup" &&
    [ "$(own_file)" = "$before" ]
  expect 'Alt+I registers the tray immediately without saving the unfinished site' $?
  keys alt+g
  has "$trace" '^page: GitHub$' && grep -Fq 'Paste it exactly as shown in GitHub.' "$trace"
  expect 'Alt+G opens the GitHub import page' $?
  keys alt+t; type_text demo-user
  keys alt+k; type_text 'not-a-link'
  keys Return
  has "$trace" '^source status: The link must start' && [ "$(own_file)" = "$before" ]
  expect 'Enter in Raw Link checks the import and leaves the site draft alone' $?
  keys Escape
  has "$trace" '^page: Sites$' && settings_running
  expect 'Escape returns to Sites without closing Settings' $?
  keys alt+o
  keys Return
  has "$trace" '^status: Open sequence, step 2: '
  expect 'Enter saves, and a step without a protocol is refused by its place' $? "$(grep '^status: Open' "$trace" | tail -1)"
  if grep -E -q '4730|192\.0\.2' "$trace"; then leaked=1; else leaked=0; fi
  expect 'the refusal repeats no value of the form' "$leaked"
  same=1
  [ "$(own_file)" = "$before" ] && same=0
  expect 'and changes nothing' "$same"
  keys alt+o ctrl+a; type_text '47301/udp 47302/tcp'
  keys Return
  has "$trace" '^status: Saved\.$'
  expect 'the site draft survives the import page and saves with the step fixed' $?
  own_file | grep -q 'name: "extra"'
  expect 'into sites.yaml' $?
  grep -q -x -F 'list: home (pulsa.yaml), lab, extra' "$trace"
  expect 'and the list follows' $? "$(grep '^list:' "$trace" | tail -1)"

  keys alt+r
  has "$trace" '^question: Remove extra\?$'
  expect 'Alt+R asks before it removes' $?
  sleep 0.3
  keys Escape
  sleep 0.5
  own_file | grep -q 'name: "extra"'
  expect 'Escape keeps the site' $?
  activate_settings || exit 1
  keys alt+r
  sleep 0.5
  keys alt+r
  has "$trace" '^status: Removed\.$'
  expect 'and its Remove removes it' $?
  if own_file | grep -q 'name: "extra"'; then still=1; else still=0; fi
  expect 'from sites.yaml' "$still"
  others="$(find "$folder" -mindepth 1 ! -name pulsa.yaml ! -name sites.yaml -printf '%f ')"
  left=1
  [ -z "$others" ] && left=0
  expect 'and no temporary file is left' "$left" "$others"

  keys Escape
  has "$trace" '^stop: closed$'
  expect 'Escape closes the window and ends the program' $?
else
  echo 'SKIP  real keys: they need the private display and xdotool'
  kill "${pid:?Missing test settings process}" 2>/dev/null
fi
gone settings_pids
expect 'the program is gone' $?

if [ "$real_keys" -eq 1 ]; then
  : > "$trace"
  G_DEBUG=fatal-criticals "$settings" --config-dir "$folder" --trace "$trace" &
  selected_pid=$!
  has "$trace" '^window: shown root=0$' || exit 1
  grep -Fxq 'startup: enabled' "$trace"
  expect 'a fresh window reads the saved login choice' $?
  activate_settings || exit 1
  keys alt+i
  has "$trace" '^startup: disabled$' && [ ! -e "$startup" ]
  expect 'clearing the checkbox removes the startup entry' $?

  # Another program placed an entry there while the window was open.
  mkdir -p "$XDG_CONFIG_HOME/autostart" || exit 1
  echo unrelated > "$startup"
  keys alt+i
  has "$trace" '^startup: change failed$' && grep -Fxq unrelated "$startup"
  expect 'a conflicting entry survives and the window reports the failure' $?
  keys Escape
  gone settings_pids || exit 1
  wait "$selected_pid"
  expect 'a selected site can close without GTK errors during teardown' $?

  : > "$trace"
  "$settings" --config-dir "$work/other" --trace "$trace" &
  custom=$!
  has "$trace" '^window: shown root=0$' && grep -Fxq 'startup: hidden' "$trace" && grep -Fxq unrelated "$startup"
  expect 'a custom profile omits the login preference and leaves the entry alone' $?
  kill "$custom" 2>/dev/null
  wait "$custom" 2>/dev/null
fi

echo
echo '== started from the tray'
if [ -n "$private" ]; then
  # shellcheck disable=SC2046 # pkg-config prints several flags that must split into words
  g++ -std=c++23 -O1 -Wall -Wextra -Werror "$root/tests/tray/stand_in_watcher.cpp" -o "$work/watcher" \
    $(pkg-config --cflags --libs libsystemd) || { echo "cannot build the stand-in watcher"; exit 2; }
  "$work/watcher" &
  watcher_pid=$!
fi
"$tray" --config-dir "$folder" 2>"$err" &
tray_pid=$!
name="org.kde.StatusNotifierItem-$tray_pid-1"
layout() {
  busctl --user --json=short call "$name" /MenuBar com.canonical.dbusmenu GetLayout -- iias 0 -1 0 2>/dev/null |
    python3 -c '
import json, sys
def walk(node, depth):
    nid, props, children = node
    if depth > 0:
        label = props.get("label", {}).get("data", "")
        print(f"{nid}\t{label}")
    for child in children:
        walk(child["data"], depth + 1)
walk(json.load(sys.stdin)["data"][1], 0)'
}
layout_has() { layout | grep -q -- "$1"; }
until_true() {
  for _ in $(seq 1 80); do "$@" && return 0; sleep 0.1; done
  return 1
}
until_true layout_has $'\tlab$'
expect 'the tray starts on the same folder' $?
if [ "$real_keys" -eq 1 ]; then
  about_id="$(layout | awk -F '\t' '$2 == "About…" {print $1; exit}')"
  busctl --user call "$name" /MenuBar com.canonical.dbusmenu Event -- isvu "${about_id:-0}" clicked s '' 0 >/dev/null
  timeout 5 xdotool search --sync --onlyvisible --name '^About Pulsa$' windowactivate --sync
  expect 'About opens its own window' $?
  keys Escape
  until_true about_closed && ! grep -q 'the settings window closed' "$err"
  expect 'About closes without reloading Settings' $?
fi
settings_id="$(layout | awk -F '\t' '$2 ~ /^Settings/ {print $1; exit}')"
busctl --user call "$name" /MenuBar com.canonical.dbusmenu Event -- isvu "${settings_id:-0}" clicked s '' 0 >/dev/null 2>&1
expect 'a host sends "clicked" on Settings' $? "id ${settings_id:-none}"
until_true settings_running
spid="$(settings_pids | head -1)"
own=1
[ -n "$spid" ] && [ "$(ps -o ppid= -p "$spid" | tr -d ' ')" = "$tray_pid" ] &&
  tr '\0' ' ' < "/proc/$spid/cmdline" | grep -q -- "--config-dir $folder" && own=0
expect "the settings program starts as a process of its own, on the tray's folder" "$own"

"$cli" --config-dir "$folder" site add later --host 192.0.2.40 --open 47401/udp >/dev/null
until_true layout_has $'\tlater$'
expect 'the tray follows edits while Settings is still open' $?
kill -TERM "${spid:?Missing test settings process}"
until_true grep -q 'the settings window closed' "$err" && until_true layout_has $'\tlater$'
expect 'closing Settings rereads the configuration and keeps the new site' $?

kill -USR1 "$tray_pid"
until_true settings_running
expect 'SIGUSR1 opens it too' $?
for pid in $(settings_pids); do kill -TERM "$pid"; done
gone settings_pids
quit_id="$(layout | awk -F '\t' '$2 == "Quit" {print $1; exit}')"
busctl --user call "$name" /MenuBar com.canonical.dbusmenu Event -- isvu "${quit_id:-0}" clicked s '' 0 >/dev/null 2>&1
ended=1
for _ in $(seq 1 50); do
  if ! kill -0 "$tray_pid" 2>/dev/null; then ended=0; break; fi
  sleep 0.1
done
expect 'Quit ends the tray' "$ended"
tray_pid=""

printf '\n%s passed, %s failed\n' "$pass" "$fail"
[ "$fail" -eq 0 ]
