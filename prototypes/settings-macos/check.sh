#!/usr/bin/env bash
# Scripted checks of the macOS settings prototype. It starts the prototype through LaunchServices,
# works its form through its command channel and reads the form, the sites file and the log.
# A second part starts it from the tray prototype.
#
# Working a form from another process needs the accessibility permission, which a person grants
# by hand. So the commands do, from inside, what a click or a key would do: they press the button
# itself and send the key to the window. A real click and a real key are manual checks.
#
# The window really appears while the checks run, behind the application in use, and so does an
# icon in the Dock.
set -u

here="$(cd "$(dirname "$0")" && pwd)"
app="$here/build/PulsaSettingsPrototype.app"
bin="$app/Contents/MacOS/pulsa-settings-prototype"
tray_app="$here/../tray-macos/build/PulsaTrayPrototype.app"
tray_bin="$tray_app/Contents/MacOS/pulsa-tray-prototype"
out="$here/build/check"
sock="/tmp/pulsa-settings-prototype-$$.sock" # short on purpose: a socket path holds 104 bytes

[ -x "$bin" ] || { echo "build it first: $bin is missing"; exit 2; }
[ -x "$tray_bin" ] || { echo "build the tray prototype first: $tray_bin is missing"; exit 2; }
case "$out" in *' '*) echo "the output folder must have no space in its path: $out"; exit 2 ;; esac
mkdir -p "$out"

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
  local tries="${3:-40}"
  while [ "$tries" -gt 0 ]; do
    grep -E -q -- "$2" "$1" && return 0
    sleep 0.1
    tries=$((tries - 1))
  done
  return 1
}
code() { # the exit status of a command, as text
  "$@" >/dev/null 2>&1
  echo $?
}
gone() { # pattern of a command line, tries of 0.1 s: 0 when no such process is left
  local tries="${2:-40}"
  while [ "$tries" -gt 0 ]; do
    pgrep -f -- "$1" >/dev/null 2>&1 || return 0
    sleep 0.1
    tries=$((tries - 1))
  done
  return 1
}
copies() { pgrep -f -- "$1" 2>/dev/null | wc -l | tr -d ' '; }
site_lines() { grep -v -e '^#' -e '^$' "$1"; }
count_lines() { site_lines "$1" | wc -l | tr -d ' '; }
write_sites() { # invented sites on documentation addresses, never a real host or a real port
  printf 'home-ssh\thost1.example.org\t7001/udp 7002/udp 7003/udp\t22/tcp\n' > "$1"
  printf 'lab-vpn\t192.0.2.10\t8001/tcp 8002/tcp\t\n' >> "$1"
  printf 'office\t2001:db8::10\t9001/udp 9002/tcp 9003/udp\t443/tcp\n' >> "$1"
}
secrets='(^|[^0-9])(7001|7002|7003|7100|7200|8001|8002|9001|9002|9003)([^0-9]|$)|example\.org|192\.0\.2\.|2001:db8'

# The form of the running prototype.
send() { "$bin" --send "$sock" "$1" && sleep 0.15; }
form="$out/form.txt"
read_form() {
  rm -f "$form"
  "$bin" --send "$sock" "dump $form"
  local tries=40
  while [ ! -f "$form" ] && [ "$tries" -gt 0 ]; do sleep 0.1; tries=$((tries - 1)); done
}
field() { sed -n "s/^$1=//p" "$form"; }
status_is() { # extended regular expression that the status line must match
  read_form
  field status | grep -E -q -- "$1"
}
fill() { # name, host, sequence, probe
  send "set name $1"; send "set host $2"; send "set sequence $3"; send "set probe $4"
}

# --- part 1: the settings program by itself ------------------------------------------------
echo '== the settings program by itself'
sites="$out/sites.txt"
log="$out/settings.log"
err="$out/stderr.log"
write_sites "$sites"
: > "$log"
: > "$err"

checker="$(xcode-select -p 2>/dev/null)/usr/lib/libMainThreadChecker.dylib"
if [ -f "$checker" ]; then
  open -n -g "$app" --stderr "$err" --stdout "$err" --env "DYLD_INSERT_LIBRARIES=$checker" --args --sites-file "$sites" --log "$log" --control "$sock" --no-activate
else
  open -n -g "$app" --stderr "$err" --stdout "$err" --args --sites-file "$sites" --log "$log" --control "$sock" --no-activate
