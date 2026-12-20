#!/usr/bin/env bash
# Scripted checks of the Linux settings prototype. It starts the prototype, works its form and
# reads the form, the sites file and the log. A second part starts it from the tray prototype.
#
# Two ways to run it:
#   check.sh            on the display of this session, on a private session bus
#   check.sh headless   on a private display with a small window manager, for a machine with no desktop
#
# The form is worked through the program's own command channel: a second copy hands its command
# line to the first, which does what a click would cause. On the private display the script also
# sends real keys with xdotool, because nobody else is using that display.
#
# On the display of a session the window really appears while the checks run.
set -u

here="$(cd "$(dirname "$0")" && pwd)"
bin="$here/build/pulsa-settings-prototype"
tray_bin="$here/../tray-linux/build/pulsa-tray-prototype"
out="$here/build/check"
mode="${1:-session}"

[ -x "$bin" ] || { echo "build it first: $bin is missing"; exit 2; }
[ -x "$tray_bin" ] || { echo "build the tray prototype first: $tray_bin is missing"; exit 2; }
case "$out" in *' '*) echo "the output folder must have no space in its path: $out"; exit 2 ;; esac
command -v dbus-run-session >/dev/null 2>&1 || { echo "dbus-run-session is not installed"; exit 2; }

# The private bus has no accessibility bus, and the toolkit would start one there. The checks read no
# accessibility tree, so it stays off.
export GTK_A11Y=none

case "$mode" in
  session) exec dbus-run-session -- bash "$0" run ;;
  headless)
    command -v xvfb-run >/dev/null 2>&1 || { echo "xvfb-run is not installed"; exit 2; }
    exec xvfb-run -a -s '-screen 0 1280x800x24' dbus-run-session -- bash "$0" run-headless
    ;;
  run) real_keys=0 ;;
  run-headless)
    real_keys=0
    export GDK_BACKEND=x11
    if command -v openbox >/dev/null 2>&1 && command -v xdotool >/dev/null 2>&1; then
      openbox >/dev/null 2>&1 &
      window_manager=$!
      real_keys=1
      sleep 0.5
    fi
    ;;
  *) echo "usage: check.sh [session|headless]"; exit 2 ;;
esac
mkdir -p "$out"

pass=0
fail=0
skipped=0
expect() { # name, 0 for success, detail
  if [ "$2" -eq 0 ]; then
    pass=$((pass + 1)); printf 'PASS  %s  %s\n' "$1" "${3:-}"
  else
    fail=$((fail + 1)); printf 'FAIL  %s  %s\n' "$1" "${3:-}"
  fi
}
skip() { skipped=$((skipped + 1)); printf 'SKIP  %s  %s\n' "$1" "${2:-}"; }
has() { # file, extended regular expression, tries of 0.1 s
  local tries="${3:-40}"
  while [ "$tries" -gt 0 ]; do
    grep -E -q -- "$2" "$1" 2>/dev/null && return 0
    sleep 0.1
    tries=$((tries - 1))
  done
  return 1
}
code() { # the exit status of a command, as text
  "$@" >/dev/null 2>&1
  echo $?
}
ended() { # process id, tries of 0.1 s: 0 when the process is gone
  local tries="${2:-40}"
  while kill -0 "$1" 2>/dev/null && [ "$tries" -gt 0 ]; do
    sleep 0.1
    tries=$((tries - 1))
  done
  ! kill -0 "$1" 2>/dev/null
}
site_lines() { grep -v -e '^#' -e '^$' "$1"; }
count_lines() { site_lines "$1" | wc -l | tr -d ' '; }
write_sites() { # invented sites on documentation addresses, never a real host or a real port
  printf 'home-ssh\thost1.example.org\t7001/udp 7002/udp 7003/udp\t22/tcp\n' > "$1"
  printf 'lab-vpn\t192.0.2.10\t8001/tcp 8002/tcp\t\n' >> "$1"
  printf 'office\t2001:db8::10\t9001/udp 9002/tcp 9003/udp\t443/tcp\n' >> "$1"
}
secrets='(^|[^0-9])(7001|7002|7003|7100|7200|8001|8002|9001|9002|9003)([^0-9]|$)|example\.org|192\.0\.2\.|2001:db8'

