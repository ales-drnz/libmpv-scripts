#!/usr/bin/env bash
# Copyright © 2026 & onwards, Alessandro Di Ronza <ales.drnz@gmail.com>.
# All rights reserved.
# Use of this source code is governed by BSD 3-Clause license that can be found in the LICENSE file.

# Checks .github/ci/fetch_libs.sh with a fake gh, and that nothing downloads
# a Build without it.
#
# Usage: bash verify/tests/fetch_libs_test.sh

set -uo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
TMP="$(mktemp -d)"
trap 'rm -rf "$TMP"' EXIT
mkdir "$TMP/bin"
cat > "$TMP/bin/gh" <<'FAKE'
#!/usr/bin/env bash
echo "$*" >> "$FAKE.calls"
dir="${*: -1}"
[[ -z "$(ls -A "$dir")" ]] || touch "$FAKE.dirty"
put() { echo library > "$dir/a.so"; echo "{\"assets\":{\"a.so\":\"$1\"}}" > "$dir/manifest.json"; }
good="$(echo library | sha256sum | cut -d' ' -f1)"
n="$(wc -l < "$FAKE.calls")"
case "$FAKE_GH_DOES" in
  works) put "$good" ;;
  hangs-once) if ((n == 1)); then touch "$dir/half"; exec sleep 30; fi; put "$good" ;;
  resets-twice) if ((n < 3)); then touch "$dir/half"; echo 'read: connection reset by peer' >&2; exit 1; fi; put "$good" ;;
  resets) echo 'read: connection reset by peer' >&2; exit 1 ;;
  missing) echo 'no artifact matches any of the names or patterns provided' >&2; exit 1 ;;
  other) put 0000 ;;
  bare) echo library > "$dir/a.so" ;;
esac
FAKE
chmod +x "$TMP/bin/gh"
failures=0
check() { # <what gh does> <exit> <tries> <a line it prints>
  local got=0
  export FAKE="$TMP/$1" FAKE_GH_DOES="$1"
  : > "$FAKE.calls"
  PATH="$TMP/bin:$PATH" MAK_FETCH_SECONDS=1 MAK_FETCH_PAUSE=0 \
    bash "$ROOT/.github/ci/fetch_libs.sh" 77 libs "$TMP/dir" > "$TMP/out" 2>&1 || got=$?
  if [[ $got -ne $2 || "$(wc -l < "$FAKE.calls")" -ne $3 || -e "$FAKE.dirty" ]] || ! grep -qF -- "$4" "$TMP/out"; then
    echo "FAIL: $1: want exit $2 in $3 tries and \"$4\", got exit $got in $(wc -l < "$FAKE.calls"):"; cat "$TMP/out"
    failures=$((failures + 1))
  fi
}
check works 0 1 "a.so OK"
check hangs-once 0 2 "did not download (try 1 of 3)"
check resets-twice 0 3 "did not download (try 2 of 3)"
check resets 1 3 "did not download in three tries"
check missing 1 1 "has no artifact libs"
check other 1 1 "a.so of Build 77 is not the one of its manifest"
check bare 0 1 "libs of Build 77: downloaded"

# Nothing else downloads a Build.
direct() { grep -rnE '^[^#]*gh run download' "$@" | grep -v '/fetch_libs'; }
echo '        run: gh run download 1' > "$TMP/bad.yml"
[[ -n "$(direct "$TMP/bad.yml")" ]] || { echo "FAIL: the search finds no direct download"; failures=$((failures + 1)); }
found="$(cd "$ROOT" && direct .github verify)"
if [[ -n "$found" ]]; then
  echo "FAIL: use fetch_libs.sh, which tries again, in place of:"; echo "$found"
  failures=$((failures + 1))
fi
if ((failures)); then echo "fetch_libs_test: $failures failure(s)"; exit 1; fi
echo "fetch_libs_test: ok"
