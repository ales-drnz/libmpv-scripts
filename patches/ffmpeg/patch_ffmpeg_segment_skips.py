#!/usr/bin/env python3
# Copyright © 2026 & onwards, Alessandro Di Ronza <ales.drnz@gmail.com>.
# All rights reserved.
# Use of this source code is governed by BSD 3-Clause license that can be found in the LICENSE file.

"""
Count the segments the HLS and DASH demuxers lose to an error.

Both demuxers play on over a segment they cannot read. hls.c skips a
segment that does not open once seg_max_retry is spent (0 by default, so
at the first failure) with a warning, and drops the rest of a segment
whose reading fails without a word: read_data_continuous() goes on to the
next one for any result of read_from_url() but data. dashdec.c does the
same with a fragment that does not open, and with one whose reading fails,
and dash_read_packet() ends with AVERROR_EOF in any case (FFmpeg 9.0 hands
on the error of the sub-demuxer instead). From FFmpeg 8.1.3 dashdec.c gives
up after max_reload fragments in a row that do not open (100 by default)
and ends the stream with AVERROR_EOF. The stream then ends as a normal EOF,
and its holes are nowhere but in the log.

This patch counts them in a read-only option of each demuxer,
skipped_segments (int64, AV_OPT_FLAG_EXPORT | AV_OPT_FLAG_READONLY), which
mpv reads after every packet with av_opt_get_int(..., AV_OPT_SEARCH_CHILDREN)
on the AVFormatContext (patch_read_error.py). An exported option, as http.c
exports mime_type and icy_metadata_packet, needs no new API and no struct
layout on the reader's side: mpv built against an FFmpeg without the patch
finds no option and reads 0. Counted:

  - a segment (HLS) or fragment (DASH) skipped because it did not open,
    the one after which dashdec.c gives up included;
  - a segment or fragment whose reading ended on an error and not at its
    end (EIO of a body shorter than its Content-Length, a dropped
    connection), once per segment. A new warning says it in hls.c and
    dashdec.c.

Not counted: AVERROR_EXIT (a cancel), the retries of a segment that opens
in the end (seg_max_retry), and the segments a live HLS playlist expired
before they were read (a client that fell behind, not an error).

The count only grows: a seek does not reset it. It is per AVFormatContext,
so per file in mpv.

Applied with patch_ffmpeg_http_read_errors.py under the read_error toggle,
after patch_ffmpeg_dash_keepalive.py, whose anchors in dashdec.c it leaves
alone; it also applies on a dashdec.c without it.

V2: hls.c no longer skips a segment lost to the network, a block or the
server (every error but a cancel and those mak_open_cause() of mpv takes
for the content of a file: invalid data, 400, 404, another 4xx, no protocol
or demuxer, ENOENT, ENOTDIR, EISDIR, ENOMEM, EINVAL and ENOSYS, which stay
skipped as upstream; the end of the file only at the
open, where http.c gives it for a connection closed before the reply,
handed on as ECONNRESET). A segment that does not
open once seg_max_retry is spent, or whose reading fails, ends the reading
with its error instead: struct playlist keeps it, hls_read_packet() hands
it on (upstream takes the end of the segment's AVIOContext for the end of
the playlist), and hls_read_seek() clears it, so a seek reads the segment
again. Such a segment is not counted. mpv sees a read error
(patch_read_error.py), network_hold holds the file there, and a seek or
demuxer-read-retry goes on with the same segment once the network is back.
A live playlist cannot seek (AVFMTCTX_UNSEEKABLE): the client opens it
again. dashdec.c is as in V1.

MARKER-guarded: MAK_SEGMENT_SKIPS_V2 in every inserted hunk.

Usage:
    python3 patch_ffmpeg_segment_skips.py <ffmpeg_src_dir>
"""
import sys
from pathlib import Path

sys.dont_write_bytecode = True
sys.path.insert(0, str(Path(__file__).resolve().parents[1] / '_lib'))
import anchor  # noqa: E402


MARKER = 'MAK_SEGMENT_SKIPS_V2'

