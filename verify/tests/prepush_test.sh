#!/usr/bin/env bash
# Copyright © 2026 & onwards, Alessandro Di Ronza <ales.drnz@gmail.com>.
# All rights reserved.
# Use of this source code is governed by BSD 3-Clause license that can be found in the LICENSE file.

# Checks what scripts/prepush.sh stands on: patch_literals.py with
# rubberband_code, and select_tests.py on a made-up history.
#
# Usage: bash verify/tests/prepush_test.sh

set -uo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
TMP="$(mktemp -d)"
failures=0
expect() { # what, expected, found
  [[ "$2" == "$3" ]] && return
  echo "FAIL: $1: expected '$2', found '$3'"
  failures=$((failures + 1))
}
# shellcheck source=../../scripts/shared/_helpers.sh
source "$ROOT/scripts/shared/_helpers.sh"

# ── The names ──
named() {
  printf '%s\n' "$2" > "$TMP/$1"
  if python3 "$ROOT/scripts/patch_literals.py" "$TMP/$1" | sed 's/^[^:]*:[0-9]*: //' | rubberband_code; then echo yes; else echo no; fi
}
expect "a literal in the C of a patch" yes "$(named a.py 'NEW = """static const char *n[] = {"scaletempo", "rubberband"};"""')"
expect "a literal of a C file" yes "$(named a.c 'x("Rubber Band");')"
expect "a comment of the C code" no "$(named b.py 'NEW = """// as "rubberband" does
int x; /* "rubberband" */"""')"
expect "a comment of the script" no "$(named c.py '# "rubberband" stays
x = 1')"
expect "the build option of mpv" no "$(named d.c 'x("-Drubberband=disabled");')"
# A long list after the name: with pipefail an early exit of grep would hide it.
expect "a name before a long list" yes "$( { echo rubberband; seq 200000 | sed 's/$/ rubberband/'; } | { rubberband_code && echo yes || echo no; })"

# ── The tests of a change ──
export GIT_AUTHOR_NAME=ci GIT_AUTHOR_EMAIL=ci@example.com GIT_COMMITTER_NAME=ci GIT_COMMITTER_EMAIL=ci@example.com
cd "$TMP" && git init -q repo && cd repo || exit 1
mkdir -p verify/tests/native verify/tests/patches patches/mpv scripts/shared
cp "$ROOT/verify/tests/native/select_tests.py" verify/tests/native/
cat > verify/tests/native/run.sh <<'FAKE'
CASES=(
  "lib one_test - - a"
  "lib two_test - - a"
)
echo 'one_test a'; echo 'two_test a'; echo 'three_patch_test'
FAKE
touch verify/tests/native/{one_test.c,two_test.c,fixtures.sh,mpv_test.h} verify/tests/patches/three_patch_test.sh
commit() { git add -A && git commit -qm x; }
commit
change() { local f; for f in "$@"; do echo x >> "$f"; done; commit; }
change patches/mpv/a.py verify/tests/native/one_test.c
change patches/mpv/b.py
picks() { python3 verify/tests/native/select_tests.py HEAD~1..HEAD "$@" 2> /dev/null | tr '\n' ' '; }
expect "a patch no test goes with: the whole suite" "ALL " "$(picks)"
change patches/mpv/a.py
expect "a patch: the test of its history" "one_test " "$(picks)"
change verify/tests/native/two_test.c
expect "a test" "two_test " "$(picks)"
change README.md
expect "a document" "" "$(picks)"
sed -i 's/two_test - - a"/two_test - - a b"/' verify/tests/native/run.sh
expect "a case not committed yet" "two_test " "$(picks --dirty)"
commit
expect "a case of run.sh" "two_test " "$(picks)"
sed -i 's/^echo/echo -n; echo/' verify/tests/native/run.sh; commit
expect "run.sh itself: the whole suite" "ALL " "$(picks)"
change verify/tests/native/fixtures.sh
expect "a fixture that is added" "" "$(picks)"
sed -i d verify/tests/native/fixtures.sh; commit
expect "a fixture that goes: the whole suite" "ALL " "$(picks)"
change verify/tests/native/mpv_test.h
expect "what all the tests include: the whole suite" "ALL " "$(picks)"
rm -rf "$TMP"
if ((failures)); then echo "prepush_test: $failures failure(s)"; exit 1; fi
echo "prepush_test: ok"
