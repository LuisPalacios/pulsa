#!/usr/bin/env bash
# Builds and runs every probe of the build matrix, one target at a time, on macOS or Linux.
# Usage: check.sh [build folder]. It prints one line per probe and a count at the end.
set -u

here=$(cd "$(dirname "$0")" && pwd)
build="${1:-$here/build}"
logs="$build/logs"
mkdir -p "$logs"

generator=()
if command -v ninja >/dev/null 2>&1; then
  generator=(-G Ninja)
fi

if ! cmake -S "$here" -B "$build" "${generator[@]}" -DCMAKE_BUILD_TYPE=Release >"$logs/configure.log" 2>&1; then
  echo "FAIL  configure  see $logs/configure.log"
  exit 1
fi
sed -n 's/^-- matrix: /matrix: /p' "$logs/configure.log"

if cmake --build "$build" --target about >"$logs/about.build.log" 2>&1; then
  "$build/about"
else
  echo "FAIL  about  did not build"
fi

passed=0
failed=0
for source in "$here"/features/*.cpp; do
  name=$(basename "$source" .cpp)
  log="$logs/$name.build.log"
  if ! cmake --build "$build" --target "f_$name" >"$log" 2>&1; then
    first=$(grep -m1 -E 'error' "$log" | sed "s|$here/||" | cut -c1-160)
    printf 'FAIL  %-20s compile  %s\n' "$name" "$first"
    failed=$((failed + 1))
    continue
  fi
  warnings=$(grep -c 'warning:' "$log")
  if "$build/f_$name" >"$logs/$name.run.log" 2>&1; then
    printf 'PASS  %-20s warnings=%s\n' "$name" "$warnings"
    passed=$((passed + 1))
  else
    printf 'FAIL  %-20s run  exit=%s  %s\n' "$name" "$?" "$(head -c 160 "$logs/$name.run.log" | tr '\n' ' ')"
    failed=$((failed + 1))
  fi
done

echo
echo "$passed passed, $failed failed"
