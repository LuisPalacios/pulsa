#!/usr/bin/env bash
# I sign on the machine that gated the tagged commit. No signing key goes to Actions.
set -euo pipefail
cd "$(dirname "$0")/.."
die() { echo "sign-release: $*" >&2; exit 1; }
dry=false
if [[ ${1:-} == --dry-run ]]; then dry=true; shift; fi
[[ $# == 1 && $1 =~ ^v[0-9]+\.[0-9]+\.[0-9]+$ ]] || die 'usage: sign-release.sh [--dry-run] vX.Y.Z'
tag=$1
commit=$(git rev-parse --verify "refs/tags/$tag^{commit}") || die 'Missing local tag'
git merge-base --is-ancestor "$commit" origin/main || die 'Fetch origin and check that the tag is on main'
[[ -f "$(git rev-parse --git-common-dir)/pulsa-gate/$commit" ]] || die "Run scripts/gate.sh on $commit first"

owner=./scripts/gh-as-owner.sh
repo=$("$owner" repo view --json nameWithOwner --jq .nameWithOwner)
[[ "$repo" == "$("$owner" --owner)/"* ]] || die 'Unexpected repository owner'
api() { "$owner" api "repos/$repo/$1" "${@:2}"; }
check_tag() {
    [[ "$(api "commits/refs/tags/$tag" --jq .sha)" == "$commit" ]] || die 'Remote tag differs'
}
check_tag
id=$(api releases --paginate --jq ".[] | select(.tag_name == \"$tag\" and .draft) | .id")
[[ "$id" =~ ^[0-9]+$ ]] || die 'Expected exactly one draft'
release="releases/$id"
run=$(api "$release" --jq '.body' | tr -d '\r' | sed -nE 's/^<!-- pulsa-run ([0-9]+) -->$/\1/p')
[[ $run =~ ^[0-9]+$ ]] || die 'Missing or ambiguous build run'
info=$(api "actions/runs/$run" --jq '[.path,.event,.head_branch,.head_sha,.conclusion] | join(" ")')
[[ "$info" == ".github/workflows/release.yml push $tag $commit success" ]] || die 'Expected a successful tag workflow on this commit'

tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
packages=(pulsa-linux-x86_64.tar.gz pulsa-macos-arm64.zip pulsa-windows-x64.zip)
sums=checksums.sha256
sig=$sums.sig
hash=(sha256sum)
if ! command -v sha256sum >/dev/null; then hash=(shasum -a 256); fi

# Use asset IDs and compare the complete list again before publishing.
snapshot() {
    api "$release" --jq "select(.draft and .tag_name == \"$tag\") | .assets[] | [.name,.id,.state] | @tsv" | LC_ALL=C sort
}
download() {
    local asset
    asset=$(awk -F '\t' -v file="$1" '$1 == file && $3 == "uploaded" {print $2}' "$tmp/assets")
    [[ "$asset" =~ ^[0-9]+$ ]] || die "Missing or duplicate asset $1"
    api "releases/assets/$asset" -H 'Accept: application/octet-stream' >"$tmp/$1"
    [[ -s "$tmp/$1" ]] || die "Empty asset $1"
}
snapshot >"$tmp/assets"
[[ $(wc -l <"$tmp/assets") -eq 4 ]] || die 'Expected three packages and one unsigned manifest'
download "$sums"
for file in "${packages[@]}"; do
    download "$file"
    platform=${file#pulsa-}
    platform=${platform%%-*}
    "$owner" run download "$run" -R "$repo" -n "package-$platform" -D "$tmp/$platform"
    cmp "$tmp/$file" "$tmp/$platform/$file" || die "$file differs from the workflow artifact"
    digest=$("${hash[@]}" <"$tmp/$file" | awk '{print $1}')
    printf '%s  %s\n' "$digest" "$file" >>"$tmp/recomputed"
done
cmp "$tmp/recomputed" "$tmp/$sums" || die 'Manifest differs from the packages'

keygen=ssh-keygen
if [[ -x /c/Windows/System32/OpenSSH/ssh-keygen.exe ]]; then
    keygen=/c/Windows/System32/OpenSSH/ssh-keygen.exe
fi
# A public key file selects the matching private key in the local SSH agent.
awk '$1 == "pulsa-release" && $3 == "ssh-ed25519" {print $3, $4}' allowed_signers >"$tmp/key.pub"
[[ $(wc -l <"$tmp/key.pub") -eq 1 ]] || die 'Expected one Pulsa public key'
{ printf 'pulsa %s\n' "$tag"; cat "$tmp/$sums"; } >"$tmp/message"
echo "Signing Pulsa $tag from $commit (run $run)"
"$keygen" -Y sign -f "$tmp/key.pub" -n pulsa-release "$tmp/message"
mv "$tmp/message.sig" "$tmp/$sig"
"$keygen" -Y verify -f allowed_signers -I pulsa-release -n pulsa-release -s "$tmp/$sig" <"$tmp/message"
if $dry; then echo 'Signature verified. Dry run, no upload.'; exit 0; fi

snapshot | cmp - "$tmp/assets" || die 'Draft changed during verification'
"$owner" release upload "$tag" "$tmp/$sig" -R "$repo"
snapshot >"$tmp/signed"
awk -F '\t' -v name="$sig" '$1 != name' "$tmp/signed" | cmp - "$tmp/assets" || die 'Draft assets changed'
mv "$tmp/signed" "$tmp/assets"
mv "$tmp/$sig" "$tmp/local.sig"
download "$sig"
cmp "$tmp/local.sig" "$tmp/$sig" || die 'Signature upload differs'
check_tag
snapshot | cmp - "$tmp/assets" || die 'Draft changed after signing'
url=$(api "$release" -X PATCH -F draft=false --jq 'select(.draft == false) | .html_url')
[[ -n "$url" ]] || die 'Check release status on GitHub'
echo "$url"
