#!/usr/bin/env bash
# Copyright © 2026 & onwards, Alessandro Di Ronza <ales.drnz@gmail.com>.
# All rights reserved.
# Use of this source code is governed by BSD 3-Clause license that can be found in the LICENSE file.

# Checks that the memcheck jobs of checks.yml run every mode of the native
# tests between them, each once, and that the AddressSanitizer jobs do: a
# mode that no part has would be lost in silence. And that one job alone,
# once, makes the struct layout of the release.
#
# Usage: bash verify/tests/native_parts_test.sh

set -uo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
list() { SHARD="$1" bash "$ROOT/verify/tests/native/run.sh" --list; }
whole="$(list 1/1 | sort)"
[[ "$(wc -l <<<"$whole")" -gt 300 ]] || { echo "FAIL: the list has $(wc -l <<<"$whole") modes"; exit 1; }
CHECKS="$ROOT/.github/workflows/checks.yml"
together() { local part; for part in $1; do list "$part"; done | sort; }
whole_in() { # <what> <parts>
  [[ -n "$2" ]] || { echo "FAIL: checks.yml has no part of $1"; exit 1; }
  if ! diff <(echo "$whole") <(together "$2"); then
    echo "FAIL: the parts of $1 in checks.yml are not the whole suite, once"
    exit 1
  fi
}
memcheck="$(sed -n '/name: memcheck/,/timeout:/s/^ *shard: //p' "$CHECKS")"
whole_in memcheck "$memcheck"
asan="$(sed -nE 's/^ *run: SHARD=([0-9/]+) .*native\/run\.sh .*/\1/p' "$CHECKS")"
whole_in ASan "$asan"
# The comparison sees a part that is not there.
if diff <(echo "$whole") <(together "$(tail -n +2 <<<"$memcheck")") > /dev/null; then
  echo "FAIL: a part left out is not seen"
  exit 1
fi
[[ "$(grep -c 'name: struct-layout$' "$CHECKS")" -eq 1 ]] ||
  { echo "FAIL: the struct layout is not made once"; exit 1; }
if list 5/4 > /dev/null 2>&1; then echo "FAIL: 5/4 is taken for a part"; exit 1; fi
echo "native_parts_test: ok"
