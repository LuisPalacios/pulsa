#!/usr/bin/env bash
# Scripted checks of the Linux tray prototype. It starts the prototype, drives it through its
# command channel and reads the result from outside the process, with busctl: the watcher's
# list, the item's properties, the menu layout, and what a "clicked" event does.
#
# Three parts:
#   session   on the session bus as it is, with whatever watcher and host it has
#   private   on a private bus, with no watcher and then a stand-in one that comes and goes
#   network   in a private network namespace, where real link and address changes are free
#
# It cannot stand in for a person: whether a host draws the icon, a real click, a panel restart
# and a resume from sleep are in the README as manual checks.
set -u

here="$(cd "$(dirname "$0")" && pwd)"
bin="$here/build/pulsa-tray-prototype"
out="$here/build/check"
results="$out/results.txt"
part="${1:-all}"
item_interface=org.kde.StatusNotifierItem
menu_interface=com.canonical.dbusmenu
watcher=org.kde.StatusNotifierWatcher
pid=""
name=""
log=""
ctl=""

pass() { printf 'PASS  %s  %s\n' "$1" "${2:-}" | tee -a "$results"; }
fail() { printf 'FAIL  %s  %s\n' "$1" "${2:-}" | tee -a "$results"; }
skip() { printf 'SKIP  %s  %s\n' "$1" "${2:-}" | tee -a "$results"; }

# check NAME COMMAND...: passes when the command succeeds.
check() {
  local title="$1"
  shift
  if "$@" >/dev/null 2>&1; then pass "$title"; else fail "$title"; fi
}

# same NAME WANT GOT: passes when both texts are equal, and shows what it got.
same() {
  if [ "$2" = "$3" ]; then pass "$1" "$3"; else fail "$1" "want=$2 got=$3"; fi
}

wait_log() { # PATTERN [SECONDS]
  local tries=$(( ${2:-5} * 10 ))
  while [ "$tries" -gt 0 ]; do
    grep -q -E -- "$1" "$log" 2>/dev/null && return 0
    sleep 0.1
    tries=$((tries - 1))
  done
  return 1
}

log_count() { grep -c -E -- "$1" "$log" 2>/dev/null || true; }
send() { "$bin" --control "$ctl" --send "$1"; }
item_prop() { busctl --user get-property "$name" /StatusNotifierItem "$item_interface" "$1" 2>/dev/null; }
layout() { busctl --user call -- "$name" /MenuBar "$menu_interface" GetLayout iias 0 -1 0 2>/dev/null; }
layout_has() { layout | grep -q -E -- "$1"; }
revision() { layout | cut -d' ' -f2; }
walked_to() { wait_log "$1 -> $2" 5 && grep -q -- "$1 -> knocking" "$log" && grep -q -- "$1 -> verifying" "$log"; }
site_labels() { layout | grep -o -E '"[a-z0-9-]+: (unknown|closed|knocking|verifying|open)"' | tr -d '"' | tr '\n' ',' | sed 's/,$//'; }
# The identifier of the first menu entry with this label, read from the layout.
menu_id() { layout | grep -o -E "[0-9]+ [0-9]+ \"label\" s \"$1\"" | head -1 | cut -d' ' -f1; }
# What a host sends when the user chooses an entry.
click() { busctl --user call -- "$name" /MenuBar "$menu_interface" Event isvu "$1" clicked s "" 0 >/dev/null 2>&1; }
# Alpha, red, green and blue of pixel (8, 8) of the 16-pixel pixmap: byte 544 of the first array.
centre_pixel() { item_prop IconPixmap | awk '{ print $550, $551, $552, $553 }'; }
watcher_items() { busctl --user get-property "$watcher" /StatusNotifierWatcher "$watcher" RegisteredStatusNotifierItems 2>/dev/null; }

start_prototype() { # LOG-NAME [WRAPPER...]
  log="$out/$1.log"
  ctl="$out/$1.sock"
  shift
  : > "$log"
  "$@" "$bin" --log "$log" --control "$ctl" &
  pid=$!
  name="org.kde.StatusNotifierItem-$pid-1"
  wait_log 'control: socket bound=true'
}

