#!/usr/bin/env bash
# Copyright © 2026 & onwards, Alessandro Di Ronza <ales.drnz@gmail.com>.
# All rights reserved.
# Use of this source code is governed by BSD 3-Clause license that can be found in the LICENSE file.

# Checks how run.sh runs its modes in lanes (native/lanes.sh), on small tests
# made up here and the real slow_http.py: the same modes and results as in
# one lane, each log whole and its own, a red that names itself, and the tests
# that time something alone.
#
# Usage: bash verify/tests/lanes_test.sh

set -uo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
T="$(mktemp -d)"
trap 'rm -rf "$T"' EXIT
failures=0
fail() { echo "FAIL: $1"; [[ -z "${2:-}" ]] || sed 's/^/     /' "$2"; failures=$((failures + 1)); }
same() { diff <(echo "$2") <(echo "$3") > "$T/diff" || fail "$1" "$T/diff"; }

# The tests: quick_test does what its mode says, clock_test has a bound.
mkdir -p "$T/here" "$T/bin" "$T/fx/files"
ln -s "$ROOT/verify/tests/native/slow_http.py" "$T/here/"
echo 'mt_check(ok, "no time in here");' > "$T/here/quick_test.c"
echo 'double most = mt_bound(1.0, 4.0);' > "$T/here/clock_test.c"
echo served > "$T/fx/files/a.txt"
export MARKS="$T/marks"
cat > "$T/bin/quick_test" <<'PY'
#!/usr/bin/env python3
import os, sys, time, urllib.request
me = f'{os.path.basename(sys.argv[0])} {sys.argv[1]}'
def mark(what):
    with open(os.environ['MARKS'], 'a') as f:
        f.write(f'{what} {me}\n')
mark('start')
for n in range(40):
    print(f'{me} line {n}', flush=True)
    time.sleep(0.005)
code = 0
if 'http' in me:
    body = urllib.request.urlopen(f"http://127.0.0.1:{os.environ['HTTP_PORT']}/a.txt").read()
    print(f"port {os.environ['HTTP_PORT']} {body.decode().strip()}")
if 'slow' in me:
    time.sleep(0.5)
if 'red' in me:
    print(f'FAIL {me} went wrong')
    code = 3
if 'hang' in me:
    mark('stop')
    time.sleep(30)
print('RESULT ' + ('FAIL' if code else 'PASS'))
mark('stop')
sys.exit(code)
PY
cp "$T/bin/quick_test" "$T/bin/clock_test"
chmod +x "$T/bin/"*

modes=("quick_test slow files -" "clock_test one files -" "quick_test a - -")
for n in 1 2 3 4 5 6; do modes+=("quick_test http$n files 100000:0:denytimes=1,deny=404:seg[13].*"); done
modes+=("quick_test red files -" "clock_test two files -" "quick_test hang - -" "quick_test last - -"
  "quick_test noserver files none")

