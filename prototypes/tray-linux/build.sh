#!/usr/bin/env bash
# Builds the Linux tray prototype with g++ and libsystemd (sd-bus). No CMake: one file, one command.
set -euo pipefail

here="$(cd "$(dirname "$0")" && pwd)"
mkdir -p "$here/build"

# shellcheck disable=SC2046 # pkg-config prints several flags that must split into words
"${CXX:-g++}" -std=c++23 -O2 -Wall -Wextra -Wpedantic -Werror \
  "$here/main.cpp" -o "$here/build/pulsa-tray-prototype" \
  $(pkg-config --cflags --libs libsystemd)

echo "built $here/build/pulsa-tray-prototype"