fi
mine="$bin --sites-file $sites"

has "$log" 'start: root=0 policy=regular'
expect 'starts from LaunchServices, not as root' $? "$(grep 'start:' "$log" | tail -1)"
has "$log" 'file: loaded sites=3 ignored_lines=0'
expect 'reads the sites file' $?
has "$log" 'control: listening'
read_form
expect 'its window is shown' "$(code test "$(field visible)" = 1)" "$(grep 'window: built' "$log" | tail -1)"
expect 'does not become the active application when asked not to' "$(code test "$(field active)" = 0)"
expect 'lists the sites of the file' "$(code test "$(field list)" = 'home-ssh,lab-vpn,office')" "$(field list)"
asn="$(lsappinfo find pid="$(pgrep -f -- "$mine" | head -1)" 2>/dev/null)"
kind="$(lsappinfo info "$asn" 2>/dev/null | sed -n 's/.*type="\([A-Za-z]*\)".*/\1/p' | head -1)"
expect 'the system lists it as an application of its own, with a Dock icon' "$(code test "$kind" = Foreground)" "type $kind"
loop="$(field key_loop)"
case "$loop" in *name*host*sequence*probe*) order=0 ;; *) order=1 ;; esac
expect 'the Tab key walks the fields in reading order' "$order" "$loop, with keyboard navigation $(field keyboard_navigation)"

send 'select home-ssh'
read_form
expect 'choosing a site fills the form' "$(code test "$(field name) $(field host) $(field probe)" = 'home-ssh host1.example.org 22/tcp')"
expect 'the sequence is in a field that hides what it holds' "$(code test "$(field sequence_field)" = hidden)"
send 'click show'
read_form
expect 'the sequence shows when asked' "$(code test "$(field sequence_field) $(field sequence)" = 'shown 7001/udp 7002/udp 7003/udp')"
send "picture $out/form-light.png"
send 'appearance dark'
send "picture $out/form-dark.png"
send 'appearance system'
send 'click show'
read_form
expect 'and hides again, with its text kept' "$(code test "$(field sequence_field) $(field sequence)" = 'hidden 7001/udp 7002/udp 7003/udp')"
has "$log" 'picture: written=1' && [ -s "$out/form-light.png" ] && [ -s "$out/form-dark.png" ]
expect 'the window draws itself, in the light and in the dark appearance' $?

send 'set host host2.example.org'
send 'click save'
status_is '^Saved\.$'
saved=$?
expect 'an edit is saved to the file' "$(code test "$saved" -eq 0 -a "$(site_lines "$sites" | head -1)" = "$(printf 'home-ssh\thost2.example.org\t7001/udp 7002/udp 7003/udp\t22/tcp')")" "$(field status)"
expect 'the file is replaced whole: no temporary file is left' "$(code test ! -e "$sites.tmp")"

send 'click add'
read_form
expect 'Add empties the form' "$(code test -z "$(field name)$(field host)$(field selected)")"
fill 'extra' '192.0.2.20' '7100/udp   7200/tcp' ''
send 'click save'
expect 'a new site is saved, with its sequence in one form' "$(code test "$(count_lines "$sites")" -eq 4 -a "$(site_lines "$sites" | tail -1)" = "$(printf 'extra\t192.0.2.20\t7100/udp 7200/tcp\t')")"
read_form
expect 'the list follows' "$(code test "$(field list)" = 'home-ssh,lab-vpn,office,extra')" "$(field list)"

before="$(shasum "$sites")"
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
expect 'a refused form changes nothing in the file' "$(code test "$(shasum "$sites")" = "$before")"

send 'select lab-vpn'
send 'click remove'
read_form
asked="$(field question)"
send 'answer no'
sleep 0.5
expect 'Remove asks first, and the first answer keeps the site' "$(code test "$asked" = 'Remove lab-vpn?' -a "$(count_lines "$sites")" -eq 4)" "$asked"
send 'click remove'
sleep 0.3
send 'answer yes'
has "$log" 'site: remove asked name=lab-vpn answer=yes'
sleep 0.3
expect 'the other answer removes it' "$(code test "$(count_lines "$sites")" -eq 3 -a "$(site_lines "$sites" | grep -c '^lab-vpn')" -eq 0)"

open -g "$app"
has "$log" 'instance: asked again for the window'
again=$?
expect 'asked for a second time, the system hands over to the copy that runs' "$(code test "$again" -eq 0 -a "$(copies "$mine")" -eq 1)" "$(copies "$mine") copy"

