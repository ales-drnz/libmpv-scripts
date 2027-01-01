#!/usr/bin/env bash
# Copyright © 2026 & onwards, Alessandro Di Ronza <ales.drnz@gmail.com>.
# All rights reserved.
# Use of this source code is governed by BSD 3-Clause license that can be found in the LICENSE file.

# Checks the FFmpeg side of read_error on pristine FFmpeg:
# patch_ffmpeg_http_read_errors.py and patch_ffmpeg_segment_skips.py apply, on
# their own and after patch_ffmpeg_dash_keepalive.py as the build runs them,
# and a second run changes nothing; and the option the HLS and DASH
# demuxers export is the one patch_read_error.py reads, in both demuxers.
# network_test.sh checks what the patched FFmpeg does.
#
# Usage: bash verify/tests/patches/read_error_patch_test.sh <pristine ffmpeg source dir> <work dir>

set -uo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../../.." && pwd)"
REF="${1:?usage: read_error_patch_test.sh <pristine ffmpeg source dir> <work dir>}"
T="${2:?usage: read_error_patch_test.sh <pristine ffmpeg source dir> <work dir>}"
P="$ROOT/patches/ffmpeg"
FILES="http.c hls.c dashdec.c mp3dec.c"
rm -rf "$T"; mkdir -p "$T"
export PYTHONDONTWRITEBYTECODE=1
fails=0
check() { if [[ "$1" == 0 ]]; then echo "ok   $2"; else echo "FAIL $2"; fails=$((fails + 1)); fi; }
tree() { mkdir -p "$T/$1/libavformat"; for f in $FILES; do cp "$REF/libavformat/$f" "$T/$1/libavformat/"; done; }
apply() { python3 "$P/patch_ffmpeg_http_read_errors.py" "$1" && python3 "$P/patch_ffmpeg_segment_skips.py" "$1"; }

for side in alone keepalive; do
  tree "$side"
  if [[ "$side" == keepalive ]]; then
    python3 "$P/patch_ffmpeg_dash_keepalive.py" "$T/$side" > "$T/$side.keepalive.log" 2>&1
    check $? "$side: patch_ffmpeg_dash_keepalive.py applies first"
  fi
  apply "$T/$side" > "$T/$side.log" 2>&1; check $? "$side: the patches apply"
  for f in $FILES; do
    case "$f" in http.c) m=MAK_HTTP_READ_ERRORS_V12 ;; *) m=MAK_SEGMENT_SKIPS_V5 ;; esac
    grep -q "$m" "$T/$side/libavformat/$f"; check $? "$side: $f carries $m"
  done
  cp -a "$T/$side" "$T/$side.before"
  apply "$T/$side" > "$T/$side.2.log" 2>&1; check $? "$side: a second run applies"
  diff -r "$T/$side.before" "$T/$side" > /dev/null; check $? "$side: a second run changes nothing"
done

# The exported option and the name mpv reads.
python3 - "$T/alone/libavformat" "$ROOT/patches/mpv/shared/patch_read_error.py" <<'PY'
import re, sys
d, mpv = sys.argv[1], open(sys.argv[2]).read()
read = set(re.findall(r'av_opt_get_int\([^"]*"(\w+)"', mpv))
assert read == {'skipped_segments', 'gap_segments', 'mak_retry_after'}, f'patch_read_error.py reads {read}'
t = open(f'{d}/http.c').read()
assert re.search(r'\{ "mak_retry_after", "[^"]*", OFFSET\(retry_after\), AV_OPT_TYPE_UINT,'
                 r'[^}]*\}[^}]*AV_OPT_FLAG_EXPORT \| AV_OPT_FLAG_READONLY \}', t), \
    'http.c: no exported read-only option mak_retry_after on retry_after'
for f, name in (('hls.c', 'skipped_segments'), ('hls.c', 'gap_segments'), ('dashdec.c', 'skipped_segments')):
    t = open(f'{d}/{f}').read()
    m = re.search(r'\{"(\w+)", "[^"]*",\s*OFFSET\(' + name + r'\), AV_OPT_TYPE_INT64,'
                  r'[^}]*\}[^}]*AV_OPT_FLAG_EXPORT \| AV_OPT_FLAG_READONLY\}', t)
    assert m, f'{f}: no exported read-only option on {name}'
    assert m.group(1) in read, f'{f} exports {m.group(1)}, mpv reads {read}'
