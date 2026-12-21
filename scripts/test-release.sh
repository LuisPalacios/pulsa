#!/usr/bin/env bash
# I pass the real draft files to the signer, with local stand-ins for Git and GitHub.
set -euo pipefail
cd "$(dirname "$0")/.."
pub=$(awk '{print $3, $4}' allowed_signers)
grep -Fxq "TRUSTED_KEY='$pub'" scripts/install.sh
grep -Fxq "    \$TrustedKey = '$pub'" scripts/install.ps1

tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
mkdir "$tmp/scripts" "$tmp/pulsa-gate"
cp scripts/draft-release.cjs "$tmp/"
# Select a disposable key file instead of the user's agent, including on Windows.
sed 's|-f "[^"]*/key.pub"|-f fixture-key|' scripts/sign-release.sh >"$tmp/scripts/sign-release.sh"
cd "$tmp"
unset SSH_AUTH_SOCK
ssh-keygen -q -t ed25519 -N '' -f fixture-key
printf 'pulsa-release namespaces="pulsa-release" %s\n' "$(cat fixture-key.pub)" >allowed_signers
export SHA=0123456789abcdef0123456789abcdef01234567
node <<'JS'
const fs = require('node:fs')
const assert = require('node:assert/strict')
const draft = require('./draft-release.cjs')
const sha = process.env.SHA
const ctx = { eventName: 'push', ref: 'refs/tags/v1.2.3', repo: { owner: 'example', repo: 'test' }, runId: 7 }
const names = ['pulsa-linux-x86_64.tar.gz', 'pulsa-macos-arm64.zip', 'pulsa-windows-x64.zip']
for (const name of names) {
  const folder = 'packages/package-' + name.split('-')[1]
  fs.mkdirSync(folder, { recursive: true })
  fs.writeFileSync(folder + '/' + name, name)
}
const releases = []
const assets = []
const repos = {
  getCommit: async ({ ref }) => {
    assert.equal(ref, ctx.ref)
    return { data: { sha } }
  },
  createRelease: async release => {
    assert.equal(release.draft, true)
    assert.equal(release.target_commitish, sha)
    fs.writeFileSync('body', release.body.replaceAll('\n', '\r\n'))
    releases.push(release)
    return { data: { draft: true, id: 8 } }
  },
  uploadReleaseAsset: async ({ release_id, name, data }) => {
    assert.equal(release_id, 8)
    assets.push(name)
    fs.writeFileSync('asset-' + assets.length, data)
    fs.appendFileSync('assets', [name, assets.length, 'uploaded'].join('\t') + '\n')
  }
}
const github = { rest: { repos }, paginate: async () => releases }
async function test() {
  await assert.rejects(draft(github, { ...ctx, eventName: 'workflow_dispatch' }, sha), /tag push/)
  await assert.rejects(draft(github, ctx, 'f'.repeat(40)), /moved/)
  fs.writeFileSync('packages/package-linux/extra', '')
  await assert.rejects(draft(github, ctx, sha), /Expected exactly/)
  fs.unlinkSync('packages/package-linux/extra')
  assert.equal(releases.length, 0)
  await draft(github, ctx, sha)
  await assert.rejects(draft(github, ctx, sha), /already exists/)
  releases[0].draft = false
  await assert.rejects(draft(github, ctx, sha), /already exists/)
  assert.deepEqual(assets, [...names, 'checksums.sha256'])
}
test().catch(error => { console.error(error); process.exitCode = 1 })
JS

cat >scripts/git <<'EOF'
#!/usr/bin/env bash
case "$*" in
    'rev-parse --verify refs/tags/v1.2.3^{commit}') echo "$SHA" ;;
    'rev-parse --git-common-dir') echo . ;;
    "merge-base --is-ancestor $SHA origin/main") exit 0 ;;
    *) exit 1 ;;
esac
EOF
cat >scripts/gh-as-owner.sh <<'EOF'
#!/usr/bin/env bash
set -eu
case "$*" in
    --owner) echo example ;;
    'repo view '*) echo example/test ;;
    'api repos/example/test/commits/refs/tags/v1.2.3 '*) echo "$SHA" ;;
    'api repos/example/test/releases --paginate '*) echo 8 ;;
    'api repos/example/test/releases/8 --jq .body') cat body ;;
    'api repos/example/test/actions/runs/7 '*) cat info ;;
    'api repos/example/test/releases/8 --jq '*) cat assets ;;
    'api repos/example/test/releases/assets/'*) cat "asset-${2##*/}" ;;
    'run download 7 -R example/test -n package-'*) mkdir "$9"; cp "packages/$7/"* "$9/" ;;
    'release upload v1.2.3 '*)
        cp "$4" asset-5
        printf 'checksums.sha256.sig\t5\tuploaded\n' >>assets ;;
    'api repos/example/test/releases/8 -X PATCH -F draft=false '*)
        test -s asset-5 && touch published && echo 'https://example.org/release' ;;
    *) exit 1 ;;
esac
EOF
chmod +x scripts/git scripts/gh-as-owner.sh
export PATH="$PWD/scripts:$PATH"
refuse() {
    if bash scripts/sign-release.sh v1.2.3 >log 2>&1 || [[ -e published || -e asset-5 ]]; then
        echo "Unexpected success for $1"; exit 1
    fi
    grep -Fq "$1" log || { cat log; exit 1; }
}
refuse 'gate.sh'
touch "pulsa-gate/$SHA"
echo ".github/workflows/release.yml push v1.2.3 $SHA failure" >info
refuse 'successful tag workflow'
echo ".github/workflows/release.yml push v1.2.3 $SHA success" >info
cp asset-1 original
echo tampered >asset-1
refuse 'differs from the workflow'
mv original asset-1
cp asset-4 original
echo tampered >>asset-4
refuse 'Manifest differs'
mv original asset-4
bash scripts/sign-release.sh --dry-run v1.2.3
[[ ! -e asset-5 && ! -e published ]]
bash scripts/sign-release.sh v1.2.3
test -f published
{ printf 'pulsa v1.2.3\n'; cat asset-4; } |
    ssh-keygen -Y verify -f allowed_signers -I pulsa-release -n pulsa-release -s asset-5
echo 'release: all cases pass'
