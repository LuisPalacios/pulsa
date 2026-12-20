#!/usr/bin/env bash
#
# gate.sh: the local gate (design, section 6.3). It checks the committed HEAD, never the working
# tree, on three lanes at once, and records a marker for the commit when every lane passes.
#
# Usage:
#   ./scripts/gate.sh              # every lane: win, mac and linux
#   ./scripts/gate.sh mac linux    # only the named lanes; no marker is recorded
#   ./scripts/gate.sh -h           # this help
#
# A lane runs on this machine when the machine is of its system, and over SSH otherwise, to the
# host that .env names (see .env.example; git ignores .env). The linux lane runs where
# PULSA_GATE_LINUX points: "local" for this machine's Docker, or an SSH host with Docker.
#
# The marker is the file pulsa-gate/<commit> in the repository's common git folder. The pre-push
# hook refuses a push to main whose commit has none. Each lane's log stays in a temporary folder
# that the summary names.

set -uo pipefail

SELF="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)/$(basename "${BASH_SOURCE[0]}")"
cd "$(git rev-parse --show-toplevel)" || exit 1

LANES="win mac linux"

usage() {
    sed -n '/^# Usage:/,/^# A lane runs/p' "$SELF" | sed '$d' | sed -E 's/^# ?//'
}

selected=()
for arg in "$@"; do
    case "$arg" in
        -h|--help) usage; exit 0 ;;
        win|mac|linux) selected+=("$arg") ;;
        *) echo "gate.sh: unknown lane or option: $arg (lanes: $LANES)" >&2; exit 2 ;;
    esac
done
partial=0
if [[ ${#selected[@]} -eq 0 ]]; then
    read -r -a selected <<<"$LANES"
else
    partial=1
fi

# .env holds KEY=VALUE lines; it is read, never sourced. A worktree without its own .env uses the
# one of the main checkout, beside the common git folder.
env_file=.env
if [[ ! -f $env_file ]]; then
    env_file="$(cd "$(git rev-parse --git-common-dir)/.." && pwd)/.env"
fi
env_value() {
    [[ -f $env_file ]] || return 0
    sed -n "s/^$1=//p" "$env_file" | tail -n 1 | tr -d '\r'
}

case "$(uname -s)" in
    MINGW*|MSYS*|CYGWIN*) here=win ;;
    Darwin) here=mac ;;
    Linux) here=linux ;;
    *) here=unknown ;;
esac

# Git Bash's own ssh cannot reach the SSH agent of Windows; the system's OpenSSH can.
SSH=(ssh)
if [[ $here == win && -x /c/Windows/System32/OpenSSH/ssh.exe ]]; then
    SSH=(/c/Windows/System32/OpenSSH/ssh.exe)
fi
SSH+=(-o BatchMode=yes -o ConnectTimeout=15)

sha="$(git rev-parse HEAD)" || exit 1
work="$(mktemp -d)"
git archive --format=tar HEAD >"$work/commit.tar" || { echo "gate.sh: cannot archive HEAD" >&2; exit 1; }
if [[ -n "$(git status --porcelain --untracked-files=no)" ]]; then
    echo "The working tree has changes; the gate checks the commit, not them."
fi

# run_local LANE: the lane in a fresh folder on this machine.
run_local() {
    local copy="$work/$1"
    mkdir -p "$copy" && tar -C "$copy" -xf "$work/commit.tar" && (cd "$copy" && bash scripts/gate-lane.sh "$1")
}

# run_remote LANE HOST: the lane in a fresh folder on the host, removed afterwards.
run_remote() {
    # shellcheck disable=SC2016  # expanded by the remote bash
    "${SSH[@]}" "$2" 'bash -lc '\''d="$(mktemp -d)" && tar -C "$d" -xf - && cd "$d" && bash scripts/gate-lane.sh '"$1"'; rc=$?; cd /; rm -rf "$d"; exit $rc'\''' \
        <"$work/commit.tar"
}

run_lane() {
    local lane="$1" host
    if [[ $lane == linux ]]; then
        host="$(env_value PULSA_GATE_LINUX)"
        if [[ -z $host || $host == local ]]; then
            if [[ $here == linux ]] || command -v docker >/dev/null 2>&1; then
                echo "lane linux: this machine's Docker"
                run_local linux
                return
            fi
            echo "lane linux: no Docker here and no PULSA_GATE_LINUX host in .env"
            return 1
        fi
    elif [[ $lane == "$here" ]]; then
        echo "lane $lane: this machine"
        run_local "$lane"
        return
    else
        host="$(env_value "PULSA_GATE_$(tr '[:lower:]' '[:upper:]' <<<"$lane")")"
        if [[ -z $host ]]; then
            echo "lane $lane: no host; name one in .env as PULSA_GATE_$(tr '[:lower:]' '[:upper:]' <<<"$lane")"
            return 1
        fi
    fi
    echo "lane $lane: over SSH"
    run_remote "$lane" "$host"
}

echo "Gate on ${sha:0:12}: ${selected[*]}"
pids=()
for lane in "${selected[@]}"; do
    run_lane "$lane" >"$work/$lane.log" 2>&1 &
    pids+=($!)
done

failed=()
for i in "${!selected[@]}"; do
    lane="${selected[$i]}"
    if wait "${pids[$i]}"; then
        printf '  ok    %s\n' "$lane"
    else
        printf '  FAIL  %s, its log: %s\n' "$lane" "$work/$lane.log"
        tail -n 15 "$work/$lane.log" | sed 's/^/        /'
        failed+=("$lane")
    fi
done

if [[ ${#failed[@]} -gt 0 ]]; then
    printf '  FAIL  %s on %s\n' "${failed[*]}" "${sha:0:12}"
    exit 1
fi
rm -rf "$work"
if [[ $partial -eq 1 ]]; then
    printf '  ok    %s on %s; no marker for a partial gate\n' "${selected[*]}" "${sha:0:12}"
    exit 0
fi
markers="$(git rev-parse --git-common-dir)/pulsa-gate"
mkdir -p "$markers" && printf '%s %s\n' "$(date -u +%Y-%m-%dT%H:%M:%SZ)" "$LANES" >"$markers/$sha"
printf '  ok    every lane on %s; marker recorded\n' "${sha:0:12}"
