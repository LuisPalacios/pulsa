#!/usr/bin/env bash
#
# health.sh — Run every checker the repo uses and report all findings.
#
# Read-only: no tool is allowed to rewrite files. Each check prints one
# summary line; the details of a failing check follow it. Exits non-zero
# when any check reports a finding or its tool is missing.
#
# Usage:
#   ./scripts/health.sh                    # every check
#   ./scripts/health.sh markdown harness   # only the named checks
#   ./scripts/health.sh -v                 # print every finding, not just the first 15
#   ./scripts/health.sh -h                 # this help
#
# Checks: shellcheck markdown harness schema selftest cpp
#
# An unknown check or option exits 2 before any check runs. A run in which
# no check ran fails.
#
# Tools: bash 4 or later; shellcheck, pnpm, node, uv and cmake on PATH, with the
# system's own C++23 compiler. Markdown tooling runs in pnpm's cache. The cpp
# check builds Pulsa in build/health with warnings as errors and runs its tests.

set -uo pipefail

# macOS ships bash 3.2, where mapfile does not exist and a check would abort halfway.
if ((BASH_VERSINFO[0] < 4)); then
    echo "health.sh: needs bash 4 or later, and this is bash $BASH_VERSION" >&2
    exit 1
fi

# Resolved before the cd below, so -h finds this file from any directory.
SELF="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)/$(basename "${BASH_SOURCE[0]}")"

cd "$(git rev-parse --show-toplevel)" || exit 1

# Every name the command line accepts: one per check.
# Each check has one "want" line in Main; the selftest check keeps both in step.
CHECKS="shellcheck markdown harness schema selftest cpp"

# Pinned tool versions. Bump deliberately; a new release can add findings.
MD_CONFIG="ai/skills/fixing-markdown/.markdownlint-cli2.jsonc"
MARKDOWNLINT="markdownlint-cli2@0.23.3"
HARNESS="ai/scripts"

if [[ -t 1 ]]; then
    G='\033[0;32m' R='\033[0;31m' D='\033[0;90m' N='\033[0m'
else
    G='' R='' D='' N=''
fi

failed=()
ran=0
tmp="$(mktemp -d)"
trap 'rm -rf "$tmp"' EXIT

# check NAME COMMAND... — runs COMMAND in a subshell, treats non-zero exit or
# any output on stdout/stderr as findings, and prints a one-line verdict. The
# subshell turns a check that aborts halfway into a failure, never a pass.
check() {
    local name="$1"; shift
    local out="$tmp/$name.log"
    local rc=0
    ran=$((ran + 1))
    ("$@") >"$out" 2>&1 || rc=$?
    if [[ $rc -eq 0 && ! -s "$out" ]]; then
        printf '  %bok%b    %s\n' "$G" "$N" "$name"
    else
        local count
        count=$(wc -l <"$out")
        printf '  %bFAIL%b  %s %b(%d)%b\n' "$R" "$N" "$name" "$D" "$count" "$N"
        if [[ $verbose -eq 1 || $count -le $MAX_LINES ]]; then
            sed 's/^/        /' "$out"
        else
            head -n "$MAX_LINES" "$out" | sed 's/^/        /'
            printf '        %b… %d more (run with -v)%b\n' "$D" $((count - MAX_LINES)) "$N"
        fi
        failed+=("$name")
    fi
}

# need TOOL NAME — records NAME as failed when TOOL is not on PATH.
need() {
    if ! command -v "$1" >/dev/null 2>&1; then
        printf '  %bFAIL%b  %s %b(%s not installed)%b\n' "$R" "$N" "$2" "$D" "$1" "$N"
        ran=$((ran + 1))
        failed+=("$2")
        return 1
    fi
}

want() {
    [[ ${#selected[@]} -eq 0 ]] && return 0
    local s
    for s in "${selected[@]}"; do
        [[ "$s" == "$1" ]] && return 0
    done
    return 1
}

# usage — prints this file's header comment, from "Usage:" to the blank
# line before the notes on tools.
usage() {
    sed -n '/^# Usage:/,/^# Tools:/p' "$SELF" | sed '$d' | sed -E 's/^# ?//'
}

# known NAME — true when NAME is a check.
known() {
    local c
    for c in $CHECKS; do
        [[ "$c" == "$1" ]] && return 0
    done
    return 1
}

verbose=0
MAX_LINES=15
selected=()
bad=()
for arg in "$@"; do
    case "$arg" in
        -h|--help) usage; exit 0 ;;
        -v|--verbose) verbose=1 ;;
        -*) bad+=("unknown option: $arg") ;;
        *) if known "$arg"; then selected+=("$arg"); else bad+=("unknown check: $arg"); fi ;;
    esac
