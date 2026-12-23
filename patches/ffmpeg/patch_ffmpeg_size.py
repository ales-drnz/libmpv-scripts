#!/usr/bin/env python3
# Copyright © 2026 & onwards, Alessandro Di Ronza <ales.drnz@gmail.com>.
# All rights reserved.
# Use of this source code is governed by BSD 3-Clause license that can be found in the LICENSE file.

"""
Drops from FFmpeg code nothing in an audio-only build can reach, and builds
at first use two tables it ships as constants. Decoded samples are the same.

  - libavutil/tx.c: the int32 transforms leave the codelet list. Only the
    fixed-point AAC and AC-3 and the DCA encoder ask for them, and a build
    with one of those keeps them.
  - libavcodec/h264_parser.c: takes its start code search from startcode.c
    and no longer from H264DSPContext, which linked every H.264 IDCT, loop
    filter and weight function for that one pointer.
  - libavcodec/cbs_internal.h, cbs_apv.c: the bitstream reader without the
    tracing that only the trace_headers filter turns on, and APV without
    its writer (its parser only reads).
  - libavcodec/vorbis_data.c, vorbisdec.c: the Vorbis windows are computed
    for the block sizes a stream uses. The table upstream is not the
    rounded formula everywhere, so the entries that differ are corrected:
    this script finds them in the source it patches, and refuses a formula
    too close to a rounding boundary for a libm to matter.
  - libavfilter/af_hdcd.c: the peak extension and gain tables come from
    their second differences, integers, exact by construction.

MARKER-guarded: MAK_FFMPEG_SIZE_V1.

Usage:
    python3 patch_ffmpeg_size.py <ffmpeg_src_dir>
"""
import math
import re
import struct
import sys
from pathlib import Path

sys.dont_write_bytecode = True
sys.path.insert(0, str(Path(__file__).resolve().parents[1] / '_lib'))
import anchor  # noqa: E402

MARKER = 'MAK_FFMPEG_SIZE_V1'

TX = 'libavutil/tx.c'
CONFIGURE = 'configure'
H264 = 'libavcodec/h264_parser.c'
CBS = 'libavcodec/cbs_internal.h'
CBS_APV = 'libavcodec/cbs_apv.c'
VORBIS_DATA = 'libavcodec/vorbis_data.c'
VORBIS_H = 'libavcodec/vorbis_data.h'
VORBISDEC = 'libavcodec/vorbisdec.c'
HDCD = 'libavfilter/af_hdcd.c'

NOTE = '/* ' + MARKER + ': '


def rows(values, fmt='%d', per=16):
    out = []
    for i in range(0, len(values), per):
        out.append('    ' + ' '.join((fmt % v if not isinstance(v, str) else v)
                                     + ',' for v in values[i:i + per]))
    return '\n'.join(out)


def bits(f):
    return struct.unpack('<I', struct.pack('<f', f))[0]


def vorbis_corrections(p, text):
    """Per window: [(index, ulps)] where upstream is not the formula."""
    out = []
    for n in range(8):
        half = 32 << n
        m = re.search(r'vwin%d\)\[%d\] = \{(.*?)\};' % (2 * half, half),
                      text, re.S)
        vals = re.findall(r'([0-9.]+)F', m.group(1)) if m else []
        if len(vals) != half:
            p.fail('%s: vwin%d not found whole' % (VORBIS_DATA, 2 * half))
            return None
        fix = []
        for i, s in enumerate(vals):
            y = math.sin(math.pi / 2 *
                         math.sin((i + .5) / half * (math.pi / 2)) ** 2)
            b = bits(y)
            near = struct.unpack('<f', struct.pack('<I', b))[0]
            ulp = struct.unpack('<f', struct.pack('<I', b + 1))[0] - near
            # A double is off by some 2^-29 of this ulp for each unit of its
            # own last place: 1e-5 leaves room for thousands of them.
            if abs(abs(y - near) / ulp - .5) < 1e-5:
                p.fail('%s: vwin%d[%d] rounds too close to call'
                       % (VORBIS_DATA, 2 * half, i))
            d = bits(float(s)) - b
            if d:
                if abs(d) > 32767:
                    p.fail('%s: vwin%d[%d] is far from the formula'
                           % (VORBIS_DATA, 2 * half, i))
                fix.append((i, d))
        out.append(fix)
    return out


