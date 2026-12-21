# Releasing Pulsa

I keep the [local merge gate](design.md#63-local-merge-gate-and-release-builds-on-github) separate from [Release](../.github/workflows/release.yml). I authorize a tag push and publication separately. The tag starts the builds. Only my local signing command can publish through this procedure.

## Rehearse without publishing

Once the workflow is on `main`, I open **Actions → Release → Run workflow**, select the revision and use `v0.0.0` for the rehearsal. I expect three downloadable artifacts and a summary with queue and execution times per platform. The draft job must be skipped. I check installation on clean machines before the first release.

I check the scripts offline with `./scripts/health.sh selftest`. For a local package check I use a clean checkout and run the commands for the system I am testing.

### Windows x64

I use PowerShell 7 with Visual Studio and CMake.

```powershell
cmake -S . -B build/release -A x64 "-DPULSA_VERSION=v0.0.0"
cmake --build build/release --config Release
ctest --test-dir build/release -C Release --output-on-failure --no-tests=error
./scripts/package-windows.ps1 -BuildDir build/release -OutputDir dist -Version v0.0.0 -Commit (git rev-parse HEAD)
```

### Apple silicon

I close Pulsa Settings and run this in a graphical session. The last step verifies the extracted bundle and asks its tray to open the bundled settings app.

```bash
cmake -S . -B build/release -G Ninja -DCMAKE_BUILD_TYPE=Release -DPULSA_VERSION=v0.0.0
cmake --build build/release
ctest --test-dir build/release --output-on-failure --no-tests=error
bash scripts/package-macos.sh build/release dist v0.0.0 "$(git rev-parse HEAD)"
```

### Linux x86_64

I use Docker with BuildKit. The script archives committed inputs from `HEAD`, builds on the pinned Ubuntu 24.04 base and runs CTest, ABI checks and desktop tests without network access.

```bash
bash scripts/release-linux.sh v0.0.0 dist
```

## Prepare a draft

I update a clean checkout, review the exact commit and choose a new version. I replace the example version below throughout. A squash merge needs its own gate pass.

```bash
git switch main
git pull --ff-only origin main
git log -1 --oneline
./scripts/gate.sh
```

After a full pass I tag the reviewed commit and push that tag alone.

```bash
git tag -a v1.2.3 -m "Pulsa v1.2.3"
git push origin refs/tags/v1.2.3
```

I check the run and its three packages. Windows ships a ZIP, macOS a zipped `Pulsa.app` and Linux a tarball. A successful tag run adds the packages and `checksums.sha256` to a draft. I keep the run reference in the draft body.

## Sign and publish

I use the same clone, with the local gate marker, the owner's GitHub CLI login and the release key in my SSH agent. On Windows I run the following in Git Bash. I check the agent prompt before approving. The dry run makes and verifies a local signature and discards it.

```bash
./scripts/sign-release.sh --dry-run v1.2.3
```

I check the tag, commit and run again. When I am ready to publish I run the following once.

```bash
./scripts/sign-release.sh v1.2.3
```

The signer checks the workflow, compares all three draft packages with the run artifacts, recomputes the manifest and verifies the local signature. It reads back the uploaded signature and checks the asset IDs again before publishing.

I finish within the seven-day artifact retention period. If a job fails I inspect the run and the draft before retrying. The workflow refuses to replace an existing draft or release. If a signature upload or publication is interrupted I check GitHub for the actual state before taking further action. I keep signed drafts and published releases intact. If the run artifacts have expired I prepare a fresh version.

## Verify a download

I use a trusted copy of [allowed_signers](../allowed_signers) and put the manifest, signature and downloaded package in the same directory. With Bash, I substitute the tag and package name I chose. The signature covers the literal prefix, the exact version, one LF and the unchanged manifest.

```bash
set -eo pipefail
tag=v1.2.3
package=pulsa-linux-x86_64.tar.gz
{ printf 'pulsa %s\n' "$tag"; cat checksums.sha256; } |
    ssh-keygen -Y verify -f allowed_signers -I pulsa-release -n pulsa-release -s checksums.sha256.sig
expected=$(awk -v file="$package" '$2 == file {print $1}' checksums.sha256)
if command -v sha256sum >/dev/null; then
    actual=$(sha256sum <"$package")
else
    actual=$(shasum -a 256 <"$package")
fi
[[ "$expected" == "${actual%% *}" ]] && echo "Verified $package"
```

I only extract the package after both checks succeed. The [installers](../README.md#install) automate these checks.

I checked GitHub's [manual runs](https://docs.github.com/en/actions/how-tos/manage-workflow-runs/manually-run-a-workflow), [release API](https://docs.github.com/en/rest/releases/releases), [artifact downloads](https://cli.github.com/manual/gh_run_download), [OpenSSH signing](https://man.openbsd.org/ssh-keygen), [Windows SmartScreen](https://learn.microsoft.com/en-ie/windows/apps/package-and-deploy/publish-first-app) and [macOS download warnings](https://support.apple.com/en-us/102445) on 2026-12-21.