HLS = 'libavformat/hls.c'
DASH = 'libavformat/dashdec.c'

# The option, the same in both demuxers. FLAGS is the demuxer's
# AV_OPT_FLAG_DECODING_PARAM.
OPTION = (
    '    /* ' + MARKER + ' */\n'
    '    {"skipped_segments", "Segments lost to an error, in whole or in part (exported)",\n'
    '        OFFSET(skipped_segments), AV_OPT_TYPE_INT64, {.i64 = 0}, 0, INT64_MAX,\n'
    '        FLAGS | AV_OPT_FLAG_EXPORT | AV_OPT_FLAG_READONLY},\n'
)


# ─── hls.c ─────────────────────────────────────────────────────────────

HLS_CONTEXT = (
    '    HLSCryptoContext  crypto_ctx;\n'
    '} HLSContext;\n'
)

HLS_CONTEXT_NEW = (
    '    HLSCryptoContext  crypto_ctx;\n'
    '    /* ' + MARKER + ': the skipped_segments option. */\n'
    '    int64_t skipped_segments;\n'
    '} HLSContext;\n'
)

HLS_PLAYLIST = (
    '    AVDictionary *timed_id3_metadata;\n'
    '    int timed_id3_stream_index;\n'
    '};\n'
)

HLS_PLAYLIST_NEW = (
    '    AVDictionary *timed_id3_metadata;\n'
    '    int timed_id3_stream_index;\n'
    '    /* ' + MARKER + ': the error of a segment lost to the network, handed\n'
    '     * on until a seek reads it again. */\n'
    '    int mak_network_error;\n'
    '};\n'
)

HLS_READ_DATA = 'static int read_data_continuous(void *opaque, uint8_t *buf, int buf_size)\n'

HLS_READ_DATA_NEW = (
    '/* ' + MARKER + ': whether a segment that failed with err was lost to the\n'
    ' * network, a block or the server, and not to its content. Such a segment\n'
    ' * is not skipped: the reading ends with the error, and a seek reads the\n'
    ' * segment again. At the open (open 1) the end of the file is a connection\n'
    ' * closed before the reply (http.c), lost to the network too. */\n'
    'static int mak_segment_held(int err, int open)\n'
    '{\n'
    '    switch (err) {\n'
    '    case AVERROR_EOF:\n'
    '        return open;\n'
    '    /* The content, as mak_open_cause() of mpv (patch_open_error.py)\n'
    '     * classes a file that failed to open with it. */\n'
    '    case AVERROR_EXIT:\n'
    '    case AVERROR_INVALIDDATA:\n'
    '    case AVERROR_HTTP_BAD_REQUEST:\n'
    '    case AVERROR_HTTP_NOT_FOUND:\n'
    '    case AVERROR_HTTP_OTHER_4XX:\n'
    '    case AVERROR_PROTOCOL_NOT_FOUND:\n'
    '    case AVERROR_DEMUXER_NOT_FOUND:\n'
    '    case AVERROR(ENOENT):\n'
    '    case AVERROR(ENOTDIR):\n'
    '    case AVERROR(EISDIR):\n'
    '    case AVERROR(ENOMEM):\n'
    '    case AVERROR(EINVAL):\n'
    '    case AVERROR(ENOSYS):\n'
    '        return 0;\n'
    '    }\n'
    '    return err < 0;\n'
    '}\n'
    '\n'
    + HLS_READ_DATA
)

HLS_RETRIES = '            if (segment_retries >= c->seg_max_retry) {\n'

HLS_RETRIES_NEW = HLS_RETRIES + (
    '                /* ' + MARKER + ': lost to the network, not skipped. */\n'
    '                if (mak_segment_held(ret, 1)) {\n'
    '                    if (ret == AVERROR_EOF)\n'
    '                        ret = AVERROR(ECONNRESET);\n'
    '                    v->mak_network_error = ret;\n'
    '                    return ret;\n'
    '                }\n'
)

HLS_SUB_READ = '                    if (!avio_feof(&pls->pb.pub) && ret != AVERROR_EOF)\n'

