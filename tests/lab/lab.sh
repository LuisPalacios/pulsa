#!/usr/bin/env bash
#
# lab.sh: Pulsa against the reference servers, in containers (design, section 5).
#
# Usage:
#   bash tests/lab/lab.sh        # every role: nft-udp, nft-tcp, knockd, then the adverse network
#   bash tests/lab/lab.sh -k     # keep the images afterwards
#
# It needs Docker and nothing else on the host: no privilege, no package. The server container gets
# NET_ADMIN and NET_RAW for nftables, knockd and the capture; the client and the bystander run Pulsa
# as a normal user with every capability dropped. The lab network uses documentation addresses, and
# every port is invented. Each check reads the server's own state, never Pulsa's word alone.
#
# The adverse cases shape the client's own traffic with tc netem from a short-lived helper that
# joins the client's network namespace with NET_ADMIN; Pulsa itself never gets that capability.
# The reference client, the knock program of the knockd package, runs in a container of its own.

set -uo pipefail

here="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
root="$(cd "$here/../.." && pwd)"

keep_images=0
for arg in "$@"; do
    case "$arg" in
        -k) keep_images=1 ;;
        *) echo "usage: lab.sh [-k]" >&2; exit 2 ;;
    esac
done

NET=pulsa-lab
SERVER=pulsa-lab-server
CLIENT=pulsa-lab-client
CLIENT_ECN=pulsa-lab-client-ecn
BYSTANDER=pulsa-lab-bystander
REFERENCE=pulsa-lab-reference
SERVER4=192.0.2.10
SERVER6=2001:db8:77::10
CLIENT4=192.0.2.20
CLIENT6=2001:db8:77::20
CLIENT_ECN4=192.0.2.21
BYSTANDER4=192.0.2.30
BYSTANDER6=2001:db8:77::30
REFERENCE4=192.0.2.40

passed=0
failed=0

ok() {
    passed=$((passed + 1))
    printf '  ok    %s\n' "$1"
}

bad() {
    failed=$((failed + 1))
    printf '  FAIL  %s\n' "$1"
    [[ -n "${2:-}" ]] && printf '%s\n' "$2" | sed 's/^/        /'
}

# remove_lab: the containers and the network, from this run or an interrupted one.
remove_lab() {
    docker rm -f "$SERVER" "$CLIENT" "$CLIENT_ECN" "$BYSTANDER" "$REFERENCE" >/dev/null 2>&1
    docker network rm "$NET" >/dev/null 2>&1
    return 0
}

cleanup() {
    remove_lab
    if [[ $keep_images -eq 0 ]]; then
        docker image rm pulsa-lab-server pulsa-lab-client >/dev/null 2>&1
    fi
}
trap cleanup EXIT

# ── Containers ───────────────────────────────────────────────────────

build() {
    echo "Building the images"
    # Relative paths only, so the script also runs from Git Bash with MSYS_NO_PATHCONV=1.
    (cd "$here" && docker build -q -t pulsa-lab-server -f Containerfile.server .) >/dev/null \
        || { echo "cannot build the server image" >&2; exit 1; }
    (cd "$root" && tar -cf - CMakeLists.txt cmake src tests) \
        | docker build -q -t pulsa-lab-client -f tests/lab/Containerfile.client - >/dev/null \
        || { echo "cannot build the client image" >&2; exit 1; }
}

start_network() {
    remove_lab
    docker network create --ipv6 --subnet 192.0.2.0/24 --subnet 2001:db8:77::/64 "$NET" >/dev/null \
        || { echo "cannot create the lab network" >&2; exit 1; }
    local name ip4 ip6 extra
    while read -r name ip4 ip6 extra; do
        local args=(--detach --name "$name" --network "$NET" --ip "$ip4" --cap-drop ALL
            --security-opt no-new-privileges)
        [[ "$ip6" != - ]] && args+=(--ip6 "$ip6")
        [[ "$extra" != - ]] && args+=(--sysctl "$extra")
        docker run "${args[@]}" pulsa-lab-client sleep infinity >/dev/null \
            || { echo "cannot start $name" >&2; exit 1; }
    done <<EOF
$CLIENT $CLIENT4 $CLIENT6 -
$BYSTANDER $BYSTANDER4 $BYSTANDER6 -
$CLIENT_ECN $CLIENT_ECN4 - net.ipv4.tcp_ecn=1
EOF
}