VORBIS_NEW = '''%(note)sthe windows are computed when a
 * stream asks for their size. The formula is sin(pi/2 * sin^2(...)) of the
 * Vorbis I specification; vwin_fix holds, in units in the last place, where
 * the table upstream shipped differs from it. */
static const struct { uint16_t index; int16_t ulps; } vwin_fix[] = {
%(fix)s
};
static const uint8_t vwin_nfix[8] = { %(nfix)s };

/* 32 + 64 + ... + 4096 */
DECLARE_ALIGNED(32, static float, vwin_buf)[8160];

const float *ff_vorbis_vwin_get(int n)
{
    static AVMutex lock = AV_MUTEX_INITIALIZER;
    static uint8_t done[8];
    const int half = 32 << n;
    float *win = vwin_buf + half - 32;

    ff_mutex_lock(&lock);
    if (!done[n]) {
        int fix = 0;
        for (int i = 0; i < half; i++) {
            double s = sin((i + .5) / half * (M_PI / 2));
            win[i] = sin(M_PI / 2 * (s * s));
        }
        for (int i = 0; i < n; i++)
            fix += vwin_nfix[i];
        for (int i = 0; i < vwin_nfix[n]; i++, fix++) {
            float *w = &win[vwin_fix[fix].index];
            *w = av_int2float(av_float2int(*w) + vwin_fix[fix].ulps);
        }
        done[n] = 1;
    }
    ff_mutex_unlock(&lock);
    return win;
}
'''


def patch_vorbis(p):
    if p.marked(VORBIS_DATA):
        print('Already patched: %s' % VORBIS_DATA)
        return
    fixes = vorbis_corrections(p, p.text(VORBIS_DATA))
    if fixes is None:
        return
    flat = ['{ %d, %d }' % f for w in fixes for f in w]
    new = VORBIS_NEW % {
        'note': NOTE, 'fix': rows(flat, per=6),
        'nfix': ', '.join(str(len(w)) for w in fixes)}
    for n in range(8):
        p.regex(VORBIS_DATA,
                r'DECLARE_ALIGNED\(16, static const float, vwin%d\)'
                r'\[%d\] = \{[^}]*\};\n\n?' % (64 << n, 32 << n),
                lambda m: '', 'vwin%d' % (64 << n))
    p.regex(VORBIS_DATA,
            r'const float \* const ff_vorbis_vwin\[8\] = \{[^}]*\};\n',
            lambda m: new, 'ff_vorbis_vwin')
    p.edit(VORBIS_DATA, '#include "vorbis_data.h"\n',
           '#include <math.h>\n\n#include "libavutil/intfloat.h"\n'
           '#include "libavutil/mathematics.h"\n#include "libavutil/mem_internal.h"\n'
           '#include "libavutil/thread.h"\n#include "vorbis_data.h"\n',
           'its include')
    p.edit(VORBIS_H, 'extern const float * const ff_vorbis_vwin[8];\n',
           '/* The window of blocks of 64 << n samples. */\n'
           'const float *ff_vorbis_vwin_get(int n);\n', 'ff_vorbis_vwin')
    for i in '01':
        p.edit(VORBISDEC,
               'vc->win[%s] = ff_vorbis_vwin[bl%s - 6];' % (i, i),
               'vc->win[%s] = ff_vorbis_vwin_get(bl%s - 6);' % (i, i))


def c_table(p, text, name):
    m = re.search(r'static const u?int32_t %s\[[^\]]*\] = \{(.*?)\};' % name,
                  text, re.S)
    if not m:
        p.fail('%s: %s not found' % (HDCD, name))
        return None
    return [int(x, 16) for x in re.findall(r'0x[0-9a-f]+', m.group(1))]


HDCD_NEW = '''%(note)sboth tables are smooth, and are
 * summed from their second differences when the first filter opens.
 * peak_steps: where the slope of peaktab changes, and by how much / 256.
 * gain_steps: the second differences of gaintab + 1, two for each byte. */
static uint32_t peaktab[0x2680];
static int32_t gaintab[%(ngain)d];

static const struct { uint16_t index; int16_t step; } peak_steps[] = {
%(peak)s
};
static const uint8_t gain_steps[] = {
%(gain)s
};

static av_cold void hdcd_init_tables(void)
{
    uint32_t v = %(p0)s, d = 0;
    int32_t  g = %(g0)s, e = %(e0)d;

    for (int i = 0, k = 0; i < FF_ARRAY_ELEMS(peaktab); i++) {
        if (k < FF_ARRAY_ELEMS(peak_steps) && peak_steps[k].index == i)
            d += peak_steps[k++].step * 256;
        peaktab[i] = v;
        v += d;
    }
    for (int i = 0; i < FF_ARRAY_ELEMS(gaintab); i++) {
        gaintab[i] = g;
        g += e;
        e += (gain_steps[i >> 1] >> (4 * (i & 1)) & 15) - 1;
    }
}
'''