HLS_SUB_READ_NEW = (
    '                    /* ' + MARKER + ': the segment was lost to the network,\n'
    '                     * the playlist did not end. */\n'
    '                    if (pls->mak_network_error)\n'
    '                        return pls->mak_network_error;\n'
    + HLS_SUB_READ
)

HLS_SEEK_RESET = '        pb->eof_reached = 0;\n'

HLS_SEEK_RESET_NEW = HLS_SEEK_RESET + (
    '        pb->error = 0;                /* ' + MARKER + ' */\n'
    '        pls->mak_network_error = 0;\n'
)

HLS_SKIP = (
    'failed too many times, skipping\\n",\n'
    '                       v->cur_seq_no,\n'
    '                       v->index);\n'
    '                v->cur_seq_no++;\n'
)

HLS_SKIP_NEW = HLS_SKIP + (
    '                c->skipped_segments++; /* ' + MARKER + ' */\n'
)

# The end of a segment: whatever read_from_url() returned but data, the
# segment is closed (or its connection kept) and the next one opened.
# FFmpeg 9.0 first tries to read the next byte range of the same resource
# on the open connection (segment_reusable()), for a clean end only; 9.0.3
# does it within the range it requested (segment_continues()).
HLS_COUNT = (
    '    /* ' + MARKER + ': a reading lost to the network ends here with the\n'
    '     * error; the segment is read again after a seek. */\n'
    '    if (mak_segment_held(ret, 0)) {\n'
    '        av_log(v->parent, AV_LOG_WARNING,\n'
    '               "Segment %"PRId64" of playlist %d ended on a network error: %s\\n",\n'
    '               v->cur_seq_no, v->index, av_err2str(ret));\n'
    '        ff_format_io_close(v->parent, &v->input);\n'
    '        v->mak_network_error = ret;\n'
    '        return ret;\n'
    '    }\n'
    '    /* ' + MARKER + ': the reading ended on an error and not at the end\n'
    '     * of the segment, whose rest is lost. */\n'
    '    if (ret < 0 && ret != AVERROR_EOF && ret != AVERROR_EXIT) {\n'
    '        av_log(v->parent, AV_LOG_WARNING,\n'
    '               "Segment %"PRId64" of playlist %d ended on a read error: %s\\n",\n'
    '               v->cur_seq_no, v->index, av_err2str(ret));\n'
    '        c->skipped_segments++;\n'
    '    }\n'
)

HLS_END = (
    '    if (c->http_persistent &&\n'
    '        seg->key_type == KEY_NONE && av_strstart(seg->url, "http", NULL)) {\n'
    '        v->input_read_done = 1;\n'
)

HLS_END_903 = (
    '    if (ret == 0 && segment_continues(seg, next_segment(v), v->input_end)) {\n'
)

HLS_END_90 = (
    '    if (ret == 0 && segment_reusable(v->input, seg, next_segment(v))) {\n'
)

HLS_OPTIONS_END = (
    '    {NULL}\n'
    '};\n'
    '\n'
    'static const AVClass hls_class = {\n'
)


# ─── dashdec.c ─────────────────────────────────────────────────────────

DASH_CONTEXT = '} DASHContext;\n'

DASH_CONTEXT_NEW = (
    '    /* ' + MARKER + ': the skipped_segments option. */\n'
    '    int64_t skipped_segments;\n'
    + DASH_CONTEXT
)

# The flag that counts a fragment once: after a read error read_data() can
# be called again on the same input (avio_feof() retries the read).
DASH_REP = '    int is_restart_needed;\n'

DASH_REP_NEW = DASH_REP + (
    '    int read_error_counted;  /* ' + MARKER + ' */\n'
)

# The opening of the next fragment, in both forms of read_data() (with and
# without patch_ffmpeg_dash_keepalive.py).
DASH_OPEN = (
    '        free_fragment(&v->cur_seg);\n'
    '        v->cur_seg = get_current_fragment(v);\n'
)

DASH_OPEN_NEW = (
    '        v->read_error_counted = 0; /* ' + MARKER + ' */\n'
    + DASH_OPEN
)