# start_server ROLE [ALLOWANCE]: a fresh server, ready when it says so.
start_server() {
    docker rm -f "$SERVER" >/dev/null 2>&1
    docker run --detach --name "$SERVER" --network "$NET" --ip "$SERVER4" --ip6 "$SERVER6" \
        --env "ALLOWANCE=${2:-12h}" --cap-add NET_ADMIN --cap-add NET_RAW pulsa-lab-server "$1" >/dev/null \
        || { echo "cannot start the server as $1" >&2; exit 1; }
    local _
    for _ in $(seq 1 30); do
        grep -q '^ready$' <<<"$(docker logs "$SERVER" 2>&1)" && return 0
        sleep 1
    done
    echo "the server did not get ready as $1:" >&2
    docker logs "$SERVER" >&2
    exit 1
}

# configure CONTAINER: the configuration from the standard input, as pulsa.yaml of folder "c".
configure() {
    docker exec -i "$1" sh -c 'mkdir -p c && cat > c/pulsa.yaml'
}

# run CONTAINER ARGS...: Pulsa in the container; sets $out and $rc.
run() {
    local container="$1"
    shift
    out="$(docker exec "$container" pulsa --config-dir c "$@" 2>&1)"
    rc=$?
}

# in_set SET ADDRESS: true when the server's set holds the address.
in_set() {
    grep -qwF "$2" <<<"$(docker exec "$SERVER" nft list set inet knock "$1")"
}

# forget: empties every set of the server. A candidate lives for its step window, so a knock that
# follows a right sequence within 5 s can complete it (design, section 1.11); a negative case starts clean.
forget() {
    local set
    for set in clients4 clients6 candidates4 candidates6; do
        docker exec "$SERVER" nft flush set inet knock "$set" 2>/dev/null
    done
    return 0
}

capture_mark() {
    docker exec "$SERVER" wc -l </dev/null /tmp/capture.txt | awk '{print $1}'
}

# capture_since MARK: what reached the knock ports since the mark.
capture_since() {
    sleep 1  # tcpdump writes a line at a time; give the last one time to land
    docker exec "$SERVER" tail -n +"$(($1 + 1))" /tmp/capture.txt
}

syn_count() {
    grep -c 'Flags \[S[EW]*\]' || true
}

# expect NAME WANT_RC PATTERN: checks the last run's exit code and that its output matches.
expect() {
    local name="$1" want="$2" pattern="$3"
    if [[ $rc -eq $want ]] && grep -qE "$pattern" <<<"$out"; then
        ok "$name"
    else
        bad "$name (exit $rc, want $want)" "$out"
    fi
}

# state NAME CONDITION...: passes when the command succeeds.
state() {
    local name="$1"
    shift
    if "$@"; then ok "$name"; else bad "$name"; fi
}

not() { ! "$@"; }

# shape SCRIPT: runs SCRIPT with sh inside the client's network namespace, as root with NET_ADMIN,
# from a helper container that leaves at once. The rules it sets stay with the namespace.
shape() {
    docker run --rm --network "container:$CLIENT" --cap-drop ALL --cap-add NET_ADMIN \
        --entrypoint "" pulsa-lab-server sh -c "$1" >/dev/null 2>&1
}

# netem_on PORT OPTIONS: netem OPTIONS on the client's IPv4 segments to PORT only.
netem_on() {
    shape "tc qdisc add dev eth0 root handle 1: prio \
        && tc qdisc add dev eth0 parent 1:3 handle 30: netem $2 \
        && tc filter add dev eth0 protocol ip parent 1:0 prio 3 u32 match ip dport $1 0xffff flowid 1:3"
}

# netem_all OPTIONS: netem OPTIONS on everything the client sends.
netem_all() {
    shape "tc qdisc add dev eth0 root netem $1"
}

netem_off() {
    shape "tc qdisc del dev eth0 root" || true
}

# ── The sites ────────────────────────────────────────────────────────