def patch_hdcd(p):
    if p.marked(HDCD):
        print('Already patched: %s' % HDCD)
        return
    text = p.text(HDCD)
    peak, gain = c_table(p, text, 'peaktab'), c_table(p, text, 'gaintab')
    if not peak or not gain:
        return
    steps, d = [], 0
    for i in range(len(peak) - 1):
        n = peak[i + 1] - peak[i]
        if n != d:
            steps.append((i, (n - d) // 256))
            if (n - d) % 256 or abs(steps[-1][1]) > 32767:
                p.fail('%s: peaktab step %d does not fit' % (HDCD, i))
            d = n
    gd = [b - a for a, b in zip(gain, gain[1:])]
    dd = [b - a + 1 for a, b in zip(gd, gd[1:])] + [1, 1]
    if len(peak) != 0x2680 or min(dd) < 0 or max(dd) > 15:
        p.fail('%s: the tables changed shape' % HDCD)
        return
    dd += [1] * (len(dd) % 2)
    packed = [dd[i] | dd[i + 1] << 4 for i in range(0, len(dd), 2)]
    new = HDCD_NEW % {
        'note': NOTE, 'ngain': len(gain),
        'peak': rows(['{ %d, %d }' % s for s in steps], per=6),
        'gain': rows(packed, '0x%02x'),
        'p0': '0x%08x' % peak[0], 'g0': '0x%06x' % gain[0], 'e0': gd[0]}
    p.regex(HDCD, r'static const uint32_t peaktab\[0x2680\] = \{.*?\};\n',
            lambda m: '', 'peaktab', flags=re.S)
    p.regex(HDCD, r'static const int32_t gaintab\[\] = \{.*?\};\n',
            lambda m: new, 'gaintab', flags=re.S)
    p.edit(HDCD, '#include "libavutil/avassert.h"\n',
           '#include "libavutil/avassert.h"\n#include "libavutil/thread.h"\n',
           'the includes')
    p.regex(HDCD, r'(static av_cold int init\(AVFilterContext \*ctx\)\n\{\n)'
                  r'(    HDCDContext \*s = ctx->priv;\n)',
            r'\1    static AVOnce init_tables = AV_ONCE_INIT;\n\2'
            r'    ff_thread_once(&init_tables, hdcd_init_tables);\n',
            'init')


H264_INIT = '''    %(note)sthe start code search alone. */
    p->startcode_find_candidate = ff_startcode_find_candidate_c;
#if ARCH_ARM && HAVE_ARMV6
    if (have_setend(av_get_cpu_flags()))
        p->startcode_find_candidate = ff_startcode_find_candidate_armv6;
#endif
''' % {'note': NOTE}


def apply(p):
    p.edits(TX, [
        ('mem.h', '#include "mem.h"\n',
         '#include "config_components.h"\n#include "mem.h"\n'),
        ('the int32 codelets', '    ff_tx_codelet_list_int32_c,\n',
         NOTE + 'only these ask for an int32 transform. */\n'
         '#if CONFIG_AAC_FIXED_DECODER || CONFIG_AC3_FIXED_DECODER || \\\n'
         '    CONFIG_AC3_FIXED_ENCODER || CONFIG_DCA_ENCODER\n'
         '    ff_tx_codelet_list_int32_c,\n#endif\n')])
    p.edits(CONFIGURE, [
        ('h264_parser_select',
         'h264_parser_select="golomb h264dsp h264parse h264_sei"',
         'h264_parser_select="golomb h264parse h264_sei startcode" # '
         + MARKER)])
    p.edits(H264, [
        ('h264dsp.h', '#include "h264dsp.h"\n',
         '#if ARCH_ARM\n#include "libavutil/arm/cpu.h"\n'
         '#include "arm/startcode.h"\n#endif\n'),
        ('the context', '    H264DSPContext h264dsp;\n',
         '    int (*startcode_find_candidate)(const uint8_t *buf, int size);\n'),
        ('its use', 'p->h264dsp.startcode_find_candidate(',
         'p->startcode_find_candidate('),
        ('its init', '    ff_h264dsp_init(&p->h264dsp, 8, 1);\n', H264_INIT)])
    p.edits(CBS, [
        ('CBS_TRACE', '#define CBS_TRACE 1\n',
         '#define CBS_TRACE 0 ' + NOTE + 'only trace_headers sets it */\n')])
    p.edits(CBS_APV, [
        ('its includes', '#include "libavutil/mem.h"\n#include "cbs.h"\n',
         '#define CBS_WRITE 0 ' + NOTE + 'the parser only reads */\n'
         '#include "libavutil/mem.h"\n#include "cbs.h"\n')])
    patch_vorbis(p)
    patch_hdcd(p)


anchor.main(apply, 'patch_ffmpeg_size', marker=MARKER,
            usage='<ffmpeg_src_dir>')