stop_prototype() {
  [ -n "$pid" ] || return 0
  if kill -0 "$pid" 2>/dev/null; then
    send quit
    local tries=30
    while kill -0 "$pid" 2>/dev/null && [ "$tries" -gt 0 ]; do
      sleep 0.1
      tries=$((tries - 1))
    done
    kill "$pid" 2>/dev/null
  fi
  pid=""
}

session_part() {
  local uid monitor_pid before
  uid="$(id -u)"
  start_prototype session
  trap stop_prototype EXIT

  check "runs as a normal user" test "$uid" -ne 0
  check "holds no capability" grep -q -E "start: uid=$uid euid=$uid cap_eff=0+ cap_prm=0+\$" "$log"
  check "owns a name of the form the hosts expect" busctl --user status "$name"
  check "netlink route socket opens without privilege" grep -q 'monitor: netlink socket=true groups_bound=true watched=true' "$log"
  if grep -q 'power: system bus and PrepareForSleep match=ok' "$log"; then
    pass "listens for suspend and resume on the system bus"
  else
    skip "listens for suspend and resume on the system bus" "$(grep 'power:' "$log" | cut -d' ' -f2-)"
  fi

  if busctl --user status "$watcher" >/dev/null 2>&1; then
    check "registers with the session's watcher" wait_log "watcher: registered as $name"
    same "the watcher lists the item" yes "$(watcher_items | grep -q -F "$name" && echo yes || echo no)"
    if grep -q 'host_registered=true' "$log"; then
      check "a host reads the item's properties" wait_log 'host: first read of org.kde.StatusNotifierItem.IconPixmap' 3
      check "a host asks for the menu layout" wait_log 'host: GetLayout parent=0 depth=-1 names=\[[a-z,-]+\]' 3
    else
      skip "a host reads the item and its menu" "the watcher reports no host"
    fi
  else
    skip "registers with the session's watcher" "this session bus has no watcher"
    check "says that there is no tray and keeps running" wait_log 'watcher: registration failed .*still running'
  fi

  same "Id read from outside" 's "pulsa-tray-prototype"' "$(item_prop Id)"
  same "Category read from outside" 's "ApplicationStatus"' "$(item_prop Category)"
  same "Status read from outside" 's "Active"' "$(item_prop Status)"
  same "Menu read from outside" 'o "/MenuBar"' "$(item_prop Menu)"
  same "ItemIsMenu read from outside" 'b true' "$(item_prop ItemIsMenu)"
  same "ToolTip read from outside" '(sa(iiay)ss) "" 0 "Pulsa prototype" "Pulsa prototype: 0 open, 0 closed, 3 unknown"' "$(item_prop ToolTip)"

  same "pixmap route: five sizes, 16 pixels first" 'a(iiay) 5 16 16 1024' "$(item_prop IconPixmap | cut -d' ' -f1-5)"
  same "pixmap route: no icon name" 's ""' "$(item_prop IconName)"
  same "icon state unknown, pixel in A R G B order" '255 140 140 140' "$(centre_pixel)"

  busctl --user --match "type='signal',sender='$name'" monitor > "$out/signals.txt" 2>/dev/null &
  monitor_pid=$!
  sleep 0.5

  send "icons name"
  wait_log 'icon: state=unknown route=name'
  same "name route: a theme icon name" 's "dialog-question"' "$(item_prop IconName)"
  same "name route: no pixmap" 'a(iiay) 0' "$(item_prop IconPixmap)"
  send "icons pixmap"
  wait_log 'icon: state=unknown route=pixmap'
  same "back to the pixmap route" 'a(iiay) 5 16 16 1024' "$(item_prop IconPixmap | cut -d' ' -f1-5)"

  same "one menu entry per site" 'home-ssh: unknown,lab-vpn: unknown,office: unknown' "$(site_labels)"
  check "a site that is not open offers Open and Check now" layout_has '"home-ssh: unknown" "children-display" s "submenu" 2 \(ia\{sv\}av\) [0-9]+ 1 "label" s "Open" 0 \(ia\{sv\}av\) [0-9]+ 1 "label" s "Check now"'
  check "the summary line is disabled" layout_has '"label" s "Pulsa prototype: 0 open, 0 closed, 3 unknown" "enabled" b false'

  before="$(revision)"
  send "add extra"
  send "remove lab-vpn"
  wait_log 'sites: removed lab-vpn'
  same "the menu follows an added and a removed site" 'home-ssh: unknown,office: unknown,extra: unknown' "$(site_labels)"
  check "the layout revision grows" test "$(revision)" -gt "$before"

  click "$(menu_id Open)"
  check "a clicked event starts the action" wait_log 'host: Event id=[0-9]+ event=clicked'
  check "icon state busy" wait_log 'icon: state=busy'
  same "busy seen from outside" '255 232 163 23' "$(centre_pixel)"
  check "the site reaches open through knocking and verifying" walked_to home-ssh open
  check "icon state open" wait_log 'icon: state=open'
  same "open seen from outside" '255 46 182 92' "$(centre_pixel)"
  check "the open site offers Close, Knock again and Check now" layout_has '"home-ssh: open" "children-display" s "submenu" 3 \(ia\{sv\}av\) [0-9]+ 1 "label" s "Close" 0 \(ia\{sv\}av\) [0-9]+ 1 "label" s "Knock again" 0 \(ia\{sv\}av\) [0-9]+ 1 "label" s "Check now"'

  click "$(menu_id Close)"
  wait_log 'home-ssh -> closed'
  send "check office"
  wait_log 'office -> closed'
  send "check extra"
  check "icon state closed" wait_log 'icon: state=closed'
  same "closed seen from outside" '0 217 79 69' "$(centre_pixel)"
  send network
  check "a network change forgets every state" wait_log 'sites: all unknown, reason=simulated network change'
  same "unknown seen from outside" '255 140 140 140' "$(centre_pixel)"
  same "the tooltip follows" '(sa(iiay)ss) "" 0 "Pulsa prototype" "Pulsa prototype: 0 open, 0 closed, 3 unknown"' "$(item_prop ToolTip)"

  sleep 0.5
  kill "$monitor_pid" 2>/dev/null
  wait "$monitor_pid" 2>/dev/null
  check "NewIcon signals seen on the bus" test "$(grep -c 'Member=NewIcon' "$out/signals.txt")" -ge 4
  check "LayoutUpdated signals seen on the bus" test "$(grep -c 'Member=LayoutUpdated' "$out/signals.txt")" -ge 4
  check "NewToolTip signals seen on the bus" test "$(grep -c 'Member=NewToolTip' "$out/signals.txt")" -ge 1
  check "changed labels are announced by themselves" test "$(grep -c 'Member=ItemsPropertiesUpdated' "$out/signals.txt")" -ge 4

  click "$(menu_id Quit)"
  local tries=30
  while kill -0 "$pid" 2>/dev/null && [ "$tries" -gt 0 ]; do
    sleep 0.1
    tries=$((tries - 1))
  done
  same "Quit from the menu ends the process" gone "$(kill -0 "$pid" 2>/dev/null && echo alive || echo gone)"
  same "the bus name is released" gone "$(busctl --user status "$name" >/dev/null 2>&1 && echo held || echo gone)"
  if busctl --user status "$watcher" >/dev/null 2>&1; then
    sleep 0.5
    same "the watcher drops the item" no "$(watcher_items | grep -q -F "$name" && echo yes || echo no)"
  fi
  pid=""
}