# The form of the running prototype. A command returns when the form has done it.
send() { "$bin" --send "$1"; }
form="$out/form.txt"
read_form() {
  rm -f "$form"
  send "dump $form"
}
field() { sed -n "s/^$1=//p" "$form"; }
status_is() { # extended regular expression that the status line must match
  read_form
  field status | grep -E -q -- "$1"
}
fill() { # name, host, sequence, probe
  send "set name $1"; send "set host $2"; send "set sequence $3"; send "set probe $4"
}
pid=""
tray_pid=""
stand_in=""
stop_all() {
  for one in "$pid" "$tray_pid" "$stand_in" "${window_manager:-}"; do
    [ -n "$one" ] && kill "$one" 2>/dev/null
  done
}
trap stop_all EXIT

# --- part 1: the settings program by itself ------------------------------------------------
echo '== the settings program by itself'
sites="$out/sites.txt"
log="$out/settings.log"
write_sites "$sites"
: > "$log"

"$bin" --sites-file "$sites" --log "$log" --no-activate &
pid=$!
has "$log" 'window: shown'
expect 'starts as a normal user' "$(code grep -E -q 'start: uid=[1-9][0-9]* euid=[1-9]' "$log")" "$(grep 'start:' "$log" | tail -1 | cut -d' ' -f2-)"
has "$log" 'file: loaded sites=3 ignored_lines=0'
expect 'reads the sites file' $?
read_form
expect 'its window is shown' "$(code test "$(field visible)" = 1)" "$(grep 'window: shown' "$log" | tail -1 | cut -d' ' -f2-)"
expect 'lists the sites of the file' "$(code test "$(field list)" = 'home-ssh,lab-vpn,office')" "$(field list)"
send "walk $form"
expect 'the Tab key walks the form in reading order' "$(code test "$(field tab_order)" = 'list,add,remove,name,host,sequence,show,probe,close,save')" "$(field tab_order)"
expect 'and stops once in the list' "$(code test "$(field list_stops)" -eq 1)" "$(field list_stops) stops, on GTK $(sed -n 's/.* gtk=//p' "$log" | head -1)"
send 'click add'
read_form
expect 'Enter in a field is the Save button' "$(code test "$(field default_button)" = save)"

send 'select home-ssh'
read_form
expect 'choosing a site fills the form' "$(code test "$(field name) $(field host) $(field probe)" = 'home-ssh host1.example.org 22/tcp')"
expect 'the sequence is in a field that hides what it holds' "$(code test "$(field sequence_field)" = hidden)"
send 'click show'
read_form
expect 'the sequence shows when asked' "$(code test "$(field sequence_field) $(field sequence)" = 'shown 7001/udp 7002/udp 7003/udp')"
send "picture $out/form-light.png"
send 'appearance dark'
sleep 0.3
send "picture $out/form-dark.png"
send 'appearance light'
send 'click show'
read_form
expect 'and hides again, with its text kept' "$(code test "$(field sequence_field) $(field sequence)" = 'hidden 7001/udp 7002/udp 7003/udp')"
expect 'the window draws itself, in the light and in the dark appearance' "$(code test -s "$out/form-light.png" -a -s "$out/form-dark.png")"

send 'set host host2.example.org'
send 'click save'
status_is '^Saved\.$'
saved=$?
expect 'an edit is saved to the file' "$(code test "$saved" -eq 0 -a "$(site_lines "$sites" | head -1)" = "$(printf 'home-ssh\thost2.example.org\t7001/udp 7002/udp 7003/udp\t22/tcp')")" "$(field status)"
expect 'the file is replaced whole: no temporary file is left' "$(code test "$(find "$out" -name 'sites.txt*' | wc -l)" -eq 1)"

send 'click add'
read_form
expect 'Add empties the form' "$(code test -z "$(field name)$(field host)$(field selected)")"
fill 'extra' '192.0.2.20' '7100/udp   7200/tcp' ''
send 'click save'
expect 'a new site is saved, with its sequence in one form' "$(code test "$(count_lines "$sites")" -eq 4 -a "$(site_lines "$sites" | tail -1)" = "$(printf 'extra\t192.0.2.20\t7100/udp 7200/tcp\t')")"
read_form
expect 'the list follows' "$(code test "$(field list)" = 'home-ssh,lab-vpn,office,extra')" "$(field list)"