# sites PROTO BASE: one site per case, over the sequence of a role.
sites() {
    local proto="$1" base="$2"
    local open="[$((base + 1))/$proto, $((base + 2))/$proto, $((base + 3))/$proto]"
    local close="[$((base + 11))/$proto, $((base + 12))/$proto, $((base + 13))/$proto]"
    local probe="{type: tcp, port: 17022, timeout: 500ms}"
    cat <<EOF
version: 1
defaults:
  delay: 100ms
sites:
  - name: v4
    host: $SERVER4
    open: $open
    close: $close
    probe: $probe
  - name: wrong-order
    host: $SERVER4
    open: [$((base + 2))/$proto, $((base + 1))/$proto, $((base + 3))/$proto]
    probe: $probe
  - name: v6
    host: "$SERVER6"
    open: $open
    close: $close
    probe: $probe
  - name: both
    host: $SERVER
    family: auto
    open: $open
    close: $close
    probe: $probe
  - name: no-probe
    host: $SERVER4
    open: $open
EOF
}

# adverse_sites: the sites of the adverse cases, on the nft-udp sequence.
adverse_sites() {
    cat <<EOF
version: 1
defaults:
  delay: 100ms
sites:
  - name: v4
    host: $SERVER4
    open: [17101/udp, 17102/udp, 17103/udp]
    close: [17111/udp, 17112/udp, 17113/udp]
    probe: {type: tcp, port: 17022, timeout: 500ms}
  - name: patient
    host: $SERVER4
    delay: 600ms
    open: [17101/udp, 17102/udp, 17103/udp]
    close: [17111/udp, 17112/udp, 17113/udp]
    probe: {type: tcp, port: 17022, timeout: 500ms}
  - name: wrong-probe
    host: $SERVER4
    open: [17101/udp, 17102/udp, 17103/udp]
    probe: {type: tcp, port: 17023, timeout: 500ms}
EOF
}

# ── The roles ────────────────────────────────────────────────────────

lab_nft_udp() {
    echo ""
    echo "nftables, UDP variant"
    start_server nft-udp
    sites udp 17100 | configure "$CLIENT"
    sites udp 17100 | configure "$BYSTANDER"

    run "$CLIENT" status v4
    expect "status before any knock: closed" 0 '^v4: closed via 192\.0\.2\.10'

    run "$CLIENT" open v4
    expect "open: confirmed by the probe" 0 '^v4: open via 192\.0\.2\.10'
    state "open: the server allows the client" in_set clients4 "$CLIENT4"
    state "open: the server does not allow the bystander" not in_set clients4 "$BYSTANDER4"

    run "$BYSTANDER" status v4
    expect "the bystander's probe still fails" 0 '^v4: closed via'

    run "$CLIENT" open v4
    if [[ $rc -eq 0 ]] && ! grep -q knocking <<<"$out"; then
        ok "open on an open site sends nothing"
    else
        bad "open on an open site sends nothing" "$out"
    fi

    run "$CLIENT" close v4
    expect "close: confirmed by a failing probe" 0 '^v4: closed via'
    state "close: the server forgets the client" not in_set clients4 "$CLIENT4"

    forget
    run "$CLIENT" open wrong-order
    expect "a wrong order fails at the probe" 1 'failed at probe timed out'
    state "a wrong order leaves the server closed" not in_set clients4 "$CLIENT4"

    forget
    run "$CLIENT" open v6
    expect "IPv6: confirmed" 0 '^v6: open via 2001:db8:77::10'
    state "IPv6: the server allows the client over IPv6" in_set clients6 "$CLIENT6"
    state "IPv6: and not over IPv4" not in_set clients4 "$CLIENT4"
    run "$CLIENT" close v6
    expect "IPv6: close confirmed" 0 '^v6: closed via'

    run "$CLIENT" open both
    expect "auto: confirmed over both families" 0 'open via 2001:db8:77::10'
    state "auto: the server allows the client over IPv4" in_set clients4 "$CLIENT4"
    state "auto: and over IPv6" in_set clients6 "$CLIENT6"
    run "$CLIENT" close both
    state "auto: close forgets both" not in_set clients4 "$CLIENT4"

    run "$CLIENT" open no-probe
    expect "no probe: sent, not open" 3 '^no-probe: sent to 192\.0\.2\.10'
    if grep -q 'open via' <<<"$out"; then bad "no probe: never shown as open" "$out"; else ok "no probe: never shown as open"; fi
}

