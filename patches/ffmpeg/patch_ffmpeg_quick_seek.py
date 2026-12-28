#!/usr/bin/env python3
# Copyright © 2026 & onwards, Alessandro Di Ronza <ales.drnz@gmail.com>.
# All rights reserved.
# Use of this source code is governed by BSD 3-Clause license that can be found in the LICENSE file.

"""
Exact seeks of an MP3 and a FLAC file that read only what they need
(FFmpeg 9.0.3).

An exact seek of mp3dec.c reads the file from the last frame it knows up to
the target, and one of flacdec.c searches the file by halves: over a network
that is the whole track, or some twenty requests. Two kinds of file say where
the target is:

  - an MP3 of constant bit rate with an Info tag. When the size and the
    frames of the tag agree with the bit rate, frame n is at n times the
    exact bytes of a frame, give or take the byte of padding. The seek goes
    there if two frames in a row with that bit rate start there;
  - a FLAC with a seek table. The seek goes to the last point before the
    target if the frame there declares the sample of the point, and the
    point is at most 15 s away.

When a check fails the seek is the one of upstream. The timestamps are the
same, so what decodes after the target is too. Only an MP3 damaged in the
middle differs: read from its start, the frames after the damage count from
it, and here they keep their place in the track. The option mak_frame_seek of
the mp3 demuxer (on by default) turns it off for a reader that needs the
samples of a whole decode there too (mak_reader.c).

The C is in quick_seek/.

Usage:
    python3 patch_ffmpeg_quick_seek.py <ffmpeg_src_dir>
"""
import sys
from pathlib import Path

sys.dont_write_bytecode = True
sys.path.insert(0, str(Path(__file__).resolve().parents[1] / '_lib'))
import anchor  # noqa: E402

MARKER = 'MAK_QUICK_SEEK_V1'


def apply(p):
    p.edits('libavformat/mp3dec.c', [
        (
            '    int is_cbr;\n} MP3DecContext;\n',
            '    int is_cbr;\n'
            '    /* ' + MARKER + ': set when a frame number gives its place. */\n'
            '    int frame_seek;\n'
            '    uint32_t cbr_header;\n'
            '    int64_t cbr_bytes;   /* of cbr_rate frames */\n'
            '    int cbr_rate;\n'
            '} MP3DecContext;\n',
        ),
        (
            'static int mp3_read_header(AVFormatContext *s)\n',
            p.asset('quick_seek/mp3_insert.c') +
            'static int mp3_read_header(AVFormatContext *s)\n',
        ),
        (
            '    if (off < 0)\n        return off;\n\n'
            '    // the seek index is relative',
            '    if (off < 0)\n        return off;\n\n'
            '    find_cbr(s, off);\n'
            '    if ((off = avio_seek(s->pb, off, SEEK_SET)) < 0)\n'
            '        return off;\n\n'
            '    // the seek index is relative',
        ),
        (
            '    int64_t filesize = mp3->header_filesize;\n\n'
            '    if (filesize <= 0) {\n',
            '    int64_t filesize = mp3->header_filesize;\n\n'
            '    if (mp3->frame_seek && mp3->cbr_rate && !mp3->usetoc &&\n'
            '        cbr_seek(s, timestamp, flags) >= 0)\n'
            '        return 0;\n\n'
            '    if (filesize <= 0) {\n',
        ),
        (
            '{.i64 = 0}, 0, 1, AV_OPT_FLAG_DECODING_PARAM},\n',
            '{.i64 = 0}, 0, 1, AV_OPT_FLAG_DECODING_PARAM},\n'
            '    { "mak_frame_seek", "seek by the frame number at a constant bit rate", offsetof(MP3DecContext, frame_seek), AV_OPT_TYPE_BOOL, {.i64 = 1}, 0, 1, AV_OPT_FLAG_DECODING_PARAM},\n',
        ),
    ])
    p.edits('libavformat/flacdec.c', [
        (
            '#define SEEKPOINT_SIZE 18\n\n'
            'typedef struct FLACDecContext {\n'
            '    FFRawDemuxerContext rawctx;\n'
            '    int found_seektable;\n',
            '#define SEEKPOINT_SIZE 18\n'
            '/* ' + MARKER + ': seconds from a point of the table to a target. */\n'
            '#define MAX_POINT_GAP 15LL\n\n'
            'typedef struct FLACPoint {\n'
            '    int64_t ts, pos;\n'
            '} FLACPoint;\n\n'
            'typedef struct FLACDecContext {\n'
            '    FFRawDemuxerContext rawctx;\n'
            '    int found_seektable;\n'
            '    FLACPoint *points;   /* of the seek table */\n'
            '    int nb_points;\n',
        ),
        (
            'static int flac_read_header(AVFormatContext *s)\n',
            p.asset('quick_seek/flac_insert.c') +
            'static int flac_read_header(AVFormatContext *s)\n',
        ),
        (
            '            flac->found_seektable = 1;\n',
            '            flac->found_seektable = 1;\n'
            '            if ((ret = read_points(flac, buffer, seek_point_count)) < 0)\n'
            '                goto fail;\n',
        ),
        (
            '    avcodec_free_context(&flac->parser_dec);\n\n    return 0;\n',
            '    avcodec_free_context(&flac->parser_dec);\n'
            '    av_freep(&flac->points);\n\n    return 0;\n',
        ),
        (
            '    if (!flac->found_seektable || !(s->flags&AVFMT_FLAG_FAST_SEEK)) {\n',
            '    if (flags & AVSEEK_FLAG_BACKWARD && table_seek(s, timestamp) >= 0)\n'
            '        return 0;\n\n'
            '    if (!flac->found_seektable || !(s->flags&AVFMT_FLAG_FAST_SEEK)) {\n',
        ),
        (
            '    .flags_internal = FF_INFMT_FLAG_ID3V2_AUTO,\n',
            '    .flags_internal = FF_INFMT_FLAG_ID3V2_AUTO | FF_INFMT_FLAG_INIT_CLEANUP,\n',
        ),
    ])


anchor.main(apply, 'patch_ffmpeg_quick_seek', marker=MARKER)