private_part() {
  local stand_in
  start_prototype private
  trap stop_prototype EXIT
  check "no watcher: says that there is no tray" wait_log 'watcher: registration failed \(org.freedesktop.DBus.Error.ServiceUnknown\).*still running'
  same "no watcher: keeps running" alive "$(kill -0 "$pid" 2>/dev/null && echo alive || echo gone)"
  same "no watcher: the item still answers" 's "pulsa-tray-prototype"' "$(item_prop Id)"

  "$bin" --stand-in-watcher &
  stand_in=$!
  check "a watcher appears: registers by itself" wait_log "watcher: registered as $name"
  same "the stand-in watcher lists the item" "as 1 \"$name/StatusNotifierItem\"" "$(watcher_items)"
  kill "$stand_in"
  wait "$stand_in" 2>/dev/null
  check "the watcher goes away: says so" wait_log 'watcher: gone'
  "$bin" --stand-in-watcher &
  stand_in=$!
  sleep 1.5
  same "the watcher returns: registers again" 2 "$(log_count 'watcher: registered as')"
  same "the new watcher lists the item" "as 1 \"$name/StatusNotifierItem\"" "$(watcher_items)"
  stop_prototype
  kill "$stand_in" 2>/dev/null
  wait "$stand_in" 2>/dev/null
}

