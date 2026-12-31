#!/usr/bin/env bash
# Copyright © 2026 & onwards, Alessandro Di Ronza <ales.drnz@gmail.com>.
# All rights reserved.
# Use of this source code is governed by BSD 3-Clause license that can be found in the LICENSE file.

# Checks patches/ffmpeg/patch_ffmpeg_filter_bounds.py at runtime. It builds a
# minimal FFmpeg with AddressSanitizer, libavfilter with only the filters the
# patch touches, applies the patch first, and runs every case of
# filter_bounds_test.c in its own process: values the patch refuses, the
# leaks it closes, and valid values that must keep working. An ASan or
# LeakSanitizer report fails the case.
#
# --pristine skips the patches (filter_bounds and graph_filters), to see the
# cases fail on upstream FFmpeg.
# Without a tarball it downloads the pinned one and checks its SHA-256. The
# work dir is wiped first. Needs clang (CC and FFMPEG_TOOLCHAIN override it,
# e.g. gcc and gcc-asan), make and pkg-config. About two minutes at JOBS=4.
#
# --sweep <file> runs, instead of the cases, every line of <file>: a name, a
# filter and its options, separated by tabs (options may be empty). It
# builds every filter of the release (AUDIO_FILTERS) and runs each line in
# its own process, JOBS at a time: a line fails only on a sanitizer report
# or a filter missing from the build, or when it is still running after
# SWEEP_TIMEOUT seconds (default 60): a filter that slow stutters in a
# player, or hangs. The filters of SWEEP_ENDLESS (default apad, which pads
# forever by design) are listed apart instead. mpv_audio_kit writes the corners and
# presets of its typed effects in this form (tool/asan/af_corners.sh), and
# kit_af_corners.tsv beside this script is the copy the CI runs, written
# again when the kit's effects change. A line whose filter is `graph` gives a
# whole filter graph from [in] to [out]: graph_corners.tsv runs afir,
# headphone, asplit and amix that way, on impulse responses made with
# aevalsrc (amovie needs libavformat, which this build leaves out).
#
# Usage: bash verify/tests/filter_bounds_test.sh [--pristine] [--sweep <file>] <work dir> [ffmpeg tarball]

set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
USAGE="usage: filter_bounds_test.sh [--pristine] [--sweep <file>] <work dir> [ffmpeg tarball]"
PRISTINE=0
SWEEP=""
while [[ "${1:-}" == --* ]]; do
  case "$1" in
    --pristine) PRISTINE=1; shift ;;
    --sweep) SWEEP="$(cd "$(dirname "${2:?$USAGE}")" && pwd)/$(basename "$2")"; shift 2 ;;
    *) echo "$USAGE" >&2; exit 2 ;;
  esac
done
[[ -z "$SWEEP" || -f "$SWEEP" ]] || { echo "FAIL: no sweep file $SWEEP"; exit 1; }
WORK="${1:?$USAGE}"
TARBALL="${2:-}"
CC="${CC:-clang}"
JOBS="${JOBS:-4}"
# shellcheck source=/dev/null
source "$ROOT/scripts/shared/_versions.sh"

rm -rf "$WORK"
mkdir -p "$WORK/build"
WORK="$(cd "$WORK" && pwd)"
URL="https://ffmpeg.org/releases/ffmpeg-${FFMPEG_VERSION}.tar.gz"
SHA="$(awk -v u="$URL" '$2 == u { print $1 }' "$ROOT/scripts/shared/_sources.sha256")"
[[ -n "$SHA" ]] || { echo "FAIL: no pinned SHA-256 for $URL"; exit 1; }
if [[ -z "$TARBALL" ]]; then
  TARBALL="$WORK/ffmpeg-${FFMPEG_VERSION}.tar.gz"
  curl -fsSL --retry 3 -o "$TARBALL" "$URL"
fi
echo "$SHA  $TARBALL" | sha256sum -c --quiet
tar -xzf "$TARBALL" -C "$WORK"
SRC="$WORK/ffmpeg-${FFMPEG_VERSION}"

if (( PRISTINE )); then
  echo "pristine FFmpeg $FFMPEG_VERSION, patches not applied"
else
  python3 "$ROOT/patches/ffmpeg/patch_ffmpeg_filter_bounds.py" "$SRC"
  python3 "$ROOT/patches/ffmpeg/patch_ffmpeg_graph_filters.py" "$SRC"
fi

FILTERS="abuffer,abuffersink,aresample,adelay,adrc,aecho,aeval,aiir,anequalizer,anlmdn,apsyclip,arnndn,atrim,chorus,compand,crossfeed,dynaudnorm,equalizer,lowpass,mcompand,pan,vibrato"
if [[ -n "$SWEEP" ]]; then
  # shellcheck source=/dev/null
  source "$ROOT/scripts/shared/_audio_only.sh"
  # aevalsrc makes the impulse responses of the graph lines (graph_corners.tsv).
  FILTERS+=",$AUDIO_FILTERS,aevalsrc"
