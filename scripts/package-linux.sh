#!/usr/bin/env bash
# I run this inside scripts/Containerfile.release after a clean Release build.
set -euo pipefail
version="$1"
commit="$2"
archive=pulsa-linux-x86_64.tar.gz

ctest --test-dir build --output-on-failure --no-tests=error
mkdir package
install -s build/src/cli/pulsa build/src/tray/pulsa-tray build/src/tray/pulsa-settings package/
install -m 644 src/src/tray/linux/pulsa.{desktop,svg} src/LICENSE src/NOTICE package/
tar -czf "$archive" -C package pulsa pulsa-tray pulsa-settings pulsa.desktop pulsa.svg LICENSE NOTICE

# Give the desktop tests their usual build paths, pointing only at extracted files.
mkdir -p check/src/{tray,cli}
tar -xzf "$archive" -C check/src/tray
ln -s ../tray/pulsa check/src/cli/pulsa
desktop-file-validate check/src/tray/pulsa.desktop
[[ "$(check/src/cli/pulsa --version)" == "pulsa $version (${commit:0:7})" ]]

# Reject higher symbol requirements even if the build image gains a newer runtime.
check_abi() {
    local binary="$1" family="$2" limit="$3" required
    required="$(readelf -W --version-info "$binary" |
        sed -n "s/.*Name: ${family}_\\([0-9.]*\\) .*/\\1/p" | sort -V | tail -1)"
    echo "$binary requires ${family}_$required (limit $limit)"
    [[ -n "$required" ]] && dpkg --compare-versions "$required" le "$limit"
}
echo "Testing against GTK $(pkg-config --modversion gtk4)"
for binary in check/src/tray/{pulsa,pulsa-tray,pulsa-settings}; do
    test -x "$binary"
    LC_ALL=C grep -aFq "Pulsa $version $commit" "$binary"
    check_abi "$binary" GLIBC 2.39
    check_abi "$binary" GLIBCXX 3.4.33
    dependencies="$(ldd -r "$binary")"
    if grep -Eq 'not found|undefined symbol' <<<"$dependencies"; then
        echo "$dependencies" >&2
        exit 1
    fi
done
timeout 2m bash src/tests/tray/check-linux.sh "$PWD/check"
timeout 2m bash src/tests/settings/check-linux.sh "$PWD/check"
