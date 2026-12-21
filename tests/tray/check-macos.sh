#!/usr/bin/env bash
# Scripted checks of pulsa-tray on macOS. It starts the real bundle through LaunchServices on a
# throwaway configuration folder whose sites point at loopback, and reads the result from outside:
# the process, the system's list of applications, the panel as the program traces it after building
# it, and the standard error stream, where the Main Thread Checker writes.
#
# It needs a graphical session, so the gate does not run it. The panel never opens on the screen.
# A real click, the panel staying open, Escape, dark mode and real network changes stay manual.
#
# Usage: tests/tray/check-macos.sh [BUILD_DIR]   (default: build/health)
set -u

root="$(cd "$(dirname "$0")/../.." && pwd)"
build="${1:-$root/build/health}"
app="$build/src/tray/pulsa-tray.app"
cli="$build/src/cli/pulsa"
for path in "$app/Contents/MacOS/pulsa-tray" "$cli"; do
  [ -x "$path" ] || { echo "build it first: $path is missing"; exit 2; }
done

work="$(mktemp -d)"
folder="$work/config"
trace="$work/trace.log"
err="$work/stderr.log"
: > "$trace"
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
trace_has() { # extended regular expression, tries of 0.1 s
  local tries="${2:-80}"
  while [ "$tries" -gt 0 ]; do
    grep -E -q -- "$1" "$trace" && return 0
    sleep 0.1
    tries=$((tries - 1))
  done
  return 1
}
tray_pid() { pgrep -f "pulsa-tray --config-dir $folder" | head -1; }

# Two sites on loopback: one whose probe port listens, one whose probe port nothing listens on.
open_port=$((40000 + $$ % 10000))
closed_port=$((open_port + 1))
nc -k -l 127.0.0.1 "$open_port" >/dev/null 2>&1 &
listener=$!
cleanup() {
  pid="$(tray_pid)"
  [ -n "$pid" ] && kill "$pid" 2>/dev/null
  kill "$listener" 2>/dev/null
  [ -n "$work" ] && [ -d "$work" ] && rm -rf "$work"
}
trap cleanup EXIT
"$cli" --config-dir "$folder" site add listening --host 127.0.0.1 --open 47001/udp --probe-port "$open_port" >/dev/null
"$cli" --config-dir "$folder" site add silent --host 127.0.0.1 --open 47001/udp,47002/udp --probe-port "$closed_port" >/dev/null

checker="$(xcode-select -p 2>/dev/null)/usr/lib/libMainThreadChecker.dylib"
args=(--config-dir "$folder" --trace "$trace")
if [ -f "$checker" ]; then
  open -n -g "$app" --stderr "$err" --stdout "$err" --env "DYLD_INSERT_LIBRARIES=$checker" --args "${args[@]}"
else
  open -n -g "$app" --stderr "$err" --stdout "$err" --args "${args[@]}"
fi

trace_has '^icon: '
expect 'starts from LaunchServices' $?
pid="$(tray_pid)"
user="$(ps -o user= -p "${pid:-0}" 2>/dev/null | tr -d ' ')"
not_root=1
[ -n "$user" ] && [ "$user" != root ] && not_root=0
expect 'runs as the user, not as root' "$not_root" "$user"
asn="$(lsappinfo find pid="${pid:-0}" 2>/dev/null)"
lsappinfo info "$asn" 2>/dev/null | grep -q 'type="UIElement"'
expect 'the system lists it as a UI element: no Dock icon' $?
if [ -f "$checker" ]; then
  vmmap "${pid:-0}" 2>/dev/null | grep -q libMainThreadChecker
  expect 'runs under the Main Thread Checker' $?
fi
trace_has '^icon: open template=0 pixels=(18,36|36,18) animated=0$'
expect 'the settled icon keeps its colours at both scales and stops animating' $?
trace_has '^menu: (listening|silent) \[busy disabled\] Checking…$'
expect 'a probe disables its switch and explains the pending check' $?

trace_has '^menu: listening \[on disabled\]$'
expect 'the switch is on and disabled without a close sequence' $?
trace_has '^menu: silent \[off enabled\]$'
expect 'the closed site has an active off switch' $?
version="$("$cli" --version | awk '{print $2}')"
expected="Pulsa $version|---|listening [on disabled]|silent [off enabled]|---|Settings…|About…|Quit|"
flat=1
for _ in $(seq 1 50); do
  rows="$(awk '/^menu-end/{last=buf; buf=""} /^menu: /{buf=buf substr($0,7) "|"} END{print last}' "$trace")"
  if [ "$rows" = "$expected" ]; then flat=0; break; fi
  sleep 0.1
done
expect 'the CLI version, two switches, Settings, About and Quit' "$flat" "$rows"
trace_has '^panel: fits$'
expect 'the short list fits without scrolling' $?

"$cli" --config-dir "$folder" site add later --host 127.0.0.1 --open 47003/udp --close 47004/udp --probe-port "$open_port" >/dev/null
kill -HUP "${pid:?Missing tray process}"
trace_has '^configuration: reloaded$'
expect 'SIGHUP requests a full reload' $?
trace_has '^menu: later \[on enabled\]$'
expect 'SIGHUP reloads and shows a site added meanwhile' $?

for i in $(seq 1 16); do
  "$cli" --config-dir "$folder" site add "extra-$i" --host 127.0.0.1 --open 47005/udp >/dev/null || exit 1
done
trace_has '^menu: extra-16 \[neutral enabled\]$'
expect 'the last added site appears without a manual reload' $?
trace_has '^panel: scrollable$'
expect 'a long site list gets a scrollable panel' $?

kill -TERM "$pid"
trace_has '^stop: item removed$' 50
expect 'SIGTERM removes the item' $?
gone=1
for _ in 1 2 3 4 5 6 7 8 9 10; do
  if [ -z "$(tray_pid)" ]; then gone=0; break; fi
  sleep 0.2
done
expect 'and ends the program' "$gone"

if [ -f "$checker" ]; then
  reported=0
  grep -q -i 'Main Thread Checker' "$err" && reported=1
  expect 'the Main Thread Checker reported nothing' "$reported" "$(wc -l < "$err" | tr -d ' ') lines on standard error"
fi

printf '\n%s passed, %s failed\n' "$pass" "$fail"
[ "$fail" -eq 0 ]