before="$(sha256sum "$sites")"
send 'click add'
fill 'office' '192.0.2.30' '7100/udp' ''
send 'click save'
status_is 'already exists'
expect 'a name that exists is refused' $? "$(field status)"
fill 'Bad Name' '192.0.2.30' '7100/udp' ''
send 'click save'
status_is '^Name:'
expect 'a name outside the allowed characters is refused' $? "$(field status)"
fill 'bad' '192.0.2.30' '7001 7002/udp' ''
send 'click save'
status_is 'step 1'
expect 'a step without a protocol is refused, and the message names the step' $? "$(field status)"
fill 'bad' '192.0.2.30' '7001/udp 70000/tcp' ''
send 'click save'
status_is 'step 2'
expect 'a port out of range is refused, and the message names the step' $? "$(field status)"
send "picture $out/form-refused.png"
fill 'bad' '192.0.2.30' '7001/udp' '53/udp'
send 'click save'
status_is '^Probe:'
expect 'a probe that is not TCP is refused' $? "$(field status)"
expect 'a refused form changes nothing in the file' "$(code test "$(sha256sum "$sites")" = "$before")"

send 'select lab-vpn'
send 'click remove'
read_form
asked="$(field question)"
send 'answer no'
expect 'Remove asks first, and Cancel keeps the site' "$(code test "$asked" = 'Remove lab-vpn?' -a "$(count_lines "$sites")" -eq 4)" "$asked"
send 'click remove'
send 'answer yes'
expect 'Remove removes it' "$(code test "$(count_lines "$sites")" -eq 3 -a "$(site_lines "$sites" | grep -c '^lab-vpn')" -eq 0)"

"$bin" --sites-file "$sites" --no-activate
second=$?
expect 'a second copy hands over to the first and leaves' "$(code test "$second" -eq 3 -a "$(grep -c 'instance: a second copy asked for the window' "$log")" -eq 1)" "exit code $second"

send 'select office'
send 'set host 2001:db8::20'
send 'key return'
has "$log" 'site: saved name=office'
keyed=$?
expect 'the default button saves' "$(code test "$keyed" -eq 0 -a "$(site_lines "$sites" | grep -c "$(printf '^office\t2001:db8::20\t')")" -eq 1)"
send 'key escape'
ended "$pid"
gone=$?
wait "$pid" 2>/dev/null
status=$?
has "$log" 'stop: closed'
stopped=$?
expect 'closing the window ends the program' "$(code test "$gone" -eq 0 -a "$status" -eq 0 -a "$stopped" -eq 0)" "exit code $status"
pid=""
expect 'the log names sites and holds no host and no port' "$(code test "$(grep -E -c -- "$secrets" "$log")" -eq 0 -a "$(grep -c 'site: saved name=extra steps=2' "$log")" -eq 1)"

# --- part 2: real keys, where the display is this script's own ------------------------------
echo
echo '== real keys on a private display'
if [ "$real_keys" -eq 1 ]; then
  keys_log="$out/settings-keys.log"
  write_sites "$sites"
  : > "$keys_log"
  "$bin" --sites-file "$sites" --log "$keys_log" &
  pid=$!
  has "$keys_log" 'window: shown'
  window="$(xdotool search --sync --onlyvisible --name 'Pulsa settings prototype' | head -1)"
  xdotool windowactivate --sync "$window"
  key() { xdotool key --clearmodifiers "$@"; sleep 0.25; }
  read_form
  expect 'the window takes the focus when it is not told otherwise' "$(code test "$(field active)" = 1)"

  send 'select home-ssh'
  key alt+n
  walked=''
  for _ in 1 2 3 4 5 6 7 8 9 10; do
    read_form
    walked="$walked$(field focus) "
    key Tab
  done
  expect 'Alt and a letter jumps to its field, and Tab walks on from there' "$(code test "$walked" = 'name host sequence show probe close save list add remove ')" "$walked"

  key alt+h
  key ctrl+a
  xdotool type --delay 20 'host3.example.org'
  sleep 0.3
  read_form
  expect 'typing reaches the field' "$(code test "$(field focus) $(field host)" = 'host host3.example.org')" "$(field host)"
  key ctrl+a
  key ctrl+c
  key alt+p
  key ctrl+a
  key ctrl+v
  read_form
  expect 'a visible field can be copied and pasted' "$(code test "$(field probe)" = 'host3.example.org')" "the paste left: $(field probe)"
  key alt+e
  key ctrl+a
  key ctrl+c
  key alt+p
  key ctrl+a
  key ctrl+v
  read_form
  expect 'the hidden sequence cannot be copied out of its field' "$(code test "$(field probe)" = 'host3.example.org')" "the paste left: $(field probe)"
  send 'set probe 22/tcp'
  key Return
  has "$keys_log" 'site: saved name=home-ssh'
  expect 'Enter saves' "$(code test $? -eq 0 -a "$(site_lines "$sites" | grep -c "$(printf '^home-ssh\thost3.example.org\t')")" -eq 1)"
  key alt+r
  sleep 0.3
  read_form
  asked="$(field question)"
  key Return
  sleep 0.3
  expect 'Alt+R asks to remove, and Enter there keeps the site' "$(code test "$asked" = 'Remove home-ssh?' -a "$(count_lines "$sites")" -eq 3)" "$asked"
  key Escape
  ended "$pid"
  expect 'Escape closes the window, and the program ends' $?
  pid=""