done
if [[ ${#bad[@]} -gt 0 ]]; then
    {
        printf 'health.sh: %s\n' "${bad[@]}"
        printf 'Valid checks: %s\n' "$CHECKS"
        printf 'Options: -v, --verbose, -h, --help.\n'
    } >&2
    exit 2
fi

# ── Check bodies (quiet on success) ──────────────────────────────────

run_shellcheck() {
    local files
    mapfile -t files < <(git ls-files --cached --others --exclude-standard -- \
        '*.sh' .githooks/pre-push .githooks/commit-msg)
    [[ ${#files[@]} -gt 0 ]] || { echo "no shell script found"; return 1; }
    shellcheck -f gcc -x -P SCRIPTDIR "${files[@]}"
}

run_markdown() {
    # The shared config is read-only; never pass --fix in a health check.
    local out="$tmp/markdown.full" rc=0
    pnpm --silent dlx "$MARKDOWNLINT" --config "$MD_CONFIG" \
        "**/*.md" "#**/.git" "#**/node_modules" "#CONTINUITY*.md" "#tmp" "#build" \
        >"$out" 2>&1 || rc=$?
    # Keep lint findings concise, but retain diagnostics for tool/config failures.
    if ! grep -E ' error MD[0-9]+' "$out" && [[ $rc -ne 0 ]]; then
        cat "$out"
        printf 'markdownlint-cli2 exited with status %s\n' "$rc"
    fi
    return "$rc"
}

run_harness() {
    # Test shared maintenance tools, then verify both renders against ai/.
    local suite
    for suite in test_sync.py test_fixing_markdown.py test_coordinate_issues.py test_coordinate_roadmap.py \
        test_work_issue_access.py; do
        uv run -q "$HARNESS/$suite" >"$tmp/harness-test.full" 2>&1 \
            || { cat "$tmp/harness-test.full"; return 1; }
    done
    uv run -q "$HARNESS/sync.py" verify --quiet
}

run_schema() {
    # The configuration's JSON Schema against the loader's fixtures; silent when they agree.
    uv run -q tests/schema/check_schema.py
}

run_selftest() {
    bash scripts/test-health-args.sh >"$tmp/selftest.full" 2>&1 \
        || { cat "$tmp/selftest.full"; return 1; }
    bash scripts/test-githooks.sh >"$tmp/githooks.full" 2>&1 \
        || { cat "$tmp/githooks.full"; return 1; }
    bash scripts/test-gh-as-owner.sh >"$tmp/gh-as-owner.full" 2>&1 \
        || { cat "$tmp/gh-as-owner.full"; return 1; }
    bash scripts/test-release.sh >"$tmp/release.full" 2>&1 \
        || { cat "$tmp/release.full"; return 1; }
    bash scripts/test-install.sh >"$tmp/install.full" 2>&1 \
        || { cat "$tmp/install.full"; return 1; }
    if command -v powershell.exe >/dev/null; then
        # Windows PowerShell must discover its own modules even when I start Bash from pwsh.
        env -u PSModulePath -u PSMODULEPATH powershell.exe -NoProfile -File scripts/test-install.ps1 >"$tmp/install-ps.full" 2>&1 \
            || { cat "$tmp/install-ps.full"; return 1; }
        if command -v pwsh.exe >/dev/null; then
            pwsh.exe -NoProfile -File scripts/test-install.ps1 >"$tmp/install-pwsh.full" 2>&1 \
                || { cat "$tmp/install-pwsh.full"; return 1; }
        fi
    fi
}

run_cpp() {
    # Quiet on success: the logs are shown only when a step fails.
    local dir="build/health"
    cmake -S . -B "$dir" -DCMAKE_BUILD_TYPE=Release >"$tmp/cpp-configure.full" 2>&1 \
        || { tail -n 30 "$tmp/cpp-configure.full"; return 1; }
    cmake --build "$dir" --config Release >"$tmp/cpp-build.full" 2>&1 \
        || { grep -E -m 30 'error|warning' "$tmp/cpp-build.full" || tail -n 30 "$tmp/cpp-build.full"; return 1; }
    ctest --test-dir "$dir" -C Release --no-tests=error --output-on-failure >"$tmp/cpp-test.full" 2>&1 \
        || { tail -n 40 "$tmp/cpp-test.full"; return 1; }
}

# ── Main ─────────────────────────────────────────────────────────────

echo "Health check"
echo ""

want shellcheck && need shellcheck shellcheck && check shellcheck run_shellcheck
want markdown   && need pnpm markdown         && check markdown   run_markdown
want harness    && need uv harness && need pnpm harness && need node harness \
                && check harness run_harness
want schema     && need uv schema && check schema run_schema
want selftest   && check selftest run_selftest
want cpp        && need cmake cpp && check cpp run_cpp

echo ""
if [[ $ran -eq 0 ]]; then
    printf '  %bFAIL%b  no check ran\n' "$R" "$N"
    exit 1
elif [[ ${#failed[@]} -eq 0 ]]; then
    printf '  %bok%b    all checks clean\n' "$G" "$N"
else
    printf '  %bFAIL%b  %d check(s) with findings: %s\n' "$R" "$N" "${#failed[@]}" "${failed[*]}"
    exit 1
fi
