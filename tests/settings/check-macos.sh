#!/usr/bin/env bash
# Scripted checks of pulsa-settings on macOS. It starts the real bundle through LaunchServices on a
# throwaway configuration folder and reads its trace, which names sites and status lines and never a
# value of the form; then it starts it from the tray, as "Settings" does, and reads what the tray does
# when it ends.
#
# Working the form from another process needs the accessibility permission, which a person grants by
# hand, so this script does not type, click or save: the shared model's unit tests and the Windows and
# Linux checks cover what the form does. It needs a graphical session, and the window takes the focus
# while it runs. A real click, the keyboard and dark mode stay manual.
#
# Usage: tests/settings/check-macos.sh [BUILD_DIR]   (default: build/health)
#        tests/settings/check-macos.sh --package /path/to/Pulsa.app   (only the tray launch)
set -u

root="$(cd "$(dirname "$0")/../.." && pwd)"
build="${1:-$root/build/health}"
if [[ "$build" == --package ]]; then
  tray="${2:?Expected the extracted Pulsa.app}"
  settings="$tray/Contents/Helpers/pulsa-settings.app"
  cli="$tray/Contents/MacOS/pulsa"
else
  settings="$build/src/tray/pulsa-settings.app"
  tray="$build/src/tray/pulsa-tray.app"
  cli="$build/src/cli/pulsa"
fi
for path in "$settings/Contents/MacOS/pulsa-settings" "$tray/Contents/MacOS/pulsa-tray" "$cli"; do
  [ -x "$path" ] || { echo "build it first: $path is missing"; exit 2; }
done
if pgrep -x pulsa-settings >/dev/null; then
  echo "close pulsa-settings first: LaunchServices runs one copy of it"; exit 2
fi

# The window's last frame lives in the program's defaults. The checks set their own and put the
# person's back at the end.
domain="io.github.luispalacios.pulsa-settings"
frame_key="NSWindow Frame Pulsa settings"
saved_frame="$(defaults read "$domain" "$frame_key" 2>/dev/null)"
had_frame=$?
defaults delete "$domain" "$frame_key" >/dev/null 2>&1

work="$(mktemp -d)" || exit 1
folder="$work/config"
trace="$work/settings.log"
tray_trace="$work/tray.log"
err="$work/stderr.log"
: > "$trace"
: > "$tray_trace"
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
has() { # file, extended regular expression, tries of 0.1 s
  local tries="${3:-80}"
  while [ "$tries" -gt 0 ]; do
    grep -E -q -- "$2" "$1" && return 0
    sleep 0.1
    tries=$((tries - 1))
  done
  return 1
}
settings_pids() { pgrep -f "pulsa-settings --config-dir $folder"; }
tray_pid() { pgrep -f "pulsa-tray --config-dir $folder" | head -1; }
gone() { # a command that prints pids; waits until it prints none
  for _ in $(seq 1 50); do
    [ -z "$("$@")" ] && return 0
    sleep 0.1
  done
  return 1
}

cleanup() {
  for pid in $(settings_pids) $(tray_pid); do kill "$pid" 2>/dev/null; done
  gone settings_pids
  if [ "$had_frame" -eq 0 ]; then
    defaults write "$domain" "$frame_key" -string "$saved_frame"
  else
    defaults delete "$domain" "$frame_key" >/dev/null 2>&1
  fi
  [ -n "$work" ] && [ -d "$work" ] && rm -rf "$work"
}
trap cleanup EXIT

if [[ "$build" == --package ]]; then
  # Exercise the copy in the extracted ZIP with a blank configuration, without any sites.
  mkdir "$folder" || exit 1
  open -n -g "$tray" --args --config-dir "$folder" --trace "$tray_trace" || exit 1
  has "$tray_trace" '^menu-end$' || { echo "Packaged tray did not start"; exit 1; }
  tpid="$(tray_pid)"
  kill -USR1 "${tpid:?Missing packaged tray process}" || exit 1
  has "$tray_trace" '^settings: started$' || { echo "Tray could not start Settings"; exit 1; }
  spid="$(settings_pids | head -1)"
  ps -ww -o args= -p "${spid:?Missing settings process}" |
    grep -Fq -- "$settings/Contents/MacOS/pulsa-settings --config-dir $folder" ||
    { echo "Expected the embedded settings app with the tray's configuration"; exit 1; }
  kill -TERM "$spid" || exit 1
  has "$tray_trace" '^settings: ended$' || { echo "Tray did not see Settings exit"; exit 1; }
  kill -TERM "$tpid" || exit 1
  gone tray_pid || exit 1
  echo "PASS  The packaged tray started the embedded settings app."
  exit 0
fi

# A hand-written site and one of Pulsa's own. Invented values only.
mkdir -p "$folder"
printf 'version: 1\nsites:\n  - name: "home"\n    host: "192.0.2.20"\n    open: ["47201/udp"]\n' > "$folder/pulsa.yaml"
"$cli" --config-dir "$folder" site add lab --host 192.0.2.10 --open 47101/udp,47102/tcp >/dev/null

checker="$(xcode-select -p 2>/dev/null)/usr/lib/libMainThreadChecker.dylib"
start_settings() {
  if [ -f "$checker" ]; then
    open -g "$settings" --stderr "$err" --stdout "$err" --env "DYLD_INSERT_LIBRARIES=$checker" --args "$@"
  else
    open -g "$settings" --stderr "$err" --stdout "$err" --args "$@"
  fi
}

