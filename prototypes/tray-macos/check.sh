#!/usr/bin/env bash
# Scripted checks of the macOS tray prototype. It starts the prototype through LaunchServices,
# drives it through its command channel and reads the result from the log, from the system's
# list of applications and from the standard error stream, where the Main Thread Checker writes.
#
# It cannot stand in for a person: whether the item can be seen, a real click, the keyboard,
# dark mode, a real network change and a wake from sleep are in the README as manual checks.
#
# The menu really opens on the screen, once and for an instant. Everything else stays invisible.
set -u

here="$(cd "$(dirname "$0")" && pwd)"
app="$here/build/PulsaTrayPrototype.app"
bin="$app/Contents/MacOS/pulsa-tray-prototype"
out="$here/build/check"
log="$out/prototype.log"
err="$out/stderr.log"
sock="/tmp/pulsa-tray-prototype-$$.sock" # short on purpose: a socket path holds 104 bytes

[ -x "$bin" ] || { echo "build it first: $bin is missing"; exit 2; }
mkdir -p "$out"
: > "$log"
: > "$err"

pass=0
fail=0
expect() { # name, 0 for success, detail
  if [ "$2" -eq 0 ]; then
    pass=$((pass + 1)); printf 'PASS  %s  %s\n' "$1" "${3:-}"
  else
    fail=$((fail + 1)); printf 'FAIL  %s  %s\n' "$1" "${3:-}"
  fi
}
log_has() { # extended regular expression, tries of 0.1 s
  local tries="${2:-40}"
  while [ "$tries" -gt 0 ]; do
    grep -E -q -- "$1" "$log" && return 0
    sleep 0.1
    tries=$((tries - 1))
  done
  return 1
}
last() { grep -E -- "$1" "$log" | tail -1; }
code() { # the exit status of a command, as text
  "$@" >/dev/null 2>&1
  echo $?
}
inverse() { # 0 when the command fails
  if "$@" >/dev/null 2>&1; then echo 1; else echo 0; fi
}
send() { "$bin" --send "$sock" "$1" && sleep 0.15; }
running() { pgrep -f "$bin --log $log" >/dev/null 2>&1; }

checker="$(xcode-select -p 2>/dev/null)/usr/lib/libMainThreadChecker.dylib"
if [ -f "$checker" ]; then
  open -n -g "$app" --stderr "$err" --stdout "$err" --env "DYLD_INSERT_LIBRARIES=$checker" --args --log "$log" --control "$sock"
else
  open -n -g "$app" --stderr "$err" --stdout "$err" --args --log "$log" --control "$sock"
fi

log_has 'start: root=0 policy=accessory'
expect 'starts from LaunchServices, not as root' $? "$(last 'start:')"
log_has 'main_thread_checker=1'
expect 'runs under the Main Thread Checker' $?
log_has 'item: created button=1'
expect 'status item created' $?
log_has 'icon: state=unknown template=1'
expect 'icon is a template image' $?
log_has 'item: visible=1 window=1 .* on_screen=1' 60
expect 'the item has a window on a screen' $? "$(last 'item: visible' | sed 's/ appearance=.*//')"

asn="$(lsappinfo find pid="$(pgrep -f "$bin --log $log" | head -1)" 2>/dev/null)"
lsappinfo info "$asn" 2>/dev/null | grep -q 'type="UIElement"'
expect 'the system lists it as a UI element: no Dock icon' $?

log_has 'monitor: route socket opened=1 root=0'
expect 'routing socket opens without root' $?
log_has 'monitor: path .* first=1'
expect 'path monitor delivers its first update' $?

send 'dump'
log_has 'menu-item: end'
sites="$(grep -c -E 'menu-item: [a-z-]+: (unknown|closed|open)' "$log")"
expect 'one entry per site, built at run time' "$(code test "$sites" -eq 3)" "$sites site entries"
grep -q 'menu-item: home-ssh: unknown > Open, Check now' "$log"
expect 'a site that is not open offers Open' $?
elsewhere="$(grep -E 'menu: rebuilt' "$log" | grep -c -v 'main_thread=1')"
expect 'the menu is rebuilt on the main thread' "$(code test "$elsewhere" -eq 0)"

send 'add extra'
send 'remove lab-vpn'
: > "$out/menu-2.txt"
send 'dump'
sleep 0.3
awk '/command: dump/{n++} n==2' "$log" > "$out/menu-2.txt"
grep -q 'menu-item: extra: unknown' "$out/menu-2.txt"
expect 'menu follows an added site' $?
expect 'menu follows a removed site' "$(inverse grep -q 'menu-item: lab-vpn' "$out/menu-2.txt")"

# The one visible moment: the button's own click opens the menu, and it is closed at once.
send 'menu'
log_has 'menu: open'
expect 'a click on the button opens the menu' $?
send 'endmenu'
log_has 'menu: closed'
expect 'the menu closes' $?

send 'pick home-ssh Open'
log_has 'menu: command=100 title="Open"'
expect 'a menu entry reaches its action' $?
log_has 'icon: state=busy'
expect 'icon state: busy' $?
log_has 'home-ssh -> knocking' && log_has 'home-ssh -> verifying' && log_has 'home-ssh -> open'
expect 'site reaches open through knocking and verifying' $?
log_has 'icon: state=open'
expect 'icon state: open' $?
send 'dump'
log_has 'menu-item: home-ssh: open > Close, Knock again, Check now'
expect 'an open site offers Close' $?
send 'close home-ssh'
log_has 'home-ssh -> closed'
send 'check office'
log_has 'office -> closed'
send 'check extra'
log_has 'icon: state=closed'
expect 'icon state: closed' $?
send 'network'
log_has 'sites: all unknown, reason=simulated network change'
expect 'icon state: unknown after a network change' $?

send 'quit'
sleep 1
stopped=1
if ! running && log_has 'stop: item removed'; then stopped=0; fi
expect 'quits and removes its item' "$stopped"

expect 'the Main Thread Checker reported nothing' "$(inverse grep -q -i 'Main Thread Checker' "$err")" "$(wc -l < "$err" | tr -d ' ') lines on standard error"

"$bin" --render "$out/icons.png" && [ -s "$out/icons.png" ]
expect 'icon sheet written' $?

rm -f "$sock"
printf '\n%s passed, %s failed\n' "$pass" "$fail"
[ "$fail" -eq 0 ]