fi
(
  cd "$WORK/build"
  "$SRC/configure" --prefix="$WORK/prefix" --cc="$CC" --toolchain="${FFMPEG_TOOLCHAIN:-clang-asan}" \
    --disable-everything --disable-autodetect --disable-programs --disable-doc \
    --disable-avdevice --disable-avformat --disable-avcodec --disable-swscale \
    --disable-network --disable-x86asm --disable-stripping --optflags=-O1 \
    --enable-avfilter --enable-swresample --enable-filter="$FILTERS" \
    > "$WORK/configure.log" 2>&1 || { tail -20 "$WORK/configure.log"; exit 1; }
  make -j"$JOBS" install > "$WORK/make.log" 2>&1 || { tail -30 "$WORK/make.log"; exit 1; }
)

export PKG_CONFIG_PATH="$WORK/prefix/lib/pkgconfig"
# shellcheck disable=SC2046
"$CC" -fsanitize=address -g -O1 "$ROOT/verify/tests/filter_bounds_test.c" -o "$WORK/filter_bounds_test" \
  $(pkg-config --cflags --static --libs libavfilter)

if [[ -n "$SWEEP" ]]; then
  # One line of the sweep file, by number, in its own process.
  sweep_one() {
    local n="$1" name filter opts rc
    IFS=$'\t' read -r name filter opts < <(sed -n "${n}p" "$SWEEP")
    ASAN_OPTIONS=detect_leaks=1 timeout "${SWEEP_TIMEOUT:-60}" "$WORK/filter_bounds_test" \
      --args "$filter" "$opts" > "$WORK/sweep/$n.out" 2> "$WORK/sweep/$n.err"
    rc=$?
    printf '%s\t%s\t%s=%s\n' "$rc" "$name" "$filter" "$opts" > "$WORK/sweep/$n.rc"
  }
  export -f sweep_one
  export SWEEP WORK
  mkdir -p "$WORK/sweep"
  lines="$(grep -c . "$SWEEP")"
  seq 1 "$(wc -l < "$SWEEP")" | xargs -P "$JOBS" -I{} bash -c 'sweep_one {}'
  FAILS=0 SLOW=0
  for rcf in "$WORK"/sweep/*.rc; do
    IFS=$'\t' read -r rc name entry < "$rcf"
    n="$(basename "$rcf" .rc)"
    [[ -n "$name" ]] || continue
    if (( rc == 0 )); then continue; fi
    if (( rc == 124 )); then
      if [[ " ${SWEEP_ENDLESS:-apad} " == *" ${entry%%=*} "* ]]; then
        echo "endless $name: $entry still running after ${SWEEP_TIMEOUT:-60} s"
        SLOW=$((SLOW + 1))
      else
        echo "FAIL $name: $entry: still running after ${SWEEP_TIMEOUT:-60} s"
        FAILS=$((FAILS + 1))
      fi
      continue
    fi
    report="$(grep -m1 -E 'ERROR: (Address|Leak)Sanitizer' "$WORK/sweep/$n.err" || true)"
    frame="$(grep -m1 -E '#[0-9]+ .* in [a-z_0-9]+ .*libav' "$WORK/sweep/$n.err" | sed -E 's/.* in ([a-z_0-9]+) .*\/([^/]+:[0-9]+).*/\1 \2/' || true)"
    echo "FAIL $name: $entry: exit $rc ${report:+${report#*ERROR: } }${frame:+at $frame }$(cat "$WORK/sweep/$n.out")"
    FAILS=$((FAILS + 1))
  done
  echo "$lines line(s), $FAILS failed, $SLOW endless by design"
  (( FAILS == 0 )) || exit 1
  exit 0
fi

# A model for arnndn, of the sizes it takes and with small random weights.
python3 -I - "$WORK/arnndn.rnnn" <<'PY'
import random, sys
rnd = random.Random(1)
def row(n):
    return ' '.join(str(rnd.randint(-20, 20)) for _ in range(n)) + '\n'
def dense(i, n):
    return f'{i} {n} 0\n' + row(i * n) + row(n)
def gru(i, n):
    return f'{i} {n} 0\n' + row(i * n * 3) + row(n * n * 3) + row(n * 3)
with open(sys.argv[1], 'w') as f:
    f.write('rnnoise-nu model file version 1\n' + dense(42, 24) + gru(24, 24) +
            gru(90, 48) + gru(114, 96) + dense(96, 22) + dense(24, 1))
PY

FAILS=0
while read -r name; do
  set +e
  out="$(cd "$WORK" && ASAN_OPTIONS=detect_leaks=1 timeout 120 ./filter_bounds_test "$name" 2> "$WORK/$name.err")"
  rc=$?
  set -e
  if (( rc == 0 )); then
    echo "ok   $name: $out"
  else
    report="$(grep -m1 -E 'ERROR: (Address|Leak)Sanitizer' "$WORK/$name.err" || true)"
    frame="$(grep -m1 -E '#[0-9]+ .* in [a-z_0-9]+ .*libav' "$WORK/$name.err" | sed -E 's/.* in ([a-z_0-9]+) .*\/([^/]+:[0-9]+).*/\1 \2/' || true)"
    echo "FAIL $name: exit $rc ${report:+${report#*ERROR: } }${frame:+at $frame }${out}"
    FAILS=$((FAILS + 1))
  fi
done < <("$WORK/filter_bounds_test" --list)

if (( FAILS > 0 )); then
  echo "$FAILS case(s) failed"
  exit 1
fi
echo "all cases passed"