echo '== the settings program by itself'
start_settings --config-dir "$folder" --trace "$trace"
has "$trace" '^window: shown '
expect 'starts from LaunchServices and shows its window' $?
version="$("$cli" --version | awk '{print $2}')"
grep -Fxq "title: Pulsa $version — Settings" "$trace"
expect 'the title shows the CLI version' $?
grep -q -x -F 'list: home (pulsa.yaml), lab' "$trace"
expect 'lists both files, the hand-written site marked' $? "$(grep '^list:' "$trace" | head -1)"
grep -Fxq 'first indicator: Unknown' "$trace"
expect 'without a tray the first site has a neutral indicator' $?
grep -Fxq 'action: Import sites from GitHub' "$trace" && grep -Fq 'Paste it exactly as shown in GitHub.' "$trace"
expect 'GitHub import has its own pane behind the Sites action' $?
grep -Fxq 'startup: hidden' "$trace"
expect 'a custom profile omits the sign-in preference' $?
layout="$(grep '^list frame:' "$trace" | head -1)"
awk 'function aligned(a,b) { return (a-b <= 3 && a-b >= -3) }
     { split($3,l,","); split($5,p,","); split($7,a,","); split($9,s,",")
       exit !(NF == 9 && l[4] > 100 && aligned(l[2],p[2]) && aligned(a[2],s[2])) }' <<< "$layout"
expect 'the list ends at Probe port and the actions share a baseline' $? "$layout"
grep -q 'policy=regular root=0' "$trace"
expect 'a regular application, not root' $?
pid="$(settings_pids | head -1)"
asn="$(lsappinfo find pid="${pid:-0}" 2>/dev/null)"
lsappinfo info "$asn" 2>/dev/null | grep -q 'type="Foreground"'
expect 'the system lists it as a foreground application, with a Dock icon' $?
if [ -f "$checker" ]; then
  vmmap "${pid:-0}" 2>/dev/null | grep -q libMainThreadChecker
  expect 'runs under the Main Thread Checker' $?
fi
if grep -E -q '192\.0\.2|4710|4720' "$trace"; then leaked=1; else leaked=0; fi
expect 'the trace holds no host and no port' "$leaked"

# open says that it cannot redirect the streams of a copy that runs; that is the point.
start_settings --config-dir "$folder" --trace "$trace" 2>/dev/null
has "$trace" '^window: asked again$'
expect 'asked again, LaunchServices hands the request to the copy that runs' $?
one=1
[ "$(settings_pids | wc -l | tr -d ' ')" = 1 ] && one=0
expect 'and one process is left' "$one"

kill -TERM "${pid:?Missing settings process}"
gone settings_pids
expect 'SIGTERM ends it' $?

# A frame left by an earlier move: 40 points right of the screen's corner and 60 up, at the window's size.
shown="$(grep '^window: shown ' "$trace" | head -1)"
frame="$(printf '%s' "$shown" | sed -n 's/.* frame=\([^ ]*\).*/\1/p')"
screen="$(printf '%s' "$shown" | sed -n 's/.* screen=\([^ ]*\).*/\1/p')"
IFS=, read -r _ _ fw fh <<< "$frame"
IFS=, read -r sx sy sw sh <<< "$screen"
want="$((sx + 40)),$((sy + 60)),$fw,$fh"
defaults write "$domain" "$frame_key" -string "$((sx + 40)) $((sy + 60)) $fw $fh $sx $sy $sw $sh "
: > "$trace"
start_settings --config-dir "$folder" --trace "$trace"
has "$trace" '^window: shown '
got="$(grep '^window: shown ' "$trace" | head -1 | sed -n 's/.* frame=\([^ ]*\).*/\1/p')"
placed=1
[ -n "$fw" ] && [ "$got" = "$want" ] && placed=0
expect 'it opens where it was last closed' "$placed" "at $got, wanted $want"
kill -TERM "$(settings_pids | head -1)"
gone settings_pids

echo
echo '== started from the tray'
open -n -g "$tray" --args --config-dir "$folder" --trace "$tray_trace"
has "$tray_trace" '^menu-end$'
expect 'the tray starts' $?
block="$(awk '/^menu-end/{last=buf; buf=""; next} {buf=buf $0 "\n"} END{printf "%s", last}' "$tray_trace")"
commands="$(printf '%s' "$block" | grep '^menu: ' | tail -3 | tr '\n' '|')"
matches=1
[ "$commands" = 'menu: Settings…|menu: About…|menu: Quit|' ] && matches=0
expect 'its menu ends with Settings, About and Quit' "$matches" "$commands"

tpid="$(tray_pid)"
kill -USR1 "${tpid:?Missing tray process}"
has "$tray_trace" '^settings: started$'
expect 'SIGUSR1 does what Settings does: it opens the settings application' $?
spid="$(settings_pids | head -1)"
[ -n "$spid" ] && [ "$spid" != "$tpid" ] && ps -o args= -p "$spid" | grep -q -- "--config-dir $folder"
expect "as an application of its own, on the tray's folder" $?

"$cli" --config-dir "$folder" site add later --host 192.0.2.30 --open 47301/udp >/dev/null
has "$tray_trace" '^menu: later \[neutral enabled\]$'
expect 'the tray follows edits while Settings is open and leaves an unverified site neutral' $?
kill -TERM "${spid:?Missing settings process}"
has "$tray_trace" '^settings: ended$'
expect 'the tray hears that it ended' $?
has "$tray_trace" '^configuration: reloaded$'
expect 'and requests a full reload' $?

kill -TERM "$tpid"
gone tray_pid
expect 'SIGTERM ends the tray' $?

if [ -f "$checker" ]; then
  reported=0
  grep -q -i 'Main Thread Checker' "$err" && reported=1
  expect 'the Main Thread Checker reported nothing' "$reported" "$(wc -l < "$err" | tr -d ' ') lines on standard error"
fi

printf '\n%s passed, %s failed\n' "$pass" "$fail"
[ "$fail" -eq 0 ]
