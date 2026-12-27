#!/usr/bin/env bash
# Copyright © 2026 & onwards, Alessandro Di Ronza <ales.drnz@gmail.com>.
# All rights reserved.
# Use of this source code is governed by BSD 3-Clause license that can be found in the LICENSE file.

# Checks that the memcheck jobs of checks.yml run every mode of the native
# tests between them, each once: a mode that no part has would be lost in
# silence.
#
# Usage: bash verify/tests/native_parts_test.sh

set -uo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
list() { SHARD="$1" bash "$ROOT/verify/tests/native/run.sh" --list; }
whole="$(list 1/1 | sort)"
[[ "$(wc -l <<<"$whole")" -gt 300 ]] || { echo "FAIL: the list has $(wc -l <<<"$whole") modes"; exit 1; }
parts="$(sed -n '/name: memcheck/,/timeout:/s/^ *shard: //p' "$ROOT/.github/workflows/checks.yml")"
[[ -n "$parts" ]] || { echo "FAIL: checks.yml has no part of memcheck"; exit 1; }
together() { local part; for part in $1; do list "$part"; done | sort; }
if ! diff <(echo "$whole") <(together "$parts"); then
  echo "FAIL: the parts of checks.yml are not the whole suite, once"
  exit 1
fi
# The comparison sees a part that is not there.
if diff <(echo "$whole") <(together "$(tail -n +2 <<<"$parts")") > /dev/null; then
  echo "FAIL: a part left out is not seen"
  exit 1
fi
if list 5/4 > /dev/null 2>&1; then echo "FAIL: 5/4 is taken for a part"; exit 1; fi
echo "native_parts_test: ok"