PY
check $? "hls.c, dashdec.c and http.c export the read-only options patch_read_error.py reads"

# verify_binaries.sh finds each patched file in the binaries: one of its
# FFmpeg markers is in the patched file and not in the pristine one.
# The change of mp3dec.c has no string of its own, and comes with that of hls.c.
python3 - "$ROOT/scripts/verify/common.sh" "$REF/libavformat" "$T/alone/libavformat" http.c hls.c dashdec.c <<'PY'
import re, sys
script, ref, patched, *files = sys.argv[1:]
table = re.search(r'^FFMPEG_PATCH_MARKERS=\((.*?)^\)', open(script).read(), re.S | re.M).group(1)
markers = [m.split('|')[0] for m in re.findall(r'"([^"]*)"', table)]
for f in files:
    new, old = open(f'{patched}/{f}').read(), open(f'{ref}/{f}').read()
    assert any(m in new and m not in old for m in markers), f'{f}: no marker of verify_binaries.sh'
PY
check $? "verify_binaries.sh has a marker for each patched file (http.c, hls.c, dashdec.c)"

# A segment that failed with a code patch_open_error.py classes as the
# content of a network file (mak_open_cause 2) is skipped, or refused (asked for
# a few times, then gone), not held for the network: the kit would wait for ever
# on a file that opening alone would have moved past. The two functions, compiled
# together, over the codes the open classes. -O1: at -O0 GCC keeps the unused
# functions of the header, which call into FFmpeg.
{
  echo '#include <stdbool.h>'
  echo '#include <stdio.h>'
  echo '#include "libavformat/mak_segments.h"'
  # The insert of open_error up to the end of mak_open_cause().
  awk '{ print } /^static int mak_open_cause/ { f = 1 } f && /^}/ { exit }' "$ROOT/patches/mpv/shared/open_error/open_cause_insert.c"
  cat <<'C'
int main(void)
{
    const int codes[] = {AVERROR_EXIT, AVERROR_EOF, AVERROR_INVALIDDATA,
        AVERROR_HTTP_BAD_REQUEST, AVERROR_HTTP_UNAUTHORIZED, AVERROR_HTTP_FORBIDDEN,
        AVERROR_HTTP_NOT_FOUND, AVERROR_HTTP_OTHER_4XX, AVERROR_HTTP_SERVER_ERROR,
        AVERROR_PROTOCOL_NOT_FOUND, AVERROR_DEMUXER_NOT_FOUND, AVERROR(ENOENT),
        AVERROR(ENOTDIR), AVERROR(EISDIR), AVERROR(ENOMEM), AVERROR(EINVAL),
        AVERROR(ENOSYS), AVERROR(EACCES), AVERROR(EPERM), AVERROR(ECONNREFUSED),
        AVERROR(ECONNRESET), AVERROR(ETIMEDOUT), AVERROR(EIO)};
    int bad = 0;
    for (unsigned n = 0; n < sizeof codes / sizeof codes[0]; n++) {
        int cause = mak_open_cause(codes[n], true, false);
        int held = mak_segment_class(codes[n], 0) == MAK_SEGMENT_HELD;
        if (cause == MAK_OPEN_CAUSE_CONTENT && held) {
            printf("code %d: content at the open, held as a segment\n", codes[n]);
            bad++;
        }
        if ((cause == MAK_OPEN_CAUSE_NETWORK || cause == MAK_OPEN_CAUSE_SERVER) && !held) {
            printf("code %d: the network at the open, skipped as a segment\n", codes[n]);
            bad++;
        }
    }
    return bad != 0;
}
C
} > "$T/segment_cause.c"
${CC:-gcc} -O1 -o "$T/segment_cause" "$T/segment_cause.c" -I"$T/alone" -I"$REF" -iquote "$REF/libavformat" > "$T/segment_cause.log" 2>&1 &&
  "$T/segment_cause" >> "$T/segment_cause.log" 2>&1
check $? "a segment is held for the network as the open is (mak_segment_class, mak_open_cause)"
[[ -s "$T/segment_cause.log" ]] && cat "$T/segment_cause.log"

if (( fails > 0 )); then echo "$fails check(s) failed"; exit 1; fi
echo "all checks passed"
