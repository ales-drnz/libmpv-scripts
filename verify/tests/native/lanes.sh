# Copyright © 2026 & onwards, Alessandro Di Ronza <ales.drnz@gmail.com>.
# All rights reserved.
# Use of this source code is governed by BSD 3-Clause license that can be found in the LICENSE file.
# shellcheck shell=bash

# How run.sh runs its modes, several at a time: sourced by it, by
# network_test.sh for served_port, and by lanes_test.sh, which has tests of
# its own to run. Most of what a mode does is wait for playback, so three of
# them share a runner well.
#
# Reads HERE, RUNS, BIN, FX, TIME, VG, MEMCHECK and LANES of the caller.

# A test that times something runs alone, after the others: one with a pace
# or a bound of the time rule in mpv_test.h, or with a limit under a second on
# what it measured. This is the one place that says so.
TIMED='mt_real_time\(|mt_bound\(|\b(took|waits\[[^]]*\]) < 0\.'
timed() { [[ -f "$HERE/$1.c" ]] && grep -qE "$TIMED" "$HERE/$1.c"; }

# served_port <file> <pid>: the port that a server started on port 0 wrote in
# that file, once it listens. 1 when it ended, or said nothing in 20 s.
served_port() {
  local i port
  for i in $(seq 200); do
    if read -r port < "$1" && [[ -n "$port" ]]; then echo "$port"; return 0; fi
    kill -0 "$2" 2> /dev/null || return 1
    sleep 0.1
  done 2> /dev/null
  return 1
}

PASSED=0 SKIPPED=0
FAILED=()
# report <label> <exit code> <log> [seconds]
report() {
  local res
  res="$(grep -m1 -E '^RESULT' "$3" 2> /dev/null || echo 'no RESULT')${4:+ ($4 s)}"
  if (( $2 == 0 )); then
    echo "ok   $1: $res"
    PASSED=$((PASSED + 1))
    return
  fi
  (( $2 == 124 )) && res="timed out, $res"
  echo "FAIL $1: exit $2, $res"
  grep -E '^FAIL|ERROR: (Address|Leak)Sanitizer|WARNING: ThreadSanitizer|^SUMMARY|Assertion|runtime error|^==[0-9]+== [A-Z]' "$3" 2> /dev/null | head -8 | sed 's/^/     /'
  FAILED+=("$1")
}
skip() { echo "skip $1"; SKIPPED=$((SKIPPED + 1)); }

# run_mode <test> <mode> <fixtures> <HTTP rate[:cut]>: the exit code of the
# mode. All it writes is under $RUNS/<test>-<mode>, its log beside it.
run_mode() {
  local t="$1" m="$2" fx="$3" http="$4" tmp="$RUNS/$1-$2" srv="" port="" r
  rm -rf "$tmp"; mkdir -p "$tmp"
  if [[ "$http" != "-" ]]; then
    local rate="${http%%:*}" cut="" opts=""
    # These modes need a download that is still going on: under valgrind the
    # player is slower, and so is the server, or it would be over first.
    if [[ "$MEMCHECK" == 1 && ( "$t" == track_cache_test || "$t $m" == "network_hold_test joined" ) ]]; then
      rate=$((rate / 10))
    fi
    [[ "$http" == *:* ]] && cut="${http#*:}"
    if [[ "$cut" == *:* ]]; then opts="${cut#*:}"; cut="${cut%%:*}"; fi
    # shellcheck disable=SC2086
    python3 -B "$HERE/slow_http.py" "$FX/$fx" 0 "$rate" $cut ${opts//,/ } > "$tmp.port" 2> "$tmp.http.log" &
    srv=$!
    if ! port="$(served_port "$tmp.port" "$srv")"; then
      { echo "FAIL slow_http.py did not start"; tail -3 "$tmp.http.log"; } > "$tmp.log"
      kill "$srv" 2> /dev/null; wait "$srv" 2> /dev/null
      return 1
    fi
  fi
  if [[ "$fx" == "-" ]]; then
    timeout "$TIME" "${VG[@]}" "$BIN/$t" "$m" > "$tmp.log" 2>&1; r=$?
  else
    env ${port:+HTTP_PORT=$port} timeout "$TIME" "${VG[@]}" "$BIN/$t" "$m" "$FX/$fx" "$tmp" > "$tmp.log" 2>&1; r=$?
  fi
  if [[ -n "$srv" ]]; then kill "$srv" 2> /dev/null; wait "$srv" 2> /dev/null; fi
  return "$r"
}
tell_mode() { # <test mode ...> <exit code> <seconds>
  local t m
  read -r t m _ <<< "$1"
  report "$t $m" "$2" "$RUNS/$t-$m.log" "$3"
}

# in_lanes <n> <work> <tell> <entry>...: calls work with the words of each
# entry, n at a time, taken in order, and then tell with the entry, the exit
# code and the seconds: in this shell, in the order of the entries, so what
# is printed does not depend on n. An entry whose lane died is a failure.
in_lanes() {
  local n="$1" work="$2" tell="$3" dir i r secs pids=()
  shift 3
  (( $# )) || return 0
  local entries=("$@")
  dir="$(mktemp -d)" || return 1
  for (( i = 0; i < n && i < $#; i++ )); do
    lane "$dir" "$work" "$@" & pids+=("$!")
  done
  for i in "${!entries[@]}"; do
    until [[ -f "$dir/$i.end" ]]; do
      kill -0 "${pids[@]}" 2> /dev/null || break
      sleep 0.1
    done
    r=125 secs='?'
    if [[ -f "$dir/$i.end" ]]; then read -r r secs < "$dir/$i.end"; fi
    [[ -s "$dir/$i.out" ]] && cat "$dir/$i.out"
    "$tell" "${entries[i]}" "$r" "$secs"
  done
  wait "${pids[@]}" 2> /dev/null
  rm -rf "$dir"
}
lane() { # <dir> <work> <entry>...: the entries that no other lane took
  local dir="$1" work="$2" i=-1 entry words from ms r
  shift 2
  for entry in "$@"; do
    i=$((i + 1))
    mkdir "$dir/$i.taken" 2> /dev/null || continue
    from="${EPOCHREALTIME/[.,]/}"
    # In an array: an entry has patterns that the shell would expand. In a
    # subshell: an exit in one would end the lane.
    read -r -a words <<< "$entry"
    ( "$work" "${words[@]}" ) > "$dir/$i.out" 2>&1; r=$?
    ms=$(( (${EPOCHREALTIME/[.,]/} - from) / 1000 ))
    printf '%d %d.%d\n' "$r" $((ms / 1000)) $((ms % 1000 / 100)) > "$dir/$i.part"
    mv "$dir/$i.part" "$dir/$i.end"
  done
}

# run_modes <"test mode fixtures http">...: LANES at a time, then the timed
# ones alone.
run_modes() {
  local e together=() alone=()
  for e in "$@"; do
    if (( LANES > 1 )) && timed "${e%% *}"; then alone+=("$e"); else together+=("$e"); fi
  done
  (( ${#together[@]} )) && in_lanes "$LANES" run_mode tell_mode "${together[@]}"
  if (( ${#alone[@]} )); then
    echo "The ${#alone[@]} modes of the tests that time something, one at a time:"
    in_lanes 1 run_mode tell_mode "${alone[@]}"
  fi
}