# A TCP role: open and close, each one SYN per knock and nothing more on the knock ports.
lab_tcp() {
    local role="$1" base="$2"
    echo ""
    echo "$role, TCP"
    start_server "$role"
    sites tcp "$base" | configure "$CLIENT"

    local mark capture
    mark="$(capture_mark)"
    run "$CLIENT" open v4
    capture="$(capture_since "$mark")"
    expect "open: confirmed by the probe" 0 '^v4: open via 192\.0\.2\.10'
    state "open: the server allows the client" in_set clients4 "$CLIENT4"
    if [[ "$(syn_count <<<"$capture")" -eq 3 && "$(wc -l <<<"$capture")" -eq 3 ]]; then
        ok "open: one SYN per knock and nothing else on the knock ports"
    else
        bad "open: one SYN per knock and nothing else on the knock ports" "$capture"
    fi

    mark="$(capture_mark)"
    run "$CLIENT" close v4
    capture="$(capture_since "$mark")"
    expect "close: confirmed by a failing probe" 0 '^v4: closed via'
    state "close: the server forgets the client" not in_set clients4 "$CLIENT4"
    if [[ "$(syn_count <<<"$capture")" -eq 3 && "$(wc -l <<<"$capture")" -eq 3 ]]; then
        ok "close: one SYN per knock and nothing else"
    else
        bad "close: one SYN per knock and nothing else" "$capture"
    fi

    forget
    run "$CLIENT" open wrong-order
    expect "a wrong order fails at the probe" 1 'failed at probe timed out'
    state "a wrong order leaves the server closed" not in_set clients4 "$CLIENT4"
}

# The question of design section 3.2: does knockd count a SYN marked for ECN, as macOS sends it?
lab_knockd_ecn() {
    echo ""
    echo "knockd, a client that marks its SYN for ECN"
    start_server knockd
    sites tcp 17300 | configure "$CLIENT_ECN"
    local mark capture
    mark="$(capture_mark)"
    run "$CLIENT_ECN" open v4
    capture="$(capture_since "$mark")"
    if [[ "$(grep -c 'Flags \[SEW\]' <<<"$capture")" -eq 3 ]]; then
        ok "the client's three SYN segments carry ECE and CWR"
    else
        bad "the client's three SYN segments carry ECE and CWR" "$capture"
    fi
    if [[ $rc -eq 0 ]] && in_set clients4 "$CLIENT_ECN4"; then
        echo "  seen  knockd with tcpflags = syn opens for ECN-marked SYN segments"
    else
        echo "  seen  knockd with tcpflags = syn does not open for ECN-marked SYN segments (exit $rc)"
        printf '%s\n' "$out" | sed 's/^/        /'
    fi
}

# The network gets in the way: loss, reordering, latency, an allowance that runs out, a probe
# that asks the wrong door. Each case reads the server's sets, not only Pulsa's verdict.
lab_adverse() {
    echo ""
    echo "nftables, UDP variant, on an adverse network"
    start_server nft-udp 4s
    adverse_sites | configure "$CLIENT"

    forget
    netem_on 17102 "loss 100%"
    run "$CLIENT" open v4
    netem_off
    expect "a lost knock: open fails at the probe" 1 'failed at probe timed out'
    state "a lost knock: the server stays closed" not in_set clients4 "$CLIENT4"
    if grep -q 'second try' <<<"$out"; then ok "a lost knock: Pulsa suggests a second try"; else bad "a lost knock: Pulsa suggests a second try" "$out"; fi

    forget
    run "$CLIENT" open v4
    expect "after the loss, a second try opens" 0 '^v4: open via'
    run "$CLIENT" close v4
    expect "and closes" 0 '^v4: closed via'

    forget
    netem_on 17101 "delay 400ms"
    run "$CLIENT" open v4
    netem_off
    expect "a first knock held back past the others: the order breaks, open fails" 1 'failed at probe timed out'
    state "the reordered sequence leaves the server closed" not in_set clients4 "$CLIENT4"

    forget
    netem_on 17101 "delay 400ms"
    run "$CLIENT" open patient
    netem_off
    expect "the same hold-up with a delay longer than it: confirmed" 0 '^patient: open via'
    run "$CLIENT" close patient

    forget
    netem_all "delay 150ms"
    run "$CLIENT" open v4
    netem_off
    expect "150 ms on every segment, under the probe's timeout: confirmed" 0 '^v4: open via'
    state "the slow network still opens the server" in_set clients4 "$CLIENT4"

    sleep 5
    run "$CLIENT" status v4
    expect "the allowance of 4 s runs out: status shows closed" 0 '^v4: closed via'
    state "the allowance ran out on the server too" not in_set clients4 "$CLIENT4"

    forget
    run "$CLIENT" open wrong-probe
    expect "a probe at the wrong door: open is not confirmed" 1 'failed at probe'
    state "even though the server let the client in" in_set clients4 "$CLIENT4"
    if grep -q 'open via' <<<"$out"; then bad "the wrong door is never shown as open" "$out"; else ok "the wrong door is never shown as open"; fi
}