# A fragment that does not open is skipped. From FFmpeg 8.1.3 dashdec.c
# gives up after max_reload such fragments in a row and ends the stream:
# the fragment is lost there too, so it is counted before that check.
DASH_SKIP_WARNING = (
    '            av_log(v->parent, AV_LOG_WARNING, "Failed to open fragment of playlist\\n");\n'
)

DASH_SKIP = DASH_SKIP_WARNING + (
    '            v->cur_seq_no++;\n'
)

DASH_SKIP_NEW = DASH_SKIP + (
    '            c->skipped_segments++; /* ' + MARKER + ' */\n'
)

DASH_SKIP_813 = DASH_SKIP_WARNING + (
    '            if (++v->n_open_failures > c->max_reload) {\n'
)

DASH_SKIP_813_NEW = DASH_SKIP_WARNING + (
    '            c->skipped_segments++; /* ' + MARKER + ' */\n'
) + DASH_SKIP_813[len(DASH_SKIP_WARNING):]

DASH_READ = (
    '    ret = read_from_url(v, v->cur_seg, buf, buf_size);\n'
    '    if (ret > 0)\n'
    '        goto end;\n'
)

DASH_READ_NEW = DASH_READ + (
    '\n'
    '    /* ' + MARKER + ': the reading ended on an error and not at the end\n'
    '     * of the fragment, whose rest is lost. */\n'
    '    if (ret < 0 && ret != AVERROR_EOF && ret != AVERROR_EXIT &&\n'
    '        !v->read_error_counted) {\n'
    '        av_log(v->parent, AV_LOG_WARNING,\n'
    '               "Fragment %"PRId64" of playlist ended on a read error: %s\\n",\n'
    '               v->cur_seq_no, av_err2str(ret));\n'
    '        v->read_error_counted = 1;\n'
    '        c->skipped_segments++;\n'
    '    }\n'
)

DASH_OPTIONS_END = (
    '    {NULL}\n'
    '};\n'
    '\n'
    'static const AVClass dash_class = {\n'
)


def apply(p):
    # The forms of FFmpeg 9.0.3, 9.0 and 8.1.3 come first, then those of 8.1.1.
    if p.edits(HLS, [
        ('HLSContext end', HLS_CONTEXT, HLS_CONTEXT_NEW),
        ('struct playlist end', HLS_PLAYLIST, HLS_PLAYLIST_NEW),
        ('read_data_continuous', HLS_READ_DATA, HLS_READ_DATA_NEW),
        ('seg_max_retry spent', HLS_RETRIES, HLS_RETRIES_NEW),
        ('segment skipped after seg_max_retry', HLS_SKIP, HLS_SKIP_NEW),
        ('read error of the sub-demuxer', HLS_SUB_READ, HLS_SUB_READ_NEW),
        ('reset of a playlist on a seek', HLS_SEEK_RESET, HLS_SEEK_RESET_NEW),
        ('hls_options end', HLS_OPTIONS_END, OPTION + HLS_OPTIONS_END),
    ]):
        p.optional(HLS, [(HLS_END_903, HLS_COUNT + HLS_END_903),
                         (HLS_END_90, HLS_COUNT + HLS_END_90),
                         (HLS_END, HLS_COUNT + HLS_END)], 'end of a segment')
    if p.edits(DASH, [
        ('DASHContext end', DASH_CONTEXT, DASH_CONTEXT_NEW),
        ('struct representation', DASH_REP, DASH_REP_NEW),
        ('opening of a fragment', DASH_OPEN, DASH_OPEN_NEW),
        ('end of a fragment', DASH_READ, DASH_READ_NEW),
        ('dash_options end', DASH_OPTIONS_END, OPTION + DASH_OPTIONS_END),
    ]):
        p.optional(DASH, [(DASH_SKIP_813, DASH_SKIP_813_NEW),
                          (DASH_SKIP, DASH_SKIP_NEW)], 'fragment that does not open')


anchor.main(apply, 'patch_ffmpeg_segment_skips', marker=MARKER,
            usage='<ffmpeg_src_dir>')
