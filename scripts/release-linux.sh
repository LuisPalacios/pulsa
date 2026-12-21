#!/usr/bin/env bash
# Usage: bash scripts/release-linux.sh vX.Y.Z OUTPUT_DIR
# I send only the committed build inputs to Docker and export only the tested archive.
set -euo pipefail

if [[ $# != 2 || ! $1 =~ ^v[0-9]+\.[0-9]+\.[0-9]+$ || -z $2 ]]; then
    echo "usage: release-linux.sh vX.Y.Z OUTPUT_DIR" >&2
    exit 2
fi

commit="$(git rev-parse HEAD)"
git archive "$commit" CMakeLists.txt cmake src tests LICENSE NOTICE \
    scripts/Containerfile.release scripts/package-linux.sh |
    docker build --platform linux/amd64 --progress plain -f scripts/Containerfile.release \
        --build-arg "VERSION=$1" --build-arg "COMMIT=$commit" --output "type=local,dest=$2" -
