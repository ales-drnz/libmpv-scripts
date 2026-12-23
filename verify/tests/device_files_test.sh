#!/usr/bin/env bash
# Copyright © 2026 & onwards, Alessandro Di Ronza <ales.drnz@gmail.com>.
# All rights reserved.
# Use of this source code is governed by BSD 3-Clause license that can be found in the LICENSE file.

# Checks .github/ci/device_files.py, which tells the Summary of Check
# mpv_audio_kit the test files that never started, and that the artifacts
# it waits for are the ones of the matrix.
#
# Usage: bash verify/tests/device_files_test.sh

set -uo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
CHECK="$ROOT/.github/workflows/check-mpv-audio-kit.yml"
TMP="$(mktemp -d)"
trap 'rm -rf "$TMP"' EXIT

failures=0
expect() { # what, expected, found
  [[ "$2" == "$3" ]] && return
  echo "FAIL: $1: expected '$2', found '$3'"
  failures=$((failures + 1))
}
never() { python3 -B "$ROOT/.github/ci/device_files.py" "$TMP/logs" "$@"; }
fresh() {
  rm -rf "$TMP/logs"
  local a
  for a in 24 29 34 36-tv 34-wear; do
    mkdir -p "$TMP/logs/android-emu-$a"
    echo 'smoke_test.dart pass' > "$TMP/logs/android-emu-$a/summary-$a.txt"
  done
  for a in 1 2 3; do
    mkdir -p "$TMP/logs/ios-integration-$a-512"
    echo '--- smoke_test.dart: pass' > "$TMP/logs/ios-integration-$a-512/summary.txt"
  done
}
BOTH=(ios-integration=success android-emu=success)

fresh
expect "every file started" "" "$(never "${BOTH[@]}")"

echo 'boot infra' >> "$TMP/logs/android-emu-36-tv/summary-36-tv.txt"
echo '--- tls_test.dart: launch-timeout' >> "$TMP/logs/ios-integration-2-512/summary.txt"
echo '--- fft_test.dart: pass (launch-timeout, then re-pass)' >> "$TMP/logs/ios-integration-2-512/summary.txt"
expect "the files that never started" \
  $'ios-integration-2-512: tls_test.dart\nandroid-emu-36-tv: boot' "$(never "${BOTH[@]}")"

fresh
rm -r "$TMP/logs/android-emu-29"
: > "$TMP/logs/ios-integration-3-512/summary.txt"
expect "a device without logs, and one with an empty summary" \
  $'ios-integration-3: no summary in its logs\nandroid-emu-29: no summary in its logs' "$(never "${BOTH[@]}")"

rm -r "$TMP/logs"
expect "no logs at all" 8 "$(never "${BOTH[@]}" | wc -l)"
expect "a job that did not run waits for no logs" "" "$(never ios-integration=skipped android-emu=skipped)"

# The matrix of the workflow and the artifacts of the script.
found="$(sed -nE 's/^ *- \{api: ([0-9]+), target: ([a-z_-]+).*/\1 \2/p' "$CHECK" |
  sed -E 's/ google_apis$//; s/ android-(tv|wear)$/-\1/; s/^/android-emu-/')"
found+=$'\n'"$(sed -nE '/^  ios-integration:/,/^  [a-z-]+:$/s/^ *part: \[(.*)\]$/\1/p' "$CHECK" |
  tr -d ' ' | tr ',' '\n' | sed 's/.*/ios-integration-&-*/')"
listed="$(python3 -B -c 'import sys; sys.path.insert(0, sys.argv[1]); import device_files as d
print("\n".join(a for l in d.ARTIFACTS.values() for a in l))' "$ROOT/.github/ci")"
expect "the artifacts are the ones of the matrix" "$(sort <<< "$found")" "$(sort <<< "$listed")"

if ((failures)); then
  echo "device_files_test: $failures failure(s)"
  exit 1
fi
echo "device_files_test: ok"