send 'select office'
send 'set host 2001:db8::20'
send 'key return'
has "$log" 'key: return taken=1' && has "$log" 'site: saved name=office'
keyed=$?
expect 'Return is the key of Save' "$(code test "$keyed" -eq 0 -a "$(site_lines "$sites" | grep -c "$(printf '^office\t2001:db8::20\t')")" -eq 1)"
send 'key escape'
gone "$mine" && has "$log" 'stop: closed'
expect 'Escape is the key of Close, and the program ends with its window' $?
expect 'the log names sites and holds no host and no port' "$(code test "$(grep -E -c -- "$secrets" "$log")" -eq 0 -a "$(grep -c 'site: saved name=extra steps=2' "$log")" -eq 1)"
if [ -f "$checker" ]; then
  expect 'the Main Thread Checker reports nothing' "$(code test "$(grep -c 'Main Thread Checker' "$err")" -eq 0)"
fi
pkill -f -- "$mine" 2>/dev/null

# --- part 2: started from the tray ---------------------------------------------------------
echo
echo '== started from the tray'
sites2="$out/sites-tray.txt"
tray_log="$out/tray.log"
log2="$out/settings-from-tray.log"
tray_sock="/tmp/pulsa-tray-prototype-$$.sock"
sock="/tmp/pulsa-settings-prototype-$$-b.sock"
write_sites "$sites2"
: > "$tray_log"
: > "$log2"
tray_send() { "$tray_bin" --send "$tray_sock" "$1" && sleep 0.15; }
tray_mine="$tray_bin --log $tray_log"
child="$bin --sites-file $sites2"

open -n -g "$tray_app" --args --log "$tray_log" --control "$tray_sock" --sites-file "$sites2" --settings "$app" --settings-args "--no-activate --log $log2 --control $sock"
has "$tray_log" 'sites: loaded count=3 from the file'
expect 'the tray takes its sites from the file' $?
has "$tray_log" 'control: listening'

tray_send 'dump'
has "$tray_log" 'menu-item: Settings…'
expect 'the tray menu has a Settings entry' $?
tray_send 'choose Settings…'
has "$tray_log" 'menu: command=5' && has "$tray_log" 'settings: started waiting=1' 80
expect 'choosing it starts the settings program' $?
has "$log2" 'file: loaded sites=3' 60
expect 'as an application of its own, on the same file' "$(code test $? -eq 0 -a "$(copies "$child")" -eq 1)"

tray_send 'open home-ssh'
has "$tray_log" 'home-ssh -> open'
expect 'the tray keeps working while the window is open' $?

tray_send 'settings'
has "$tray_log" 'settings: already running' && has "$log2" 'instance: asked again for the window' 60
expect 'asking again starts no second window' "$(code test $? -eq 0 -a "$(copies "$child")" -eq 1)"

has "$log2" 'control: listening'
send 'click add'
fill 'garage' '192.0.2.40' '7100/udp 7200/udp' ''
send 'click save'
send 'select lab-vpn'
send 'click remove'
sleep 0.3
send 'answer yes'
has "$log2" 'site: remove asked name=lab-vpn answer=yes'
send 'click close'
has "$tray_log" 'settings: ended' 80
expect 'the tray sees the settings program end' $?
has "$tray_log" 'sites: reloaded count=3 added=1 removed=1'
expect 'and reloads the sites: one added, one removed' $?
tray_send 'dump'
sleep 0.3
awk '/command: dump/{n++} n==2' "$tray_log" > "$out/menu-after.txt"
grep -q 'menu-item: garage: unknown' "$out/menu-after.txt" && ! grep -q 'menu-item: lab-vpn' "$out/menu-after.txt"
expect 'the menu shows the edited list' $?
grep -q 'menu-item: home-ssh: open' "$out/menu-after.txt"
expect 'a site that stayed keeps its state' $?

tray_send 'quit'
gone "$tray_mine"
expect 'the tray quits' $?
expect 'neither log holds a host or a port' "$(code test "$(cat "$tray_log" "$log2" | grep -E -c -- "$secrets")" -eq 0)"
# Only the copies this script started, by their own command lines.
pkill -f -- "$tray_mine" 2>/dev/null
pkill -f -- "$child" 2>/dev/null

echo
echo "$pass passed, $fail failed"
[ "$fail" -eq 0 ]
