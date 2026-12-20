#!/usr/bin/env bash
# The server side of the capture, run on a Linux host with Docker and no sudo.
# A throwaway container publishes the knock ports, drops every segment to them inside its own
# network namespace, so that nothing answers, and records every TCP segment that arrives.
# Usage: server.sh start | stop | report
set -u
name=pulsa-syn-capture
ports=17100-17199

case "${1:-}" in
  start)
    docker run -d --rm --name "$name" --cap-add NET_ADMIN --cap-add NET_RAW \
      -p "$ports:$ports" debian:stable bash -c '
        apt-get update -qq >/dev/null && apt-get install -y -qq tcpdump nftables >/dev/null 2>&1 || exit 1
        nft add table inet knock
        nft "add chain inet knock input { type filter hook input priority 0; }"
        nft add rule inet knock input tcp dport 17100-17199 drop
        echo ready
        exec tcpdump -i eth0 -n -tt -l "tcp portrange 17100-17199" 2>/dev/null' >/dev/null
    for _ in $(seq 1 120); do
      if docker logs "$name" 2>/dev/null | grep -q '^ready'; then
        echo "capture: ready"
        exit 0
      fi
      sleep 1
    done
    echo "capture: not ready"
    docker logs "$name" 2>&1 | tail -5
    exit 1
    ;;
  report)
    # One line per destination port: how many SYN segments, and any segment that is not a SYN.
    docker logs "$name" 2>/dev/null | awk '
      / IP / {
        split($5, d, "."); port = d[length(d)]; sub(":", "", port)
        # A SYN without ACK: [S], or [SEW] when the sender asks for ECN, as macOS does on its first try.
        if ($0 ~ /Flags \[S[EW]*\]/) { syn[port]++; t[port] = t[port] " " $1 } else { other[port] = other[port] " " $7 }
      }
      END {
        for (p in syn) printf "port=%s syn=%d times=%s other=%s\n", p, syn[p], t[p], (p in other ? other[p] : "none")
        for (p in other) if (!(p in syn)) printf "port=%s syn=0 other=%s\n", p, other[p]
      }' | sort
    ;;
  stop)
    docker stop "$name" >/dev/null 2>&1
    echo "capture: stopped, containers left: $(docker ps -a --filter name=$name -q | wc -l)"
    ;;
  *)
    echo "usage: $0 start | stop | report" >&2
    exit 2
    ;;
esac
