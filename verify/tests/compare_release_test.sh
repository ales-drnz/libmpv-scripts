#!/usr/bin/env bash
# Copyright © 2026 & onwards, Alessandro Di Ronza <ales.drnz@gmail.com>.
# All rights reserved.
# Use of this source code is governed by BSD 3-Clause license that can be found in the LICENSE file.

# Checks what verify/compare/compare_release.py calls a loss, on made-up
# dumps: no library and no network.
#
# Usage: bash verify/tests/compare_release_test.sh

set -uo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
TMP="$(mktemp -d)"
trap 'rm -rf "$TMP"' EXIT
failures=0

{
  printf 'version\tmpv v1+r31\nlist protocol-list\tfile,https,smb\nhttps\tend:0:0 9 aa\n'
  for i in $(seq 700); do printf 'option o%s\tInteger | 1 | 0 | 9 | \n' "$i"; done
  for i in $(seq 90); do printf 'filter f%s\tend:0:0 100 aa\n' "$i"; done
  printf 'filter f91\tend:0:0 100 aa\nfile a.mp3\tend:0:0 100 aa\nfile bad.mp3\tend:4:-17 0 aa\n'
} > "$TMP/old"
sed 's/+r31/+r32/' "$TMP/old" > "$TMP/same"
printf 'r32 option o1 # meant\nr31 option o2 # another release\n' > "$TMP/expected"

check() { # <what> <0 or 1> <a line it prints> <sed of the new dump>
  local got=0
  sed "$4" "$TMP/same" > "$TMP/new"
  python3 -B "$ROOT/verify/compare/compare_release.py" compare "$TMP/old" "$TMP/new" "$TMP/expected" > "$TMP/out" 2>&1 || got=$?
  if [[ $got -ne $2 ]] || ! grep -qF -- "$3" "$TMP/out"; then
    echo "FAIL: $1: want exit $2 and \"$3\", got exit $got:"; cat "$TMP/out"
    failures=$((failures + 1))
  fi
}
check 'the same' 0 'OK: nothing is gone' ''
check 'a protocol gone' 1 'list protocol-list: without smb' 's/,smb$//'
check 'a protocol more' 0 'list protocol-list: ftp' 's/,smb$/,smb,ftp/'
check 'an option gone' 1 'option o9: gone' '/^option o9\t/d'
check 'another default' 1 'option o9: was Integer | 1' '/^option o9\t/s/| 1/| 2/'
check 'a change that is meant' 0 'Meant' '/^option o1\t/d'
check 'a change meant for another release' 1 'option o2: gone' '/^option o2\t/d'
check 'other samples from a filter' 1 'filter f3: was' '/^filter f3\t/s/aa/bb/'
check 'other samples from a file' 1 'file a.mp3: was' '/^file a/s/aa/bb/'
check 'fewer samples from a filter' 1 'filter f3: was' '/^filter f3\t/s/100/90/'
check 'a filter gone' 1 'filter f3: gone' '/^filter f3\t/d'
check 'no HTTPS' 1 'https: plays nothing' '/^https/s/9/0/'
check 'an empty dump' 1 'too short' '20,$d'
# No network on that machine: said, and no loss.
sed -i '/^https/s/end:0:0 9/end:4:-13 0/' "$TMP/old"
check 'HTTPS after a release without a network' 0 'HTTPS not compared' ''
sed -i '/^https/s/end:0:0 9/end:4:-13 0/' "$TMP/same"
check 'no network for either release' 0 'HTTPS not compared' ''
# Silent in both: equal, and still nothing was tried.
sed -i '/^filter f3\t/s/100/0/' "$TMP/old" "$TMP/same"
check 'a filter silent in both' 1 'filter f3: plays nothing' ''

# The inventory, both ways.
tool="$ROOT/verify/compare/compare_release.py"
awk 'BEGIN { for (i = 1; i <= 400; i++) printf "%sp%d", (i > 1 ? "," : "list property-list\t"), i; print "" }' >> "$TMP/same"
python3 -B "$tool" inventory "$TMP/same" "$TMP/inventory"
known() { # <what> <0 or 1> <a line it prints> <sed of the new dump>
  local got=0
  sed "$4" "$TMP/same" > "$TMP/new"
  python3 -B "$tool" check "$TMP/inventory" "$TMP/new" > "$TMP/out" 2>&1 || got=$?
  if [[ $got -ne $2 ]] || ! grep -qF -- "$3" "$TMP/out"; then
    echo "FAIL: inventory, $1: want exit $2 and \"$3\", got exit $got:"; cat "$TMP/out"
    failures=$((failures + 1))
  fi
}
known 'the same' 0 'OK: the ' ''
known 'other samples' 0 'OK: the ' '/^filter/s/aa/bb/'
known 'a property gone' 1 '  list property-list: p7' '/^list prop/s/,p7,/,/'
known 'a protocol more' 1 '  list protocol-list: ftp' 's/,smb$/,smb,ftp/'
known 'another default' 1 '  option o9: Integer | 2' '/^option o9\t/s/| 1/| 2/'

[[ $failures -eq 0 ]] && echo "compare_release_test: ok"
exit $((failures > 0))
