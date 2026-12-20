#!/usr/bin/env bash
# Runs inside the container: the probes, then yaml-cpp at its pinned commit, statically linked.
set -u
cd "$HOME/build-matrix" || exit 1
for f in check.sh container-run.sh; do sed -i 's/\r$//' "$f"; done

echo "== probes"
bash check.sh "$HOME/build"

echo
echo "== yaml-cpp"
if ! cmake -S yaml -B "$HOME/yaml-build" -G Ninja -DCMAKE_BUILD_TYPE=Release >"$HOME/yaml-configure.log" 2>&1; then
  echo "FAIL  configure"
  tail -20 "$HOME/yaml-configure.log"
  exit 1
fi
commit=$(git -C "$HOME/yaml-build/_deps/yaml-cpp-src" rev-parse HEAD 2>/dev/null)
echo "yaml-cpp commit: $commit"
license=$(head -1 "$HOME/yaml-build/_deps/yaml-cpp-src/LICENSE" 2>/dev/null)
echo "yaml-cpp LICENSE, first line: $license"
if ! cmake --build "$HOME/yaml-build" >"$HOME/yaml-build.log" 2>&1; then
  echo "FAIL  build"
  grep -m5 -E 'error' "$HOME/yaml-build.log"
  exit 1
fi
echo "warnings in the yaml-cpp build: $(grep -c 'warning:' "$HOME/yaml-build.log")"
binary="$HOME/yaml-build/yaml_check"
echo "shared libraries named yaml: $(ldd "$binary" | grep -c -i yaml)"
echo "shared libraries: $(ldd "$binary" | awk '{print $1}' | tr '\n' ' ')"
echo "size: $(stat -c %s "$binary") bytes"
"$binary"
