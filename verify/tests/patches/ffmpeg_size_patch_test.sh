#!/usr/bin/env bash
# Copyright © 2026 & onwards, Alessandro Di Ronza <ales.drnz@gmail.com>.
# All rights reserved.
# Use of this source code is governed by BSD 3-Clause license that can be found in the LICENSE file.

# Checks patches/ffmpeg/patch_ffmpeg_size.py on pristine FFmpeg: the Vorbis
# windows and the hdcd tables it computes at first use are, bit for bit, the
# ones upstream ships as constants, a second run changes nothing, and with a
# value of either table changed the result follows the source it patches.
#
# Usage: bash verify/tests/patches/ffmpeg_size_patch_test.sh <pristine ffmpeg source dir> <work dir>

set -uo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../../.." && pwd)"
REF="${1:?usage: ffmpeg_size_patch_test.sh <pristine ffmpeg source dir> <work dir>}"
T="${2:?usage: ffmpeg_size_patch_test.sh <pristine ffmpeg source dir> <work dir>}"
P="$ROOT/patches/ffmpeg/patch_ffmpeg_size.py"
CC="${CC:-gcc}"
FILES=(libavutil/tx.c configure libavcodec/{h264_parser.c,cbs_internal.h,cbs_apv.c,vorbis_data.c,vorbis_data.h,vorbisdec.c}
  libavfilter/af_hdcd.c)
rm -rf "$T"; mkdir -p "$T/stub"
fails=0
check() { if [[ "$1" == 0 ]]; then echo "ok   $2"; else echo "FAIL $2"; fails=$((fails + 1)); fi; }
tree() { (cd "$REF" && cp --parents "${FILES[@]}" "$T/$1/"); }

# What the headers of libavutil ask of a configured tree.
cat > "$T/stub/config.h" <<'C'
#define HAVE_THREADS 1
#define HAVE_PTHREADS 1
#define ARCH_AARCH64 0
#define ARCH_ARM 0
#define ARCH_X86 0
C
mkdir -p "$T/stub/libavutil"
printf '#define AV_HAVE_BIGENDIAN 0\n#define AV_HAVE_FAST_UNALIGNED 1\n' > "$T/stub/libavutil/avconfig.h"

# dump <tree>: every value of the tables, as bits.
dump() {
  local d="$T/$1"
  { echo '#include <stdio.h>'
    echo '#include "libavcodec/vorbis_data.c"'
    if grep -q ff_vorbis_vwin_get "$d/libavcodec/vorbis_data.c"; then
      echo '#define WIN(n) ff_vorbis_vwin_get(n)'
    else
      echo '#define WIN(n) ff_vorbis_vwin[n]'
    fi
    # The two tables of af_hdcd.c, with what fills them when it is there.
    python3 - "$d/libavfilter/af_hdcd.c" <<'PY'
import re, sys
t = open(sys.argv[1]).read()
new = 'hdcd_init_tables' in t
print('#include "libavutil/macros.h"\n#include "libavutil/attributes.h"')
if new:
    print(re.search(r'^static uint32_t peaktab.*?^static av_cold void hdcd_init_tables.*?^\}\n',
                    t, re.M | re.S).group(0))
else:
    for name in ('peaktab', 'gaintab'):
        print(re.search(r'^static const u?int32_t ' + name + r'\[.*?^\};\n', t, re.M | re.S).group(0))
print('#define INIT() ' + ('hdcd_init_tables()' if new else ''))
PY
    cat <<'C'
int main(void)
{
    INIT();
    /* The largest first: a window must not depend on the ones before it. */
    for (int n = 7; n >= 0; n--)
        for (int i = 0; i < 32 << n; i++) {
            union { float f; unsigned u; } v = { WIN(n)[i] };
            printf("w%d %d %08x\n", n, i, v.u);
        }
    for (int i = 0; i < FF_ARRAY_ELEMS(peaktab); i++)
        printf("p %d %08x\n", i, (unsigned)peaktab[i]);
    for (int i = 0; i < FF_ARRAY_ELEMS(gaintab); i++)
        printf("g %d %08x\n", i, (unsigned)gaintab[i]);
}
C
  } > "$d/dump.c"
  "$CC" -O2 -w -I"$T/stub" -I"$d" -I"$REF" -o "$d/dump" "$d/dump.c" -lm -lpthread > "$d/cc.log" 2>&1 &&
    "$d/dump" > "$T/$1.txt" || { tail -5 "$d/cc.log"; return 1; }
}

mkdir -p "$T/ref" "$T/new" "$T/edit"
tree ref; tree new; tree edit
dump ref; check $? "pristine: the tables of upstream"
python3 -B "$P" "$T/new" > "$T/new.log" 2>&1; check $? "pristine: the patch applies"
! grep -q 'vwin8192' "$T/new/libavcodec/vorbis_data.c"; check $? "pristine: no window left as a constant"
dump new; check $? "patched: the tables"
[[ "$(wc -l < "$T/ref.txt")" -gt 18000 ]] && cmp -s "$T/ref.txt" "$T/new.txt"
check $? "patched: $(wc -l < "$T/ref.txt") values, the same bits as upstream"
cp -a "$T/new" "$T/new.before"
python3 -B "$P" "$T/new" > /dev/null 2>&1; check $? "a second run applies"
diff -r "$T/new.before" "$T/new" > /dev/null; check $? "a second run changes nothing"

# An upstream that ships a value a little off: the patched tree has that one.
python3 - "$T/edit" <<'PY'
import re, sys
p = sys.argv[1] + '/libavcodec/vorbis_data.c'
t = open(p).read()
m = re.search(r'vwin256\)\[128\] = \{\s*([0-9.]+)F', t)
v = m.group(1)
v = v[:-3] + '%03d' % ((int(v[-3:]) + 500) % 1000)
open(p, 'w').write(t[:m.start(1)] + v + t[m.end(1):])
PY
cp -a "$T/edit" "$T/edit.ref"
dump edit.ref && python3 -B "$P" "$T/edit" > "$T/edit.log" 2>&1 && dump edit
check $? "changed value: the patch applies"
cmp -s "$T/edit.ref.txt" "$T/edit.txt"; check $? "changed value: the same bits as its source"
! cmp -s "$T/ref.txt" "$T/edit.txt"; check $? "changed value: not the ones of upstream"

if (( fails > 0 )); then echo "$fails check(s) failed"; exit 1; fi
echo "all checks passed"