# Runs inside a private user and network namespace: this shell may change links there,
# and the prototype is started with every capability removed.
network_part() {
  PATH="$PATH:/usr/sbin:/sbin"
  start_prototype network setpriv --inh-caps=-all --ambient-caps=-all
  trap stop_prototype EXIT
  check "the prototype holds no capability in the namespace" grep -q -E 'start: .*cap_eff=0+ cap_prm=0+$' "$log"

  if ! ip link add pulsa-proto0 type dummy 2>/dev/null; then
    skip "real network changes" "no dummy link can be made here"
    stop_prototype
    return 0
  fi
  ip link set pulsa-proto0 up
  ip addr add 192.0.2.1/24 dev pulsa-proto0
  ip -6 addr add 2001:db8::1/64 dev pulsa-proto0 nodad
  check "raw link, address and route events arrive" wait_log 'monitor: raw event new-(link|address|route)'
  check "a burst becomes one network change" wait_log 'monitor: network changed, [0-9]+ raw events coalesced into one' 4
  sleep 2.5
  same "one change for the first burst" 1 "$(log_count 'monitor: network changed')"
  check "the burst had several raw events" test "$(log_count 'monitor: raw event')" -ge 3
  check "the change forgets every state" grep -q 'sites: all unknown, reason=network change' "$log"

  ip link del pulsa-proto0
  sleep 3.5
  same "one more change when the link goes" 2 "$(log_count 'monitor: network changed')"
  stop_prototype
}

mkdir -p "$out"
[ -x "$bin" ] || { echo "build it first: $bin is missing"; exit 2; }
: "${DBUS_SESSION_BUS_ADDRESS:=unix:path=/run/user/$(id -u)/bus}"
export DBUS_SESSION_BUS_ADDRESS

case "$part" in
  session) session_part; exit 0 ;;
  private) private_part; exit 0 ;;
  network) network_part; exit 0 ;;
  all) ;;
  *) echo "usage: check.sh [all|session|private|network]"; exit 2 ;;
esac

: > "$results"
echo "== on the session bus"
bash "$0" session
echo
echo "== on a private bus, with a stand-in watcher"
if command -v dbus-run-session >/dev/null 2>&1; then
  dbus-run-session -- bash "$0" private
else
  skip "private bus" "dbus-run-session is not installed"
fi
echo
echo "== real network changes in a private namespace"
if unshare --user --map-current-user --keep-caps --net true 2>/dev/null && command -v setpriv >/dev/null 2>&1; then
  unshare --user --map-current-user --keep-caps --net bash "$0" network
else
  skip "private network namespace" "unprivileged user namespaces are not available"
fi

passed="$(grep -c '^PASS' "$results" || true)"
failed="$(grep -c '^FAIL' "$results" || true)"
skipped="$(grep -c '^SKIP' "$results" || true)"
echo
echo "$passed passed, $failed failed, $skipped skipped"
[ "$failed" -eq 0 ]
