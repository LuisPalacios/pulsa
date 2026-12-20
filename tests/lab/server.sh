#!/usr/bin/env bash
#
# server.sh: the server side of the lab, inside its container. One role per container:
#
#   nft-udp   the nftables UDP variant of design section 1.5: open 17101-17103, close 17111-17113
#   nft-tcp   the same rules over TCP: open 17201-17203, close 17211-17213
#   knockd    knockd with tcpflags = syn: open 17301-17303, close 17311-17313
#
# Every role guards the probe port 17022 with the sets clients4 and clients6 of table inet knock,
# drops every segment to the knock ports so that nothing answers them, and captures what arrives
# on them in /tmp/capture.txt. The ports are invented. It prints "ready" when it is listening.
# ALLOWANCE in the environment sets how long an open door stays open: 12h by default.

set -euo pipefail

role="${1:-}"
probe=17022
allowance="${ALLOWANCE:-12h}"

# The rules of one sequence: three knocks, a window of 5 s per step, then a verdict on the source.
# sequence PROTO FAMILY FIRST SECOND THIRD VERDICT
sequence() {
    local proto="$1" family="$2" first="$3" second="$4" third="$5" verdict="$6"
    local saddr="ip saddr" n=4
    if [[ "$family" == 6 ]]; then
        saddr="ip6 saddr" n=6
    fi
    cat <<EOF
    $proto dport $first update @candidates$n { $saddr . $second timeout 5s }
    $proto dport $second $saddr . $proto dport @candidates$n update @candidates$n { $saddr . $third timeout 5s }
    $proto dport $third $saddr . $proto dport @candidates$n $verdict
EOF
}

knock_rules() {
    local proto="$1" base="$2"
    local f
    for f in 4 6; do
        local saddr="ip saddr"
        [[ "$f" == 6 ]] && saddr="ip6 saddr"
        sequence "$proto" "$f" $((base + 1)) $((base + 2)) $((base + 3)) "update @clients$f { $saddr timeout $allowance }"
        sequence "$proto" "$f" $((base + 11)) $((base + 12)) $((base + 13)) "delete @clients$f { $saddr }"
    done
}

ruleset() {
    local knocks="$1"
    cat <<EOF
table inet knock {
  set clients4 { type ipv4_addr; flags timeout; }
  set clients6 { type ipv6_addr; flags timeout; }
  set candidates4 { type ipv4_addr . inet_service; flags timeout; }
  set candidates6 { type ipv6_addr . inet_service; flags timeout; }
  chain input {
    type filter hook input priority 0; policy accept;
$knocks
    tcp dport $probe ip saddr @clients4 accept
    tcp dport $probe ip6 saddr @clients6 accept
    tcp dport $probe drop
    meta l4proto { tcp, udp } th dport 17100-17399 drop
  }
}
EOF
}

case "$role" in
    nft-udp) ruleset "$(knock_rules udp 17100)" | nft -f - ;;
    nft-tcp) ruleset "$(knock_rules tcp 17200)" | nft -f - ;;
    knockd)
        ruleset "" | nft -f -
        cat >/tmp/knockd.conf <<EOF
[options]
    LogFile = /tmp/knockd.log
    Interface = eth0

[openLab]
    sequence = 17301,17302,17303
    seq_timeout = 15
    tcpflags = syn
    command = nft add element inet knock clients4 { %IP% timeout $allowance }

[closeLab]
    sequence = 17311,17312,17313
    seq_timeout = 15
    tcpflags = syn
    command = nft delete element inet knock clients4 { %IP% }
EOF
        knockd -c /tmp/knockd.conf &
        ;;
    *)
        echo "usage: server.sh nft-udp|nft-tcp|knockd" >&2
        exit 2
        ;;
esac

# The service behind the door, on both families.
socat "TCP4-LISTEN:$probe,fork,reuseaddr" SYSTEM:true &
socat "TCP6-LISTEN:$probe,ipv6only=1,fork,reuseaddr" SYSTEM:true &

# What reaches the knock ports, one line per segment.
tcpdump -i eth0 -nn -l 'portrange 17100-17399' >/tmp/capture.txt 2>/dev/null &

sleep 1
echo ready
wait