run() { # <lanes>: what run.sh does with its modes, in a shell of its own
  : > "$MARKS"
  mkdir -p "$T/runs$1"
  HERE="$T/here" RUNS="$T/runs$1" BIN="$T/bin" FX="$T/fx" TIME=4 MEMCHECK=0 LANES="$1" \
    bash -uo pipefail -c 'VG=(); source "$1"; shift; run_modes "$@"
      echo "$PASSED passed, ${#FAILED[@]} failed"; printf "failed: %s\n" "${FAILED[@]}"' \
    - "$ROOT/verify/tests/native/lanes.sh" "${modes[@]}" > "$T/out$1" 2>&1
  cp "$MARKS" "$T/marks$1"
}
# How many ran at once at most, and what ran beside a test that times.
at_once() { awk '$1 == "start" { if (++n > most) most = n } $1 == "stop" { n-- } END { print most }' "$1"; }
beside() { awk '$1 == "start" { if (n && ($2 == "clock_test" || clock)) print; n++; clock += $2 == "clock_test" }
  $1 == "stop" { n--; clock -= $2 == "clock_test" }' "$1"; }
said() { grep -E '^(ok|FAIL|failed|[0-9]+ passed)' "$1" | sed -E 's/ \([0-9.]+ s\)//'; }

run 1; run 3
expected="$(for m in "${modes[@]}"; do cut -d' ' -f1,2 <<< "$m"; done | sort)"
for n in 1 3; do
  same "every mode once, $n at a time" "$expected" \
    "$(grep -E '^(ok|FAIL) ' "$T/out$n" | sed -E 's/^(ok|FAIL) +([^:]*):.*/\2/' | sort)"
done
same "three lanes say what one says" "$(said "$T/out1" | sort)" "$(said "$T/out3" | sort)"
same "in the order of the list, the timed ones last" \
  "$(said "$T/out1" | grep -E '^(ok|FAIL)' | grep -v clock_test; said "$T/out1" | grep '^ok.*clock_test')" \
  "$(said "$T/out3" | grep -E '^(ok|FAIL)')"
[[ "$(at_once "$T/marks1")" == 1 ]] || fail "one lane runs more than one at a time"
[[ "$(at_once "$T/marks3")" == 3 ]] || fail "three lanes run $(at_once "$T/marks3") at a time"
[[ -z "$(beside "$T/marks3")" ]] || fail "a test that times something does not run alone" "$T/marks3"
grep -q '^11 passed, 3 failed$' "$T/out3" || fail "the count" "$T/out3"
same "a red names itself, with its own lines" \
  "$(printf '%s\n' 'FAIL quick_test red: exit 3, RESULT FAIL' '     FAIL quick_test red went wrong')" \
  "$(grep -A1 '^FAIL quick_test red' "$T/out3" | sed -E 's/ \([0-9.]+ s\)//')"
grep -q '^FAIL quick_test hang: exit 124, timed out' "$T/out3" || fail "a mode that hangs" "$T/out3"
grep -q '^     FAIL slow_http.py did not start' "$T/out3" || fail "a server that does not start" "$T/out3"
while read -r t m _; do
  [[ "$m" == noserver ]] && continue
  same "the log of $t $m is whole, and its own" "$(for n in {0..39}; do echo "$t $m line $n"; done)" \
    "$(grep ' line ' "$T/runs3/$t-$m.log")"
done < <(printf '%s\n' "${modes[@]}")
for n in 1 2 3 4 5 6; do
  same "http$n reads from its own server, once" "port $(cat "$T/runs3/quick_test-http$n.port") served 1" \
    "$(grep '^port' "$T/runs3/quick_test-http$n.log") $(grep -c GET "$T/runs3/quick_test-http$n.http.log")"
done

# An entry whose lane dies is told as a failure, and the others go on.
bash -uo pipefail -c 'source "$1"
  work() { local me="$BASHPID"; [[ "$1" != dies ]] || kill -9 "$(ps -o ppid= -p "$me" | tr -d " ")"; exit "$2"; }
  tell() { echo "$1: $2"; }
  in_lanes 2 work tell "a 0" "dies 0" "b 7" "c* 0"; in_lanes 2 work tell; echo end' \
  - "$ROOT/verify/tests/native/lanes.sh" > "$T/died" 2>&1
same "a lane that dies" "$(printf '%s\n' 'a 0: 0' 'dies 0: 125' 'b 7: 7' 'c* 0: 0' end)" "$(grep -v Killed "$T/died")"

# The rule on the tests there are.
timed="$(HERE="$ROOT/verify/tests/native"; source "$HERE/lanes.sh"
  for f in "$HERE"/*_test.c; do t="$(basename "$f" .c)"; ! timed "$t" || echo "$t"; done)"
for t in position_test gapless_tail_test end_wakeup_test prefetch_state_test; do
  grep -qx "$t" <<< "$timed" || fail "$t times something, and is not alone"
done
for t in track_cache_test gapless_range_test; do
  ! grep -qx "$t" <<< "$timed" || fail "$t is alone, and times nothing"
done

native() { env "$1" bash "$ROOT/verify/tests/native/run.sh" --list; }
same "the list does not depend on the lanes" "$(native LANES=1)" "$(native LANES=3)"
! native LANES=0 > /dev/null 2>&1 || fail "LANES=0 is taken"

if ((failures)); then echo "lanes_test: $failures failure(s)"; exit 1; fi
echo "lanes_test: ok"
