#!/usr/bin/env bash
#
# linux.sh: the Linux tray's and settings window's checks in a container (design, sections 3.8 and 4.2).
#
# Usage:
#   bash tests/tray/linux.sh       # build, then run tests/tray/check-linux.sh on a private bus and
#                                  # tests/settings/check-linux.sh on a private display
#   bash tests/tray/linux.sh -k    # keep the image afterwards
#
# It needs Docker and nothing else on the host. The container runs as a normal user with every
# capability dropped.

set -uo pipefail

here="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
root="$(cd "$here/../.." && pwd)"
IMAGE=pulsa-tray-linux

keep_image=0
while [[ $# -gt 0 ]]; do
    case "$1" in
        -k) keep_image=1; shift ;;
        *) echo "usage: linux.sh [-k]" >&2; exit 2 ;;
    esac
done

cleanup() {
    docker rm -f "$IMAGE" >/dev/null 2>&1
    [[ $keep_image -eq 1 ]] || docker image rm "$IMAGE" >/dev/null 2>&1
    return 0
}
trap cleanup EXIT

echo "Building pulsa-tray for Linux"
# Relative paths only, so the script also runs from Git Bash with MSYS_NO_PATHCONV=1.
(cd "$root" && tar -cf - CMakeLists.txt cmake src tests) \
    | docker build -q -t "$IMAGE" -f tests/tray/Containerfile.linux - >/dev/null \
    || { echo "cannot build the tray image" >&2; exit 1; }

# --init: xvfb-run waits for a signal from Xvfb that never reaches it when it runs as process 1.
docker run --init --name "$IMAGE" --cap-drop ALL --security-opt no-new-privileges "$IMAGE"
