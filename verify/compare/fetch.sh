#!/usr/bin/env bash
# Copyright © 2026 & onwards, Alessandro Di Ronza <ales.drnz@gmail.com>.
# All rights reserved.
# Use of this source code is governed by BSD 3-Clause license that can be found in the LICENSE file.

# fetch.sh <Build run id> <asset>: the asset of that Build in cmp/new, with
# its manifest, and the one of the last published release before it in
# cmp/old. cmp/<side>/library is the path of the library to load. Both are
# checked against their manifests. Needs gh with GH_TOKEN; KIT_REPO is where
# the releases are.
set -euo pipefail
run="$1" asset="$2" kit="${KIT_REPO:-ales-drnz/mpv_audio_kit}"
mkdir -p cmp/old cmp/new cmp/build
bash "$(dirname "${BASH_SOURCE[0]}")/../../.github/ci/fetch_libs.sh" "$run" libmpv-release cmp/build "${GITHUB_REPOSITORY:-ales-drnz/libmpv-scripts}"
cp "cmp/build/$asset" cmp/build/manifest.json cmp/new/
release="$(sed -n 's/.*"release": *"r\([0-9]*\)".*/\1/p' cmp/new/manifest.json | head -n 1)"
previous="$(gh release list -R "$kit" --exclude-drafts --limit 200 --json tagName --jq '.[].tagName' |
  sed -n 's/^libmpv-r\([0-9]*\)$/\1/p' | sort -n | awk -v n="$release" '$1 < n' | tail -n 1)"
[[ -n "$release" && -n "$previous" ]] || { echo "::error::no release before r$release" >&2; exit 1; }
gh release download "libmpv-r$previous" -R "$kit" -p "$asset" -p manifest.json -D cmp/old
echo "r$previous beside r$release: $asset"
sha() { if command -v sha256sum > /dev/null; then sha256sum "$1"; else shasum -a 256 "$1"; fi | sed 's/^\\//' | cut -d' ' -f1; }
for side in old new; do
  grep -q "\"$(sha "cmp/$side/$asset")\"" "cmp/$side/manifest.json" ||
    { echo "::error::$side $asset is not the one of its manifest" >&2; exit 1; }
  library="cmp/$side/$asset"
  if [[ "$asset" == *.zip ]]; then
    unzip -q "$library" -d "cmp/$side"
    library="$(find "cmp/$side" -path '*.framework/Versions/A/libmpv' -type f | head -n 1)"
  fi
  [[ -f "$library" ]] || { echo "::error::no library in $side $asset" >&2; exit 1; }
  echo "$library" > "cmp/$side/library"
done