# The reference client, knock from the knockd package, against knockd, and what the server sees of
# it beside what it sees of Pulsa.
lab_reference_client() {
    echo ""
    echo "knockd, the reference client beside Pulsa"
    start_server knockd
    sites tcp 17300 | configure "$CLIENT"

    local mark theirs ours
    mark="$(capture_mark)"
    docker run --rm --name "$REFERENCE" --network "$NET" --ip "$REFERENCE4" --cap-drop ALL \
        --security-opt no-new-privileges --user nobody --entrypoint "" pulsa-lab-server \
        knock -d 100 "$SERVER4" 17301 17302 17303 >/dev/null 2>&1
    theirs="$(capture_since "$mark")"
    state "the reference client opens knockd" in_set clients4 "$REFERENCE4"

    forget
    mark="$(capture_mark)"
    run "$CLIENT" open v4
    ours="$(capture_since "$mark")"
    expect "Pulsa opens the same knockd" 0 '^v4: open via'

    # The shape of each capture: per segment, the destination port and the flags.
    local shape_theirs shape_ours
    shape_theirs="$(grep -oE '\.173[0-9]{2}: Flags \[[A-Z.]+\]' <<<"$theirs")"
    shape_ours="$(grep -oE '\.173[0-9]{2}: Flags \[[A-Z.]+\]' <<<"$ours")"
    if [[ -n "$shape_ours" && "$shape_ours" == "$shape_theirs" ]]; then
        ok "the server sees the same segments from both: one SYN per knock, in order"
    else
        bad "the server sees the same segments from both" "reference:
$theirs
pulsa:
$ours"
    fi
}

# The monitor of design section 3.5 inside the client, a normal user with no capability: a helper
# adds an address to the client's interface and takes it away, and each must become one change.
lab_network_monitor() {
    echo ""
    echo "the network monitor, on the client's own netlink socket"
    docker exec -d "$CLIENT" sh -c 'timeout 30 pulsa network --watch > /tmp/watch.log 2>&1'
    local _ log=""
    for _ in $(seq 1 20); do
        log="$(docker exec "$CLIENT" cat /tmp/watch.log 2>/dev/null)"
        grep -q '^watching' <<<"$log" && break
        sleep 0.5
    done
    if grep -q '^watching:$' <<<"$log"; then
        ok "the monitor listens to netlink without privilege"
    else
        bad "the monitor listens to netlink without privilege" "$log"
    fi

    shape "ip addr add 198.51.100.7/24 dev eth0"
    for _ in $(seq 1 20); do
        log="$(docker exec "$CLIENT" cat /tmp/watch.log)"
        [[ "$(grep -c '^network change:' <<<"$log")" -ge 1 ]] && break
        sleep 0.5
    done
    if [[ "$(grep -c '^network change:' <<<"$log")" -eq 1 ]] && grep -q '198\.51\.100\.7' <<<"$log"; then
        ok "an added address is one change, and the state shows it"
    else
        bad "an added address is one change, and the state shows it" "$log"
    fi

    shape "ip addr del 198.51.100.7/24 dev eth0"
    for _ in $(seq 1 20); do
        log="$(docker exec "$CLIENT" cat /tmp/watch.log)"
        [[ "$(grep -c '^network change:' <<<"$log")" -ge 2 ]] && break
        sleep 0.5
    done
    if [[ "$(grep -c '^network change:' <<<"$log")" -eq 2 ]]; then
        ok "the address taken away is one more change"
    else
        bad "the address taken away is one more change" "$log"
    fi
}

build
start_network
echo "Lab: server $SERVER4 and $SERVER6, client $CLIENT4, bystander $BYSTANDER4"
lab_nft_udp
lab_tcp nft-tcp 17200
lab_tcp knockd 17300
lab_knockd_ecn
lab_adverse
lab_reference_client
lab_network_monitor

echo ""
if [[ $failed -eq 0 ]]; then
    printf '  ok    %d checks\n' "$passed"
else
    printf '  FAIL  %d of %d checks\n' "$failed" $((passed + failed))
    exit 1
fi