else
  skip 'real keys' 'only on the private display of the headless run, with a window manager and xdotool'
fi

# --- part 3: started from the tray ---------------------------------------------------------
echo
echo '== started from the tray'
sites2="$out/sites-tray.txt"
tray_log="$out/tray.log"
tray_ctl="$out/tray.sock"
log2="$out/settings-from-tray.log"
write_sites "$sites2"
: > "$tray_log"
: > "$log2"
tray_send() { "$tray_bin" --control "$tray_ctl" --send "$1"; }

# The private bus has no tray. The tray prototype brings a stand-in for the part that lists items.
"$tray_bin" --stand-in-watcher &
stand_in=$!
sleep 0.3
"$tray_bin" --log "$tray_log" --control "$tray_ctl" --sites-file "$sites2" --settings "$bin" --settings-args "--no-activate --log $log2" &
tray_pid=$!
name="org.kde.StatusNotifierItem-$tray_pid-1"
layout() { busctl --user call -- "$name" /MenuBar com.canonical.dbusmenu GetLayout iias 0 -1 0 2>/dev/null; }
has "$tray_log" 'control: socket bound=true'
has "$tray_log" 'sites: loaded count=3 from the file'
expect 'the tray takes its sites from the file' $?

layout | grep -q '"label" s "Settings'
expect 'the tray menu has a Settings entry' $?
busctl --user call -- "$name" /MenuBar com.canonical.dbusmenu Event isvu 9 clicked s "" 0 >/dev/null 2>&1
has "$tray_log" 'host: Event id=9 event=clicked' && has "$tray_log" 'settings: started waiting=1'
expect 'a click on it, as a tray host sends it, starts the settings program' $?
has "$log2" 'window: shown' 60
read_form
expect 'as a process of its own, on the same file' "$(code test "$(field list)" = 'home-ssh,lab-vpn,office' -a "$(pgrep -c -f -- "$bin --sites-file $sites2")" -eq 1)"

tray_send 'open home-ssh'
has "$tray_log" 'home-ssh -> open' 60
expect 'the tray keeps working while the window is open' $?

tray_send 'settings'
has "$tray_log" 'settings: already running' && has "$log2" 'instance: a second copy asked for the window'
expect 'asking again starts no second window' "$(code test $? -eq 0 -a "$(pgrep -c -f -- "$bin --sites-file $sites2")" -eq 1)"

send 'click add'
fill 'garage' '192.0.2.40' '7100/udp 7200/udp' ''
send 'click save'
send 'select lab-vpn'
send 'click remove'
send 'answer yes'
send 'click close'
has "$tray_log" 'settings: ended exit=0' 60
expect 'the tray sees the settings program end' $?
has "$tray_log" 'sites: reloaded count=3 added=1 removed=1'
expect 'and reloads the sites: one added, one removed' $?
layout > "$out/menu-after.txt"
grep -q '"garage: unknown"' "$out/menu-after.txt" && ! grep -q 'lab-vpn' "$out/menu-after.txt"
expect 'the menu shows the edited list' $?
grep -q '"home-ssh: open"' "$out/menu-after.txt"
expect 'a site that stayed keeps its state' $?

tray_send 'quit'
ended "$tray_pid"
expect 'the tray quits' $?
tray_pid=""
expect 'neither log holds a host or a port' "$(code test "$(cat "$tray_log" "$log2" | grep -E -c -- "$secrets")" -eq 0)"

echo
echo "$pass passed, $fail failed, $skipped skipped"
[ "$fail" -eq 0 ]
