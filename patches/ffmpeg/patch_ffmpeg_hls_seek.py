#!/usr/bin/env python3
# Copyright © 2026 & onwards, Alessandro Di Ronza <ales.drnz@gmail.com>.
# All rights reserved.
# Use of this source code is governed by BSD 3-Clause license that can be found in the LICENSE file.

"""
A seek in an HLS stream of MPEG-TS with AAC goes to its target, and every
packet after it has its timestamp.

A PES packet of MPEG-TS carries several AAC frames and the timestamp of the
first. libavformat counts the others from it, with the duration of a frame,
which the demuxer of the segments does not know for AAC (the ADTS header is
not to be trusted with it, aac_ac3_parser.c): hls.c hands them on without,
and the HLS demuxer itself, whose streams were probed, fills them in.

After a seek hls_read_packet() discards the packets before the target. It
threw the first frame of the segment away, with the only timestamp, and
stopped at the second, which had none: the reading went on from the start of
the segment, not from the target, up to the next PES packet without a
timestamp. A player that reads again from where it was cannot tell such
packets from new ones, and plays them twice.

Now the discard counts the time of the frames as the filling does, from the
codec parameters of the HLS stream, and the packet at the target takes its
time along. A packet whose time cannot be counted ends the discard, as
upstream.

MARKER-guarded: MAK_HLS_SEEK_V1 in every inserted hunk.

Usage:
    python3 patch_ffmpeg_hls_seek.py <ffmpeg_src_dir>
"""
import sys
from pathlib import Path

sys.dont_write_bytecode = True
sys.path.insert(0, str(Path(__file__).resolve().parents[1] / '_lib'))
import anchor  # noqa: E402


MARKER = 'MAK_HLS_SEEK_V1'

HLS = 'libavformat/hls.c'

READ_PACKET = 'static int hls_read_packet(AVFormatContext *s, AVPacket *pkt)\n'

READ_PACKET_NEW = (
    '/* ' + MARKER + ': the timestamp of the packet after pkt in its stream, or\n'
    ' * AV_NOPTS_VALUE: as compute_pkt_fields() counts it for the stream of s. */\n'
    'static int64_t mak_next_dts(const struct playlist *pls, const AVPacket *pkt)\n'
    '{\n'
    '    AVCodecParameters *par;\n'
    '    int samples;\n'
    '\n'
    '    if (pkt->stream_index >= pls->n_main_streams || pkt->dts == AV_NOPTS_VALUE)\n'
    '        return AV_NOPTS_VALUE;\n'
    '    par = pls->main_streams[pkt->stream_index]->codecpar;\n'
    '    if (par->codec_type != AVMEDIA_TYPE_AUDIO || par->sample_rate <= 0)\n'
    '        return AV_NOPTS_VALUE;\n'
    '    samples = av_get_audio_frame_duration2(par, pkt->size);\n'
    '    if (samples <= 0)\n'
    '        return AV_NOPTS_VALUE;\n'
    '    return av_add_stable(pls->ctx->streams[pkt->stream_index]->time_base, pkt->dts,\n'
    '                         (AVRational){ samples, par->sample_rate }, 1);\n'
    '}\n'
    '\n'
    + READ_PACKET
)

PLAYLIST = (
    '        struct playlist *pls = c->playlists[i];\n'
    '        /* Make sure we\'ve got one buffered packet from each open playlist\n'
)

PLAYLIST_NEW = (
    '        struct playlist *pls = c->playlists[i];\n'
    '        /* ' + MARKER + ': the stream of the last packet discarded, and the\n'
    '         * timestamp of the one after it. */\n'
    '        int mak_stream = -1;\n'
    '        int64_t mak_dts = AV_NOPTS_VALUE;\n'
    '        /* Make sure we\'ve got one buffered packet from each open playlist\n'
)

UNTIMED = (
    '                    if (pls->pkt->dts == AV_NOPTS_VALUE) {\n'
    '                        pls->seek_timestamp = AV_NOPTS_VALUE;\n'
)

UNTIMED_NEW = (
    '                    /* ' + MARKER + ': counted from the one discarded before. */\n'
    '                    if (pls->pkt->dts == AV_NOPTS_VALUE &&\n'
    '                        pls->pkt->stream_index == mak_stream)\n'
    '                        pls->pkt->pts = pls->pkt->dts = mak_dts;\n'
    + UNTIMED
)

DISCARD = (
    '                        pls->seek_timestamp = AV_NOPTS_VALUE;\n'
    '                        break;\n'
    '                    }\n'
    '                }\n'
    '                av_packet_unref(pls->pkt);\n'
)

DISCARD_NEW = (
    '                        pls->seek_timestamp = AV_NOPTS_VALUE;\n'
    '                        break;\n'
    '                    }\n'
    '                    mak_stream = pls->pkt->stream_index; /* ' + MARKER + ' */\n'
    '                    mak_dts = mak_next_dts(pls, pls->pkt);\n'
    '                }\n'
    '                av_packet_unref(pls->pkt);\n'
)


def apply(p):
    p.edits(HLS, [
        ('mak_next_dts', READ_PACKET, READ_PACKET_NEW),
        ('hls_read_packet playlists', PLAYLIST, PLAYLIST_NEW),
        ('hls_read_packet untimed packet', UNTIMED, UNTIMED_NEW),
        ('hls_read_packet discarded packet', DISCARD, DISCARD_NEW),
    ])


anchor.main(apply, 'patch_ffmpeg_hls_seek', marker=MARKER,
            usage='<ffmpeg_src_dir>')
