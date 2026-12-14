#!/usr/bin/env bash
# Copyright © 2026 & onwards, Alessandro Di Ronza <ales.drnz@gmail.com>.
# All rights reserved.
# Use of this source code is governed by BSD 3-Clause license that can be found in the LICENSE file.
# timer_resolution_test.c on a DLL that does not import NtSetTimerResolution
# (fixtures/noimport_dll.c) must fail: its count of nothing proves nothing.
#
# Usage: bash verify/tests/native/win/noimport_check.sh <work dir>
set -uo pipefail
HERE="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
WORK="${1:?usage: noimport_check.sh <work dir>}"
mkdir -p "$WORK"
WORK="$(cd "$WORK" && pwd)"
CC="${MINGW_CC:-x86_64-w64-mingw32-gcc}"
"$CC" -shared -o "$WORK/noimport.dll" "$HERE/fixtures/noimport_dll.c" || exit 2
out="$(bash "$HERE/run_wine.sh" "$WORK/noimport.dll" "$WORK/run" timer_resolution_test)"
r=$?
echo "$out"
if (( r != 0 )) && grep -q 'does not import NtSetTimerResolution' "$WORK/run/timer_resolution_test/run.log"; then
  echo "ok   a DLL without the import fails timer_resolution_test"
  exit 0
fi
echo "FAIL a DLL without the import passes timer_resolution_test"
exit 1
