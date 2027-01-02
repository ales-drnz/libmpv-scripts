#!/usr/bin/env bash
# Copyright © 2026 & onwards, Alessandro Di Ronza <ales.drnz@gmail.com>.
# All rights reserved.
# Use of this source code is governed by BSD 3-Clause license that can be found in the LICENSE file.

# Checks that images.yml fills, on main, every cache that build.yml reads,
# and that each path of .github/not-tested.txt is in the repository: an image
# left out is made again by every release, and a path that moved counts again,
# both in silence.
#
# Usage: bash verify/tests/images_test.sh

set -uo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
W="$ROOT/.github/workflows"
# <target> <scope> of each image with a cache, the two arches of linux apart.
read_by_build="$(awk '$1 == "target:" { t = $2 }
  $1 == "cache-from:" { s = $0; sub(/.*scope=/, "", s); print t, s }' "$W/build.yml" |
  sed -E 's/^(.*)\$\{\{ matrix\.arch \}\}$/\1x86_64\n\1aarch64/' | sort -u)"
filled="$(sed -nE 's/^ *- \{ scope: ([a-z0-9_-]+), target: ([a-z]+).*/\2 \1/p' "$W/images.yml" | sort -u)"
[[ "$(wc -l <<<"$read_by_build")" -ge 7 ]] || { echo "FAIL: build.yml reads few caches: $read_by_build"; exit 1; }
diff <(echo "$read_by_build") <(echo "$filled") ||
  { echo "FAIL: the images of images.yml (>) are not those of build.yml (<)"; exit 1; }
while read -r path; do
  [[ -e "$ROOT/$path" ]] || { echo "FAIL: .github/not-tested.txt names $path, which is not there"; exit 1; }
done < <(sed '/^#/d; /^$/d' "$ROOT/.github/not-tested.txt")
echo "images_test: ok"
