#!/usr/bin/env bash
#
# gate-lane.sh: one lane of the local gate, run by scripts/gate.sh inside a clean copy of the commit.
#
# Usage: bash scripts/gate-lane.sh win|mac|linux
#
#   win, mac   build with the system's own compiler, warnings as errors, and run the unit tests;
#              mac also runs the unit tests under ThreadSanitizer and ./scripts/health.sh
#   linux      the lab of tests/lab: the build in a container, the unit tests there, and the
#              reference servers in their containers; then tests/fuzz: the unit tests under the
#              sanitizers and a minute of fuzzing the configuration; then tests/tray/linux.sh: the
#              Linux tray and settings window, on a private bus and a private display
#
# The copy is not a clone, so the mac lane gives it a throwaway repository of its own for the
# checks of health.sh that read the index. Nothing is pushed from it.

set -euo pipefail

lane="${1:-}"

generator=()
command -v ninja >/dev/null 2>&1 && generator=(-G Ninja)

build_and_test() {
    cmake -S . -B build/gate "${generator[@]}" -DCMAKE_BUILD_TYPE=Release
    cmake --build build/gate --config Release
    ctest --test-dir build/gate -C Release --output-on-failure
}

case "$lane" in
    win)
        build_and_test
        ;;
    mac)
        build_and_test
        # ThreadSanitizer runs here: the Linux lane's containers cannot give it the address space
        # it needs. halt_on_error makes a data race fail the lane.
        cmake -S . -B build/tsan "${generator[@]}" -DCMAKE_BUILD_TYPE=RelWithDebInfo \
            "-DCMAKE_CXX_FLAGS=-fsanitize=thread -fno-omit-frame-pointer" \
            "-DCMAKE_EXE_LINKER_FLAGS=-fsanitize=thread"
        cmake --build build/tsan --target pulsa-tests
        TSAN_OPTIONS=halt_on_error=1 build/tsan/tests/pulsa-tests
        # macOS ships bash 3.2; the checks need 4 or later, as Homebrew installs it.
        for candidate in /opt/homebrew/bin/bash /usr/local/bin/bash; do
            if [[ -x $candidate ]] && "$candidate" -c '((BASH_VERSINFO[0] >= 4))'; then
                PATH="$(dirname "$candidate"):$PATH"
                break
            fi
        done
        git init -q
        git add -A
        git -c user.name=gate -c user.email=gate@example.invalid -c core.hooksPath=/dev/null \
            commit -q -m "The commit under the gate"
        # Every check but cpp, which build_and_test just did.
        ./scripts/health.sh shellcheck markdown harness selftest
        ;;
    linux)
        # MSYS_NO_PATHCONV keeps Git Bash from rewriting the container paths; elsewhere it does nothing.
        MSYS_NO_PATHCONV=1 bash tests/lab/lab.sh
        MSYS_NO_PATHCONV=1 bash tests/fuzz/fuzz.sh
        MSYS_NO_PATHCONV=1 bash tests/tray/linux.sh
        ;;
    *)
        echo "usage: gate-lane.sh win|mac|linux" >&2
        exit 2
        ;;
esac
