#!/usr/bin/env bash
#
# fuzz.sh: Pulsa under the sanitizers, in a container (design, section 5).
#
# Usage:
#   bash tests/fuzz/fuzz.sh            # sanitized unit tests, then 60 s of fuzzing
#   bash tests/fuzz/fuzz.sh -t 600     # fuzz for 600 s
#   bash tests/fuzz/fuzz.sh -k         # keep the image afterwards
#
# It needs Docker and nothing else on the host. The container runs as a normal user with every
# capability dropped. A finding prints the input that caused it, in base64, and fails the run.

set -uo pipefail

here="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
root="$(cd "$here/../.." && pwd)"
IMAGE=pulsa-fuzz

seconds=60
keep_image=0
while [[ $# -gt 0 ]]; do
    case "$1" in
        -t) seconds="${2:-}"; shift 2 ;;
        -k) keep_image=1; shift ;;
        *) echo "usage: fuzz.sh [-t SECONDS] [-k]" >&2; exit 2 ;;
    esac
done
if ! [[ $seconds =~ ^[1-9][0-9]*$ ]]; then
    echo "fuzz.sh: -t wants a number of seconds" >&2
    exit 2
fi

cleanup() {
    docker rm -f "$IMAGE" >/dev/null 2>&1
    [[ $keep_image -eq 1 ]] || docker image rm "$IMAGE" >/dev/null 2>&1
    return 0
}
trap cleanup EXIT

echo "Building the sanitized and the fuzzing builds"
# Relative paths only, so the script also runs from Git Bash with MSYS_NO_PATHCONV=1.
(cd "$root" && tar -cf - CMakeLists.txt cmake src tests) \
    | docker build -q -t "$IMAGE" -f tests/fuzz/Containerfile - >/dev/null \
    || { echo "cannot build the fuzz image" >&2; exit 1; }

docker run --name "$IMAGE" --cap-drop ALL --security-opt no-new-privileges \
    --env "FUZZ_SECONDS=$seconds" "$IMAGE"
