#!/usr/bin/env bash
# Copyright © 2026 & onwards, Alessandro Di Ronza <ales.drnz@gmail.com>.
# All rights reserved.
# Use of this source code is governed by BSD 3-Clause license that can be found in the LICENSE file.

# Checks verify/compare/android_container.sh with a fake docker.
#
# Usage: bash verify/tests/android_container_test.sh

set -uo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
TMP="$(mktemp -d)"
trap 'rm -rf "$TMP"' EXIT
mkdir "$TMP/bin"
cat > "$TMP/bin/docker" <<'FAKE'
#!/usr/bin/env bash
# ENDS: how many starts end; ANDROID, BOOTED: the properties; DIES: the side
# whose dump fails.
echo "$*" >> "$FAKE/calls"
starts="$(grep -c '^run ' "$FAKE/calls")"
case "$1 $*" in
  *State.Running*) if ((starts > ${ENDS:-0})); then echo true; else echo false; fi ;;
  *State.ExitCode*) echo "exit 129 " ;;
  *build.version.release) echo "${ANDROID:-13}" ;;
  *sys.boot_completed) echo "${BOOTED-1}" ;;
  *dump_android*) [[ "$*" != *"./${DIES:-none}.so"* ]] ;;
  "cp cp droid:"*) echo dump > "$3" ;;
esac
FAKE
printf '#!/usr/bin/env bash\ncase "$1" in dmesg) echo "init: Exec format error" ;; esac\n' > "$TMP/bin/sudo"
printf '#!/usr/bin/env bash\n' > "$TMP/bin/sleep"
chmod +x "$TMP/bin/"*
printf 'CPU part\t: 0xd84\n' > "$TMP/cpuinfo"
failures=0
check() { # <what> <exit> <a line it prints> <dumps written>, the fake's variables before
  local got=0 dumps
  FAKE="$(mktemp -d -p "$TMP")"
  export FAKE
  mkdir "$FAKE/jobs"
  : > "$FAKE/calls"
  PATH="$TMP/bin:$PATH" MAK_CPUINFO="$TMP/cpuinfo" \
    bash "$ROOT/verify/compare/android_container.sh" image "$FAKE/jobs" > "$FAKE/out" 2>&1 || got=$?
  dumps="$(find "$FAKE/jobs" -name '*.tsv' | wc -l)"
  if [[ $got -ne $2 || $dumps -ne $4 ]] || ! grep -qF -- "$3" "$FAKE/out"; then
    echo "FAIL: $1: want exit $2, \"$3\" and $4 dumps, got exit $got and $dumps:"; cat "$FAKE/out"
    failures=$((failures + 1))
  fi
}
check "Android that starts" 0 "CPU part 0xd84" 2
grep -q ' -v ' "$FAKE/calls" && { echo "FAIL: our files are there before the start"; failures=$((failures + 1)); }
ENDS=2 check "two starts that end" 0 "start 2 of Android ended: exit 129" 2
ENDS=3 check "three starts that end" 1 "Android did not stay up in three starts" 0
grep -q 'Exec format error' "$FAKE/out" || { echo "FAIL: the reason of the kernel log is not shown"; failures=$((failures + 1)); }
BOOTED='' check "Android 13 that does not complete its boot" 1 "did not complete its boot" 0
ANDROID=16 BOOTED='' check "Android 16 never does" 0 "boot completed: no" 2
DIES=new check "a library that does not load" 1 "boot completed: 1" 1
if ((failures)); then echo "android_container_test: $failures failure(s)"; exit 1; fi
echo "android_container_test: ok"
