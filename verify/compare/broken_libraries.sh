#!/usr/bin/env bash
# Copyright © 2026 & onwards, Alessandro Di Ronza <ales.drnz@gmail.com>.
# All rights reserved.
# Use of this source code is governed by BSD 3-Clause license that can be found in the LICENSE file.

# Breaks copies of a Linux libmpv on purpose, one for each thing the
# comparison looks at, and checks that it and the inventory say so: a check that cannot fail
# is worth nothing. Each copy has one name changed in place, so the library
# still loads. compare_release_test.sh does the same on made-up dumps.
#
# Usage: broken_libraries.sh <libmpv.so> <dir of the jobs> <its dump.tsv>

set -euo pipefail
LIB="$1" JOBS="$2" DUMP="$3"
HERE="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
TOOL="$HERE/compare_release.py"
WORK="$(mktemp -d)"
trap 'rm -rf "$WORK"' EXIT
cp -r "$JOBS" "$WORK/jobs"
grep -P '^filter vibrato\t' "$JOBS/jobs.tsv" > "$WORK/jobs/jobs.tsv"
failures=0

# The dump of the copy, over the one of the library for the jobs left out.
broken() { # <what> <name> <the name in the copy> <a line compare prints>
  python3 -B -I - "$LIB" "$WORK/broken.so" "$2" "$3" <<'P'
import sys
source, out, name, other = sys.argv[1:]
data = open(source, 'rb').read()
was, now = (b'\0' + x.encode() + b'\0' for x in (name, other))
if len(was) != len(now) or was not in data:
    sys.exit(f'{name}: not in the library, or another length')
open(out, 'wb').write(data.replace(was, now))
P
  python3 -B "$TOOL" dump "$WORK/broken.so" "$WORK/jobs" "$WORK/part.tsv" > /dev/null
  { cat "$WORK/part.tsv"; grep -vP '^(version|list |option |filter vibrato\t)' "$DUMP"; } > "$WORK/new.tsv"
  local got=0 known=0
  python3 -B "$TOOL" compare "$DUMP" "$WORK/new.tsv" > "$WORK/out" 2>&1 || got=$?
  python3 -B "$TOOL" check "$HERE/inventory/linux.txt" "$WORK/new.tsv" > "$WORK/known" 2>&1 || known=$?
  if [[ $got -ne 1 || $known -ne 1 ]] || ! grep -qF -- "$4" "$WORK/out"; then
    echo "FAIL: $1: compare ends with $got and check with $known, want 1 twice, and \"$4\":"
    head -20 "$WORK/out" "$WORK/known"
    failures=$((failures + 1))
  else
    echo "ok   $1"
  fi
}
broken 'a property gone' keep-open-parked keep-open-parkeX 'list property-list: without keep-open-parked'
broken 'another default' mpv-shot%n mpv-shoX%n 'option screenshot-template: was'
broken 'a filter that plays nothing' vibrato vibratX 'filter vibrato: plays nothing'

[[ $failures -eq 0 ]] && echo 'broken_libraries: ok'
exit $((failures > 0))
