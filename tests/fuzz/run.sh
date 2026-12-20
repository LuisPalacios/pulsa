#!/usr/bin/env bash
#
# run.sh: inside the image of tests/fuzz/Containerfile. The sanitized unit tests, then the fuzz target
# for FUZZ_SECONDS (60 by default) from the seed corpus of tests/data and tests/fuzz/seeds.

set -euo pipefail

seconds="${FUZZ_SECONDS:-60}"

echo "Unit tests under AddressSanitizer and UndefinedBehaviorSanitizer"
ctest --test-dir sanitized --output-on-failure

echo ""
echo "Fuzzing the configuration for ${seconds} s"
mkdir -p corpus findings
cp src/tests/data/valid/*.yaml src/tests/data/invalid/*.yaml src/tests/fuzz/seeds/* corpus/
fuzz/tests/fuzz/pulsa-fuzz-config corpus \
    -dict=src/tests/fuzz/config.dict \
    -max_total_time="$seconds" -max_len=4096 -timeout=10 -rss_limit_mb=2048 \
    -artifact_prefix=findings/ -print_final_stats=1 2>fuzz.log || {
    tail -n 60 fuzz.log
    for finding in findings/*; do
        [[ -f $finding ]] || continue
        echo "--- $finding, base64:"
        base64 "$finding"
    done
    exit 1
}
grep -E '^(#[0-9]+.*DONE|stat::number_of_executed_units|stat::peak_rss_mb)' fuzz.log || true
echo "fuzz: no finding"
