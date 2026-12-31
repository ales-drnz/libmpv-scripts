#!/usr/bin/env bash
# Copyright © 2026 & onwards, Alessandro Di Ronza <ales.drnz@gmail.com>.
# All rights reserved.
# Use of this source code is governed by BSD 3-Clause license that can be found in the LICENSE file.
#
# The coverage of the lines the patches add, after a run with COVERAGE=1:
# of verify/tests/native/run.sh for mpv, of verify/tests/network_test.sh
# for FFmpeg (--ffmpeg). The lines of the patched tree that are not in the
# pristine one (diff), against the counts gcov reads from the build dir.
# Prints, for each file the patches change, the added lines that hold code
# and how many of them ran, then each one that never ran with its text.
# FILES="player/loadfile.c ..." limits it to those files; MARKERS="NAME ..."
# to the files that hold one of those patch markers (MAK_<NAME>_PATCH).
#
# Usage: bash verify/tests/coverage.sh [--ffmpeg] <work dir of the run>
set -euo pipefail
FFMPEG=0
if [[ "${1:-}" == --ffmpeg ]]; then FFMPEG=1; shift; fi
WORK="$(cd "${1:?usage: coverage.sh [--ffmpeg] <work dir>}" && pwd)"
if (( FFMPEG )); then
  SRC="$(cd "$WORK"/src/ffmpeg-*/ && pwd)" BLD="$WORK/build/ffmpeg" PRISTINE="$WORK/pristine"
  probe="$BLD/libavformat/*.gcda"
else
  SRC="$WORK/src" BLD="$WORK/build" PRISTINE="$WORK/mpv"
  # The objects of libmpv, under its versioned name (libmpv.so.2.6.0.p).
  OBJ="$(echo "$BLD"/libmpv.so*.p)"
  probe="$OBJ/*.gcda"
fi
[[ -d "$SRC" && -d "$BLD" && -d "$PRISTINE" ]] || { echo "no patched tree, build or pristine tree in $WORK" >&2; exit 1; }
compgen -G "$probe" > /dev/null || { echo "no .gcda in $BLD: run with COVERAGE=1" >&2; exit 1; }

# pristine <file>: its pristine copy. gcda <file>: its counts.
pristine() {
  local p
  if (( FFMPEG )); then p="$PRISTINE/${1##*/}"; else p="$PRISTINE/$1"; fi
  if [[ -f "$p" ]]; then echo "$p"; else echo /dev/null; fi
}
gcda() { if (( FFMPEG )); then echo "$BLD/${1%.c}.gcda"; else echo "$OBJ/${1//\//_}.gcda"; fi; }

files=()
if [[ -n "${FILES:-}" ]]; then
  read -ra files <<< "$FILES"
else
  while read -r f; do
    f="${f#"$SRC/"}"
    [[ "$f" == *.c ]] || continue
    if [[ -n "${MARKERS:-}" ]]; then
      hit=0
      for m in $MARKERS; do grep -q "MAK_${m}_PATCH" "$SRC/$f" && hit=1; done
      (( hit )) || continue
    fi
    files+=("$f")
  done < <(
    if (( FFMPEG )); then
      for p in "$PRISTINE"/*.c; do
        for d in libavformat libavutil libavfilter; do
          [[ -f "$SRC/$d/${p##*/}" ]] && ! cmp -s "$p" "$SRC/$d/${p##*/}" && echo "$SRC/$d/${p##*/}"
        done
      done
    else
      # Changed files, and the ones a patch adds whole.
      LC_ALL=C diff -rq "$PRISTINE" "$SRC" 2> /dev/null |
        sed -n -e 's/^Files .* and \(.*\) differ$/\1/p' -e "s|^Only in \($SRC[^:]*\): \(.*\)$|\1/\2|p"
    fi | sort)
fi

tmp="$(mktemp -d)"
trap 'rm -rf "$tmp"' EXIT
total_lines=0 total_run=0
for f in "${files[@]}"; do
  counts="$(gcda "$f")"
  [[ -f "$counts" ]] || { echo "$f: never ran (no $counts)"; continue; }
  # The lines the patches add, numbered in the patched file.
  LC_ALL=C diff --unchanged-line-format= --old-line-format= --new-line-format='%dn%c'"'"'\012'"'" \
    "$(pristine "$f")" "$SRC/$f" > "$tmp/added" || true
  (cd "$tmp" && gcov --json-format --stdout -o "$counts" "$SRC/$f" 2> /dev/null) > "$tmp/gcov.json"
  python3 - "$f" "$tmp/added" "$tmp/gcov.json" "$SRC/$f" "$tmp/sum" <<'EOF'
import json, sys
name, added_path, gcov_path, src_path, sum_path = sys.argv[1:]
added = {int(l) for l in open(added_path) if l.strip()}
counts = {}
for doc in open(gcov_path):
    doc = doc.strip()
    if not doc:
        continue
    for f in json.loads(doc).get("files", []):
        if not f["file"].endswith(name):
            continue
        for line in f["lines"]:
            n = line["line_number"]
            counts[n] = max(counts.get(n, 0), line["count"])
code = sorted(n for n in added if n in counts)
missed = [n for n in code if counts[n] == 0]
text = open(src_path, encoding="utf-8", errors="replace").read().split("\n")
print(f"{name}: {len(code) - len(missed)} of {len(code)} added lines ran")
for n in missed:
    print(f"  {n}: {text[n - 1].strip()}")
open(sum_path, "w").write(f"{len(code)} {len(code) - len(missed)}\n")
EOF
  read -r l r < "$tmp/sum"
  total_lines=$((total_lines + l)) total_run=$((total_run + r))
done
echo "total: $total_run of $total_lines added lines ran"
