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

V2: hls.c no longer skipped a segment lost to the network, but ended the
reading with its error, so that a seek read it again.

V3: that is an option of both demuxers, mak_network_hold (off by default:
they skip and count as above, as upstream plays). mpv sets it with
network-hold (patch_network_hold.py). With it, what was lost to the network,
a block or the server (every error but a cancel and those mak_open_cause()
of mpv takes for the content of a file, which stay skipped; the end of the
file only at the open, where http.c gives it for a connection closed before
the reply, handed on as ECONNRESET) ends the reading with its error, is not
counted, and is read again:

  - in HLS a segment, its init section (EXT-X-MAP) and the reload of a live
    playlist. V2 held segments alone: fragmented MP4 whose init section
    failed after a seek, and a live stream whose playlist failed once, ended
    as at the end of the file;
  - in DASH a fragment and its init section, which V2 skipped;
  - a seek reads on from where it goes. A live playlist or manifest cannot
    seek: the read after the one that gave the error reads the playlist and
    the segment again from its start, and the caller drops the packets it
    has. A segment that left the playlist in the meantime is skipped as for
    a client that fell behind;
  - raw audio (ADTS, MP3, AC-3) with no ID3 timestamp has no time of its
    own, and libavformat counted it from zero after a seek: the packets of
    the segment were taken for ones before the target, and dropped up to it
    a second time. The clock now starts at the segment, where that started
    when it was read, or at the durations of the playlist. This one holds
    with the option off too: it is a seek of upstream that loses audio.

V4: an EVENT playlist that is not finished, such as a transcode under way,
starts at its first segment. Upstream begins at the third from the end, as
for a live one, and a player had to seek back.

V5 (libmpv-r38): with mak_network_hold a segment is lost only when someone
chose so, or when it was never there. What is said of errors does not hold with
the option off.

  - A segment or an init section that the server refuses (400, 404, 410 and
    the other 4xx that say nothing else) is asked for four times in all, over
    2.5 s: a server that converts the track may be about to have it. V4
    skipped it at once, and a session that had ended on the server lost the
    whole rest of the track, segment after segment. Once a segment was read it
    asks only while the client has half a second left to play, when that
    tells (control_message_cb): what a track lacks for good makes no silence.
    Still refused, the
    reading ends before it with AVERROR_MAK_SOURCE_GONE. A seek asks again;
    with the option mak_may_skip set, it is skipped and counted. A seek with
    mak_read_on, which reads on from where the reading stopped, passes over
    what was skipped with no request, and over what is refused behind the
    place it reached at the first refusal; any other asks for all. The segment
    after one that the caller skipped is asked for once: refused too, the
    reading ends at once, and the caller may open the source again where the
    first one was missing. A read on with no skip asks four times there. A
    first segment refused fails the open at once. With mak_may_skip the open
    looks for the first one that is there, up to fifty further on, and skips
    those before it, in each variant: a track without its beginning starts
    with no wait. With none there it asks for the first one again, as above,
    since the server may still be making the track. So it does for an init
    section in any open. The last of several in a finished list is skipped
    with no question: the count of a manifest is often rounded up. After two
    that the caller skipped it is the rest of the track: the reading ends with
    AVERROR_HTTP_NOT_FOUND, the error of a file, as there is nothing to skip
    to. A live list goes on past it, as before.
  - A variant of an HLS stream that the server does not have, or refuses for
    another reason, is left out when another one with audio opens. Upstream
    the whole open fails, which mpv made up for with a playlist of the
    variants. Of one whose segments are not there only the open with
    mak_may_skip knows. Once another one is open nothing is waited for.
  - After any other answer (401, 403, 408, 425, 429, 5xx, redirects without
    end) the reading ends at the first one, whatever seg_max_retry says, and
    a request refused on a connection kept open is not sent again on a new
    one: the caller spaces the attempts, for as long as the server asks.
  - A web page that opens in place of a segment (a login, a captive portal)
    counts as a 403. It was read as audio, and the rest of the track was lost
    in silence.
  - A segment that an HLS playlist marks with EXT-X-GAP is not there: no
    request for it, and it does not count as lost but in gap_segments, an
    option like skipped_segments: for whoever joins what was read it is a hole
    too.
  - The list tells where a segment starts. Upstream takes the first packet for
    the start of the file, in HLS and in DASH: with its first segment missing
    a file was early by as much from there on, and a seek read one segment too
    early. The start time is now that of the list. Raw audio goes on past a
    segment that is not there by its duration in the list.
  - A time of raw audio, from the ID3 tag of a segment or from the list, is for
    the packets of that segment. Upstream took a tag as soon as it read it,
    while packets of the segments before were still to come out of the
    sub-demuxer, which reads ahead to probe: with segments of up to some
    seconds the file started at the time of a later one, and went back.
  - A segment of raw audio may begin with an ID3 tag without a time, and one of
    MP3 with the frame that holds the length of a file. Neither is sound.
    Upstream handed them on after the first segment: the clock of the file
    gained a frame at each, and a seek back into a segment found its packets at
    another time than before, so a player that reads on dropped or repeated as
    many of them. HLS takes the tag of the first segment itself, and the MP3
    demuxer wrote over what it had kept, and never freed it.
  - DASH ends with the end of the file, not with an error, when its last
    fragments are not there.

  - A list that a server goes on adding to is loaded again and again: a live
    playlist, an EVENT one, a dynamic manifest. Refused, it is asked for as a
    segment is, and then the reading ends with AVERROR_HTTP_NOT_FOUND, the
    code of a file that is gone: it has no segment to skip. V4 ended the file
    there, as at the end of the playlist, and the DASH demuxer read on from the
    manifest it had, or asked for it 100 times and ended. The exported option
    mak_growing of HLS says that the duration at the open is not the one of
    the whole file. The init section of a live list follows the same rule. A
    web page in place of the list counts as a 403; a manifest that a server
    calls text/html is still read.

Left as upstream: the DASH demuxer does not see a dynamic manifest turn
static. It asks for fragments past the end, about a hundred, and fails.

The rule is one for both demuxers, in libavformat/mak_segments.h
(segment_skips/mak_segments.h), which this patch adds.

The error is kept in struct playlist (struct representation in DASH), as
the sub-demuxer gives AVERROR_EOF or an error of its own for it.

MARKER-guarded: MAK_SEGMENT_SKIPS_V5 in every inserted hunk.

Usage:
    python3 patch_ffmpeg_segment_skips.py <ffmpeg_src_dir>
"""
import sys
from pathlib import Path

sys.dont_write_bytecode = True
sys.path.insert(0, str(Path(__file__).resolve().parents[1] / '_lib'))
import anchor  # noqa: E402


MARKER = 'MAK_SEGMENT_SKIPS_V5'

HLS = 'libavformat/hls.c'
DASH = 'libavformat/dashdec.c'

# The option, the same in both demuxers. FLAGS is the demuxer's
# AV_OPT_FLAG_DECODING_PARAM.
OPTION = (
    '    /* ' + MARKER + ' */\n'
    '    {"mak_network_hold", "Hand on the error of what the network lost instead of skipping it",\n'
    '        OFFSET(mak_network_hold), AV_OPT_TYPE_BOOL, {.i64 = 0}, 0, 1, FLAGS},\n'
    '    {"mak_may_skip", "Skip refused segments: at the open the first ones, or the one a seek goes back to",\n'
    '        OFFSET(mak_may_skip), AV_OPT_TYPE_BOOL, {.i64 = 0}, 0, 1, FLAGS},\n'
    '    {"mak_read_on", "A seek reads on from where the reading stopped: what was skipped stays so",\n'
    '        OFFSET(mak_read_on), AV_OPT_TYPE_BOOL, {.i64 = 0}, 0, 1, FLAGS},\n'
    '    {"skipped_segments", "Segments lost to an error, in whole or in part (exported)",\n'
    '        OFFSET(skipped_segments), AV_OPT_TYPE_INT64, {.i64 = 0}, 0, INT64_MAX,\n'
    '        FLAGS | AV_OPT_FLAG_EXPORT | AV_OPT_FLAG_READONLY},\n'
)

HLS_OPTION = OPTION + (
    '    {"gap_segments", "Segments passed over that the playlist says are not there (exported)",\n'
    '        OFFSET(gap_segments), AV_OPT_TYPE_INT64, {.i64 = 0}, 0, INT64_MAX,\n'
    '        FLAGS | AV_OPT_FLAG_EXPORT | AV_OPT_FLAG_READONLY},\n'
    '    {"mak_growing", "The duration is the one of an EVENT playlist that had not ended at the open (exported)",\n'
    '        OFFSET(mak_growing), AV_OPT_TYPE_BOOL, {.i64 = 0}, 0, 1,\n'
    '        FLAGS | AV_OPT_FLAG_EXPORT | AV_OPT_FLAG_READONLY},\n'
)


# ─── hls.c ─────────────────────────────────────────────────────────────

HLS_CONTEXT = (
    '    HLSCryptoContext  crypto_ctx;\n'
    '} HLSContext;\n'
)

HLS_CONTEXT_NEW = (
    '    HLSCryptoContext  crypto_ctx;\n'
    '    /* ' + MARKER + ': the options. */\n'
    '    int mak_network_hold;\n'
    '    int mak_may_skip;\n'
    '    int mak_may_open; /* as it was set at the open, for each variant */\n'
    '    int mak_plays;    /* a playlist with audio opened */\n'
    '    int mak_left_out; /* the error of the first one left out, or 0 */\n'
    '    int mak_read_on;\n'
    '    int64_t skipped_segments;\n'
    '    int64_t gap_segments;\n'
    '    int mak_growing;\n'
    '} HLSContext;\n'
)

# Each variant looks for its first segment: the one before it may have used
# mak_may_skip.
HLS_VARIANT = (
    '        pls->needed = 1;\n'
    '        pls->parent = s;\n'
)

HLS_VARIANT_NEW = HLS_VARIANT + (
    '        c->mak_may_skip = c->mak_may_open |= c->mak_may_skip; /* ' + MARKER + ' */\n'
)

# One that its server does not have is left out (mak_leave_out() of
# segment_skips/hls_hold_insert.c).
HLS_PROBED = (
    '                pls->ctx = NULL;\n'
    '                av_free(url);\n'
    '                return ret;\n'
)

HLS_PROBED_NEW = (
    '                pls->ctx = NULL;\n'
    '                av_free(url);\n'
    '                if (mak_leave_out(pls, c, ret)) /* ' + MARKER + ' */\n'
    '                    continue;\n'
    '                return ret;\n'
)

HLS_SUB_OPEN = (
    '        ret = avformat_open_input(&pls->ctx, pls->segments[0]->url, in_fmt, &options);\n'
    '        av_dict_free(&options);\n'
    '        if (ret < 0)\n'
    '            return ret;\n'
)

HLS_SUB_OPEN_NEW = (
    '        ret = avformat_open_input(&pls->ctx, pls->segments[0]->url, in_fmt, &options);\n'
    '        av_dict_free(&options);\n'
    '        if (ret < 0 && mak_leave_out(pls, c, ret)) /* ' + MARKER + ' */\n'
    '            continue;\n'
    '        if (ret < 0)\n'
    '            return ret;\n'
)

HLS_ALL_OPEN = (
    '        add_metadata_from_renditions(s, pls, AVMEDIA_TYPE_SUBTITLE);\n'
    '    }\n'
    '\n'
)

HLS_ALL_OPEN_NEW = (
    '        add_metadata_from_renditions(s, pls, AVMEDIA_TYPE_SUBTITLE);\n'
    '        /* ' + MARKER + ': its streams can come later. */\n'
    '        c->mak_plays |= pls->has_noheader_flag && !pls->n_main_streams;\n'
    '        for (int n = 0; n < pls->n_main_streams; n++)\n'
    '            c->mak_plays |= pls->main_streams[n]->codecpar->codec_type == AVMEDIA_TYPE_AUDIO;\n'
    '    }\n'
    '    if (c->mak_left_out && !c->mak_plays) /* ' + MARKER + ' */\n'
    '        return c->mak_left_out;\n'
    '\n'
)

HLS_DURATION = (
    '        s->duration = duration;\n'
    '    }\n'
    '\n'
    '    /* Associate renditions with variants */\n'
)

HLS_DURATION_NEW = (
    '        s->duration = duration;\n'
    '        c->mak_growing = !c->variants[0]->playlists[0]->finished; /* ' + MARKER + ' */\n'
    '    }\n'
    '\n'
    '    /* Associate renditions with variants */\n'
)

HLS_PLAYLIST = (
    '    AVDictionary *timed_id3_metadata;\n'
    '    int timed_id3_stream_index;\n'
    '};\n'
)

HLS_PLAYLIST_NEW = (
    '    AVDictionary *timed_id3_metadata;\n'
    '    int timed_id3_stream_index;\n'
    '    /* ' + MARKER + ': the segments that do not come; whether the\n'
    '     * sub-demuxer got something of the segment being read. */\n'
    '    MAKSegments mak;\n'
    '    int mak_seg_given;\n'
    '    /* The duration (AV_TIME_BASE) of what the list has before the first\n'
    '     * segment read, and of the segments passed over since the last one. */\n'
    '    int64_t mak_before;\n'
    '    int64_t mak_passed;\n'
    '    /* Of raw audio (struct mak_mark): the segments read whose first packet\n'
    '     * did not come out yet, and the time in the tag and the duration of a\n'
    '     * cut one for the next of them. */\n'
    '    AVFifo *mak_marks;\n'
    '    int64_t mak_id3;\n'
    '    int64_t mak_cut;\n'
    '    /* Where its last segment started (as in struct segment) and its number;\n'
    '     * its clock when the error was handed on; where the next segment starts\n'
    '     * when the input starts over, or AV_NOPTS_VALUE: the clock goes on;\n'
    '     * what the time of the packets of the sub-demuxer lacks. */\n'
    '    int64_t mak_start;\n'
    '    int64_t mak_start_seq;\n'
    '    int64_t mak_clock;\n'
    '    int64_t mak_base;\n'
    '    int64_t mak_shift;\n'
    '};\n'
)

HLS_INCLUDE = '#include "avformat.h"\n'

HLS_INCLUDE_NEW = HLS_INCLUDE + (
    '#include "avformat_internal.h"  /* ' + MARKER + ': is_relative() */\n'
    '#include "mak_segments.h"\n'
)

HLS_FIFO = '#include "libavutil/dict.h"\n'

HLS_FIFO_NEW = HLS_FIFO + '#include "libavutil/fifo.h"  /* ' + MARKER + ' */\n'

HLS_NEW_PLAYLIST = '    pls->timed_id3_stream_index = -1;\n'

HLS_NEW_PLAYLIST_NEW = HLS_NEW_PLAYLIST + (
    '    pls->mak_start = pls->mak_clock = pls->mak_base = pls->mak_id3 = AV_NOPTS_VALUE; /* ' + MARKER + ' */\n'
)

HLS_FREE_PLAYLIST = (
    '        av_freep(&pls->id3_buf);\n'
    '        av_dict_free(&pls->id3_initial);\n'
)

HLS_FREE_PLAYLIST_NEW = '        av_fifo_freep2(&pls->mak_marks); /* ' + MARKER + ' */\n' + HLS_FREE_PLAYLIST

# The tag is of the segment, not of the packets before it that are still to come
# out (mak_place()).
HLS_ID3 = (
    '        pls->id3_mpegts_timestamp = timestamp;\n'
    '        pls->id3_offset = 0;\n'
)

HLS_ID3_NEW = '        pls->mak_id3 = timestamp; /* ' + MARKER + ' */\n'

HLS_ID3_KNOWN = (
    '        pls->is_id3_timestamped = (pls->id3_mpegts_timestamp != AV_NOPTS_VALUE);\n'
)

HLS_ID3_KNOWN_NEW = HLS_ID3_KNOWN.replace('id3_mpegts_timestamp', 'mak_id3').replace(
    ';\n', '; /* ' + MARKER + ' */\n')

HLS_SEGMENT = (
    '    /* associated Media Initialization Section, treated as a segment */\n'
    '    struct segment *init_section;\n'
)

HLS_SEGMENT_NEW = HLS_SEGMENT + (
    '    /* ' + MARKER + ': where the raw audio of the segment started when\n'
    '     * it was read, in the time base of its stream; AV_NOPTS_VALUE before. */\n'
    '    int64_t mak_start;\n'
    '    int mak_gap; /* the playlist says that it is not there (EXT-X-GAP) */\n'
)

HLS_NEW_SEGMENT = (
    '                if (has_iv) {\n'
    '                    memcpy(seg->iv, iv, sizeof(iv));\n'
)

HLS_NEW_SEGMENT_NEW = (
    '                seg->mak_start = AV_NOPTS_VALUE; /* ' + MARKER + ' */\n'
    '                seg->mak_gap = mak_gap && c->mak_network_hold;\n'
    '                mak_gap = 0;\n'
    + HLS_NEW_SEGMENT
)

HLS_GAP_VAR = '    int time_offset_flag = 0;\n    int finished = 0;\n'

HLS_GAP_VAR_NEW = HLS_GAP_VAR + '    int mak_gap = 0; /* ' + MARKER + ' */\n'

# RFC 8216bis 4.4.4.7: the segment that follows is absent, not to be loaded.
HLS_GAP = '        } else if (av_strstart(line, "#EXTINF:", &ptr)) {\n'

HLS_GAP_NEW = (
    '        } else if (!strcmp(line, "#EXT-X-GAP")) { /* ' + MARKER + ' */\n'
    '            mak_gap = 1;\n'
    + HLS_GAP
)

HLS_CONTINUES = '           next->init_section == cur->init_section &&\n'

HLS_CONTINUES_NEW = (
    '           !next->mak_gap && /* ' + MARKER + ' */\n'
    + HLS_CONTINUES
)

# Where both demuxers open a segment and an init section.
HLS_INPUT = (
    '            ff_format_io_close(pls->parent, in);\n'
    '        }\n'
    '    }\n'
    '\n'
)

HLS_INPUT_NEW = HLS_INPUT + (
    '    /* ' + MARKER + ': a web page is no segment. Blocked, as with a 403. */\n'
    '    if (ret >= 0 && c->mak_network_hold && mak_segment_page(*in)) {\n'
    '        ff_format_io_close(pls->parent, in);\n'
    '        ret = AVERROR_HTTP_FORBIDDEN;\n'
    '    }\n'
    '\n'
)

DASH_INPUT = '    ret = open_url(pls->parent, &pls->input, url, &c->avio_opts, opts, NULL);\n'

DASH_INPUT_NEW = DASH_INPUT + (
    '    /* ' + MARKER + ': a web page is no segment. Blocked, as with a 403. */\n'
    '    if (ret >= 0 && c->mak_network_hold && mak_segment_page(pls->input)) {\n'
    '        ff_format_io_close(pls->parent, &pls->input);\n'
    '        ret = AVERROR_HTTP_FORBIDDEN;\n'
    '    }\n'
)

# The helpers go before it (segment_skips/hls_hold_insert.c).
HLS_RELOAD_FUNC = 'static int reload_playlist(struct playlist *v, HLSContext *c)\n'

HLS_RELOAD = '            if ((ret = parse_playlist(c, v->url, v, NULL)) < 0) {\n'

HLS_RELOAD_NEW = '            if ((ret = mak_reload(v, c)) < 0) { /* ' + MARKER + ' */\n'

# At the first line, where nothing of the playlist was replaced yet. The page is
# left where it is, with its connection.
HLS_PAGE = (
    '    ff_get_chomp_line(in, line, sizeof(line));\n'
    '    if (strcmp(line, "#EXTM3U")) {\n'
)

HLS_PAGE_NEW = (
    '    /* ' + MARKER + ': a web page is no playlist. Blocked, as with a 403. */\n'
    '    if (pls && c->mak_network_hold && mak_segment_page(in)) {\n'
    '        if (in == c->playlist_pb) {\n'
    '            c->playlist_pb = NULL;\n'
    '            close_in = 1;\n'
    '        }\n'
    '        ret = AVERROR_HTTP_FORBIDDEN;\n'
    '        goto fail;\n'
    '    }\n'
    '\n'
    + HLS_PAGE
)

# The playlist too is asked for once more on a new connection.
HLS_LIST_KEEPALIVE = (
    '        ret = open_url_keepalive(c->ctx, &c->playlist_pb, url, NULL);\n'
    '        if (ret == AVERROR_EXIT) {\n'
)

HLS_LIST_KEEPALIVE_NEW = (
    '        ret = open_url_keepalive(c->ctx, &c->playlist_pb, url, NULL);\n'
    '        /* ' + MARKER + ' */\n'
    '        if (ret == AVERROR_EXIT || (ret < 0 && !mak_segment_retry(c->mak_network_hold, ret))) {\n'
)

HLS_INIT = (
    '        ret = update_init_section(v, seg);\n'
    '        if (ret)\n'
    '            return ret;\n'
)

HLS_INIT_NEW = (
    '        if (mak_skip(v, c)) /* ' + MARKER + ' */\n'
    '            goto restart;\n'
    '        ret = update_init_section(v, seg);\n'
    '        if (ret) {\n'
    '            if (mak_init_refused(v, c, &ret) > 0)\n'
    '                goto restart;\n'
    '            mak_hold(v, c, &ret, 1); /* ' + MARKER + ' */\n'
    '            return ret;\n'
    '        }\n'
    '        v->mak_seg_given = 0;\n'
)

HLS_RETRIES = '            if (segment_retries >= c->seg_max_retry) {\n'

HLS_RETRIES_NEW = (
    '            /* ' + MARKER + ': seg_max_retry is for a request that no\n'
    '             * server answered. */\n'
    '            int again = mak_refused(v, c, 0, &ret);\n'
    '            if (again < 0)\n'
    '                return ret;\n'
    '            if (again > 0)\n'
    '                goto restart;\n'
    '            if (segment_retries >= c->seg_max_retry ||\n'
    '                (mak_segment_class(ret, 1) == MAK_SEGMENT_HELD &&\n'
    '                 !mak_segment_retry(c->mak_network_hold, ret))) {\n'
    '                /* ' + MARKER + ': lost to the network, not skipped. */\n'
    '                if (mak_hold(v, c, &ret, 1))\n'
    '                    return ret;\n'
)

HLS_READ_START = (
    '    int segment_retries = 0;\n'
    '    struct segment *seg;\n'
    '\n'
)

HLS_READ_START_NEW = HLS_READ_START + (
    '    /* ' + MARKER + ': a sub-demuxer reads on after an error. */\n'
    '    if (v->mak.error && c->mak_network_hold)\n'
    '        return v->mak.error;\n'
    '\n'
)

HLS_OPENED = (
    '        segment_retries = 0;\n'
    '        just_opened = 1;\n'
)

HLS_OPENED_NEW = HLS_OPENED + (
    '        mak_opened(v, c); /* ' + MARKER + ' */\n'
)

# The next segment, asked for while the one before it is read: upstream asks
# again at every read when it does not open.
HLS_AHEAD = '    if (c->http_multiple == 1 && !v->input_next_requested &&\n'

HLS_AHEAD_NEW = (
    '    if (c->http_multiple == 1 && !v->input_next_requested &&\n'
    '        mak_ahead(v, seg) && /* ' + MARKER + ' */\n'
)

HLS_AHEAD_FAILED = (
    '                   v->cur_seq_no + 1,\n'
    '                   v->index);\n'
)

HLS_AHEAD_FAILED_NEW = HLS_AHEAD_FAILED + (
    '            mak_ahead_failed(v, c, ret); /* ' + MARKER + ' */\n'
)

HLS_KEEPALIVE = (
    '            av_dict_free(&tmp);\n'
    '            return ret;\n'
    '        } else if (ret < 0) {\n'
    '            if (ret != AVERROR_EOF)\n'
)

HLS_KEEPALIVE_NEW = HLS_KEEPALIVE.replace(
    '(ret < 0) {\n', '(ret < 0 && mak_segment_retry(c->mak_network_hold, ret)) { /* ' + MARKER + ' */\n')

HLS_INIT_DATA = (
    '        v->init_sec_buf_read_offset += copy_size;\n'
    '        return copy_size;\n'
)

HLS_INIT_DATA_NEW = (
    '        v->init_sec_buf_read_offset += copy_size;\n'
    '        v->mak_seg_given = 1; /* ' + MARKER + ' */\n'
    '        return copy_size;\n'
)

HLS_DATA = '        if (just_opened && v->is_id3_timestamped != 0) {\n'

# A tag without a time is no sound either.
HLS_DATA_NEW = (
    '        v->mak_seg_given = 1; /* ' + MARKER + ' */\n'
    '        if (just_opened && (v->is_id3_timestamped != 0 || (v->ctx->iformat && mak_packed(v)))) {\n'
)

HLS_DATA_ID3 = (
    '            intercept_id3(v, buf, buf_size, &ret);\n'
    '        }\n'
)

HLS_DATA_ID3_NEW = HLS_DATA_ID3 + (
    '        if (just_opened && ret > 0)\n'
    '            mak_mark_start(v); /* ' + MARKER + ' */\n'
)

HLS_TIMING = (
    '                    /* stream_index check prevents matching picture attachments etc. */\n'
)

HLS_TIMING_NEW = (
    '                    if (mak_place(pls)) { /* ' + MARKER + ' */\n'
    '                        av_packet_unref(pls->pkt);\n'
    '                        continue;\n'
    '                    }\n'
    + HLS_TIMING
)

# What is not there before the first segment read counts in the start of the
# file, as upstream has it for an EVENT playlist, up to the segment that the
# sub-demuxer got to. Without it the file started at the first one it has.
HLS_TS_FIRST = (
    '                        pls->pkt->dts    != AV_NOPTS_VALUE) {\n'
    '                        int64_t seg_idx = pls->cur_seq_no - pls->start_seq_no;\n'
    '                        int64_t ts = av_rescale_q(pls->pkt->dts,\n'
)

HLS_TS_FIRST_NEW = (
    '                        mak_first_dts(pls) != AV_NOPTS_VALUE) { /* ' + MARKER + ' */\n'
    '                        int64_t ts = av_rescale_q(mak_first_dts(pls),\n'
)

HLS_TS_BEFORE = (
    '                        /* EVENT playlists preserve all segments from the start */\n'
    '                        if (pls->type == PLS_TYPE_EVENT)\n'
    '                            for (int64_t k = 0; k < seg_idx && k < pls->n_segments; k++)\n'
    '                                ts -= pls->segments[k]->duration;\n'
)

HLS_TS_BEFORE_NEW = '                        ts -= pls->mak_before; /* ' + MARKER + ' */\n'

HLS_START_TIME = (
    '                            if (pls->type == PLS_TYPE_EVENT)\n'
    '                                for (unsigned k = 0; k < s->nb_streams; k++) {\n'
)

HLS_START_TIME_NEW = HLS_START_TIME.replace(
    '== PLS_TYPE_EVENT)', '== PLS_TYPE_EVENT || pls->mak_before) /* ' + MARKER + ' */')

# The end of a segment, reached in every form of FFmpeg.
HLS_NEXT = (
    '    v->cur_seq_no++;\n'
    '\n'
    '    c->cur_seq_no = v->cur_seq_no;\n'
)

HLS_NEXT_NEW = (
    '    v->cur_seq_no++;\n'
    '    v->mak_seg_given = 0; /* ' + MARKER + ' */\n'
    '\n'
    '    c->cur_seq_no = v->cur_seq_no;\n'
)

HLS_READ_PACKET = 'static int hls_read_packet(AVFormatContext *s, AVPacket *pkt)\n'

HLS_BUFFERED = '        if (pls->needed && !pls->pkt->data) {\n'

HLS_BUFFERED_NEW = HLS_BUFFERED + (
    '            /* ' + MARKER + ' */\n'
    '            if (pls->mak.error && pls->mak.told && c->mak_network_hold &&\n'
    '                (s->ctx_flags & AVFMTCTX_UNSEEKABLE))\n'
    '                mak_read_again(pls);\n'
)

HLS_SUB_READ = '                    if (!avio_feof(&pls->pb.pub) && ret != AVERROR_EOF)\n'

HLS_SUB_READ_NEW = (
    '                    /* ' + MARKER + ': lost to the network, the playlist did\n'
    '                     * not end. */\n'
    '                    if (pls->mak.error) {\n'
    '                        pls->mak.told = 1;\n'
    '                        pls->mak_clock = mak_raw_audio(pls) ? mak_get_clock(pls) : AV_NOPTS_VALUE;\n'
    '                        return pls->mak.error;\n'
    '                    }\n'
    + HLS_SUB_READ
)

HLS_SEEK_RESET = '        pb->eof_reached = 0;\n'

HLS_SEEK_RESET_NEW = HLS_SEEK_RESET + (
    '        pb->error = 0; /* ' + MARKER + ' */\n'
    '        mak_segment_reset(&pls->mak, c->mak_read_on, &c->mak_may_skip, &c->skipped_segments);\n'
    '        pls->mak_seg_given = 0;\n'
    '        int64_t mak_est = seg_start_ts;\n'
)

HLS_SEEK_OTHER = (
    '            find_timestamp_in_playlist(c, pls, seek_timestamp, &pls->cur_seq_no, NULL);\n'
)

HLS_SEEK_OTHER_NEW = (
    '            mak_est = AV_NOPTS_VALUE; /* ' + MARKER + ' */\n'
    '            find_timestamp_in_playlist(c, pls, seek_timestamp, &pls->cur_seq_no, &mak_est);\n'
)

HLS_SEEK_LAST = '        pls->last_seq_no = pls->cur_seq_no;\n'

HLS_SEEK_LAST_NEW = HLS_SEEK_LAST + (
    '        mak_seek_clock(pls, mak_est); /* ' + MARKER + ' */\n'
)

HLS_SKIP = (
    'failed too many times, skipping\\n",\n'
    '                       v->cur_seq_no,\n'
    '                       v->index);\n'
    '                v->cur_seq_no++;\n'
)

HLS_SKIP_NEW = HLS_SKIP + (
    '                v->mak_passed += seg->duration;\n'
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
    '    if (mak_hold(v, c, &ret, 0)) {\n'
    '        av_log(v->parent, AV_LOG_WARNING,\n'
    '               "Segment %"PRId64" of playlist %d ended on a network error: %s\\n",\n'
    '               v->cur_seq_no, v->index, av_err2str(ret));\n'
    '        ff_format_io_close(v->parent, &v->input);\n'
    '        return ret;\n'
    '    }\n'
    '    /* ' + MARKER + ': the reading ended on an error and not at the end\n'
    '     * of the segment, whose rest is lost. */\n'
    '    if (ret < 0 && ret != AVERROR_EOF && ret != AVERROR_EXIT) {\n'
    '        av_log(v->parent, AV_LOG_WARNING,\n'
    '               "Segment %"PRId64" of playlist %d ended on a read error: %s\\n",\n'
    '               v->cur_seq_no, v->index, av_err2str(ret));\n'
    '        v->mak_cut = seg->duration;\n'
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

DASH_INCLUDE = '#include "dash.h"\n'

DASH_INCLUDE_NEW = DASH_INCLUDE + (
    '#include "mak_segments.h"  /* ' + MARKER + ' */\n'
)

# Of patch_ffmpeg_dash_keepalive.py.
DASH_KEEPALIVE = '            if (ret < 0 && ret != AVERROR_EXIT) {\n'

DASH_KEEPALIVE_NEW = (
    '            if (ret < 0 && ret != AVERROR_EXIT &&\n'
    '                mak_segment_retry(c->mak_network_hold, ret)) { /* ' + MARKER + ' */\n'
)

DASH_OPENED = '        v->n_open_failures = 0;\n'

DASH_OPENED_NEW = DASH_OPENED + '        mak_opened(v, c); /* ' + MARKER + ' */\n'

DASH_PACKET = '            pkt->stream_index += cur->stream_index;\n'

DASH_PACKET_NEW = DASH_PACKET + '            mak_start_time(s, cur, pkt); /* ' + MARKER + ' */\n'

# A manifest begins with the same character, and some servers call it text/html:
# only one that does not parse is a page.
DASH_PAGE = '    av_bprint_init(&buf, 0, INT_MAX); // xmlReadMemory uses integer bufsize\n'

DASH_PAGE_NEW = (
    '    /* ' + MARKER + ' */\n'
    '    int mak_page = close_in && c->mak_network_hold && mak_segment_page(in);\n'
    '\n'
    + DASH_PAGE
)

DASH_PAGE_END = (
    '    av_bprint_finalize(&buf, NULL);\n'
    '    if (close_in) {\n'
)

DASH_PAGE_END_NEW = (
    '    /* ' + MARKER + ': a web page is no manifest. Blocked, as with a 403. */\n'
    '    if (ret == AVERROR_INVALIDDATA && mak_page)\n'
    '        ret = AVERROR_HTTP_FORBIDDEN;\n'
    + DASH_PAGE_END
)

DASH_CONTEXT = '} DASHContext;\n'

DASH_CONTEXT_NEW = (
    '    /* ' + MARKER + ': the options. */\n'
    '    int mak_network_hold;\n'
    '    int mak_may_skip;\n'
    '    int mak_may_open; /* as it was set at the open, for each variant */\n'
    '    int mak_read_on;\n'
    '    int64_t skipped_segments;\n'
    + DASH_CONTEXT
)

# As HLS_VARIANT.
DASH_VARIANT = (
    '    pls->parent = s;\n'
    '    pls->cur_seq_no = calc_cur_seg_no(s, pls);\n'
)

DASH_VARIANT_NEW = (
    '    DASHContext *c = s->priv_data; /* ' + MARKER + ' */\n'
    '    c->mak_may_skip = c->mak_may_open |= c->mak_may_skip;\n'
    + DASH_VARIANT
)

# The flag that counts a fragment once: after a read error read_data() can
# be called again on the same input (avio_feof() retries the read).
DASH_REP = '    int is_restart_needed;\n'

DASH_REP_NEW = DASH_REP + (
    '    int read_error_counted;  /* ' + MARKER + ' */\n'
    '    MAKSegments mak;         /* ' + MARKER + ' */\n'
    '    int mak_ended;           /* ' + MARKER + ': read to its end */\n'
    '    int64_t mak_before;      /* ' + MARKER + ': what the manifest has before\n'
    '                              * the first fragment read (AV_TIME_BASE) */\n'
)

# The opening of the next fragment, in both forms of read_data() (with and
# without patch_ffmpeg_dash_keepalive.py).
DASH_OPEN = (
    '        free_fragment(&v->cur_seg);\n'
    '        v->cur_seg = get_current_fragment(v);\n'
)

DASH_OPEN_NEW = (
    '        v->read_error_counted = 0; /* ' + MARKER + ' */\n'
    '        while (mak_segment_skip(v->parent, &v->mak, &v->cur_seq_no));\n'
    + DASH_OPEN
)

# A fragment that does not open is skipped. From FFmpeg 8.1.3 dashdec.c
# gives up after max_reload such fragments in a row and ends the stream:
# the fragment is lost there too, so it is counted before that check.
DASH_SKIP_WARNING = (
    '            av_log(v->parent, AV_LOG_WARNING, "Failed to open fragment of playlist\\n");\n'
)

# Before the count of the fragment, in both forms below.
DASH_HOLD_OPEN = (
    '            int again = mak_refused(v, c, 0, &ret); /* ' + MARKER + ' */\n'
    '            if (again > 0)\n'
    '                goto restart;\n'
    '            if (again < 0)\n'
    '                goto end;\n'
    '            if (mak_hold(v, c, &ret, 1)) /* ' + MARKER + ' */\n'
    '                goto end;\n'
)

DASH_SKIP = DASH_SKIP_WARNING + (
    '            v->cur_seq_no++;\n'
)

DASH_SKIP_NEW = DASH_SKIP_WARNING + DASH_HOLD_OPEN + (
    '            v->cur_seq_no++;\n'
    '            c->skipped_segments++; /* ' + MARKER + ' */\n'
)

DASH_SKIP_813 = DASH_SKIP_WARNING + (
    '            if (++v->n_open_failures > c->max_reload) {\n'
)

DASH_SKIP_813_NEW = DASH_SKIP_WARNING + DASH_HOLD_OPEN + (
    '            c->skipped_segments++; /* ' + MARKER + ' */\n'
) + DASH_SKIP_813[len(DASH_SKIP_WARNING):]

DASH_READ = (
    '    ret = read_from_url(v, v->cur_seg, buf, buf_size);\n'
    '    if (ret > 0)\n'
    '        goto end;\n'
)

DASH_READ_NEW = DASH_READ + (
    '\n'
    '    if (mak_hold(v, c, &ret, 0)) /* ' + MARKER + ' */\n'
    '        goto end;\n'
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

# The helpers go before it (segment_skips/dash_hold_insert.c).
DASH_FRAGMENT = 'static struct fragment *get_current_fragment(struct representation *pls)\n'

# Upstream reads on from the manifest it has, or ends the stream after
# max_reload of them, whatever the server says.
DASH_REFRESH = (
    '                return NULL;\n'
    '            }\n'
    '            refresh_manifest(pls->parent);\n'
)

DASH_REFRESH_NEW = (
    '                return NULL;\n'
    '            }\n'
    '            if (mak_refresh(pls, c) < 0) /* ' + MARKER + ' */\n'
    '                return NULL;\n'
)

DASH_CAN_REFRESH = (
    '        if (can_refresh) {\n'
    '            refresh_manifest(pls->parent);\n'
    '        }\n'
)

DASH_CAN_REFRESH_NEW = (
    '        if (can_refresh && mak_refresh(pls, c) < 0) /* ' + MARKER + ' */\n'
    '            return NULL;\n'
)

DASH_READ_START = (
    '    DASHContext *c = v->parent->priv_data;\n'
    '\n'
    'restart:\n'
)

DASH_READ_START_NEW = (
    '    DASHContext *c = v->parent->priv_data;\n'
    '\n'
    '    /* ' + MARKER + ': a probe reads on after an error. */\n'
    '    if (v->mak.error)\n'
    '        return v->mak.error;\n'
    '\n'
    'restart:\n'
)

DASH_INIT = (
    '        ret = update_init_section(v);\n'
    '        if (ret)\n'
    '            goto end;\n'
)

DASH_INIT_NEW = (
    '        ret = update_init_section(v);\n'
    '        if (ret) {\n'
    '            if (mak_init_refused(v, c, &ret) > 0) /* ' + MARKER + ' */\n'
    '                goto restart;\n'
    '            mak_hold(v, c, &ret, 1); /* ' + MARKER + ' */\n'
    '            goto end;\n'
    '        }\n'
)

DASH_RECHECK = '        if (needed && !pls->ctx) {\n'

DASH_RECHECK_NEW = (
    '        /* ' + MARKER + ': one lost to the network, or read to its end, is\n'
    '         * no new choice. */\n'
    '        if (needed && !pls->ctx && !pls->mak.error && !pls->mak_ended) {\n'
)

DASH_READ_PACKET = 'static int dash_read_packet(AVFormatContext *s, AVPacket *pkt)\n'

DASH_RECHECKED = '    recheck_discard_flags(s, c->subtitles, c->n_subtitles);\n'

DASH_RECHECKED_NEW = DASH_RECHECKED + (
    '\n'
    '    /* ' + MARKER + ' */\n'
    '    if ((ret = mak_check_errors(s, c->videos, c->n_videos)) < 0 ||\n'
    '        (ret = mak_check_errors(s, c->audios, c->n_audios)) < 0 ||\n'
    '        (ret = mak_check_errors(s, c->subtitles, c->n_subtitles)) < 0)\n'
    '        return ret;\n'
)

DASH_SUB_READ = '        if (cur->is_restart_needed) {\n'

DASH_SUB_READ_NEW = (
    '        /* ' + MARKER + ': lost to the network, the stream did not end. */\n'
    '        if (cur->mak.error) {\n'
    '            cur->mak.told = 1;\n'
    '            return cur->mak.error;\n'
    '        }\n'
    + DASH_SUB_READ
)

DASH_REOPENED = (
    '            ret = reopen_demux_for_component(s, cur);\n'
    '        } else if (ret == AVERROR_EOF) {\n'
)

DASH_REOPENED_NEW = (
    '            ret = reopen_demux_for_component(s, cur);\n'
    '            /* ' + MARKER + ' */\n'
    '            if (ret < 0 && cur->mak.error) {\n'
    '                cur->mak.told = 1;\n'
    '                return cur->mak.error;\n'
    '            }\n'
    '            /* The last fragments were not there: the end, and no error. */\n'
    '            if (ret < 0 && c->mak_network_hold && !c->is_live &&\n'
    '                cur->cur_seq_no > cur->last_seq_no)\n'
    '                ret = AVERROR_EOF;\n'
    '        } else if (ret == AVERROR_EOF) {\n'
)

DASH_SEEK_SINGLE = (
    '        ff_read_frame_flush(pls->ctx);\n'
    '        return av_seek_frame(pls->ctx, -1, seek_pos_msec * 1000, flags);\n'
)

DASH_SEEK_SINGLE_NEW = (
    '        /* ' + MARKER + ': it failed to open. */\n'
    '        if (!pls->ctx && (ret = reopen_demux_for_component(s, pls)) < 0)\n'
    '            return ret;\n'
    + DASH_SEEK_SINGLE
)

DASH_READ_SEEK = (
    'static int dash_read_seek(AVFormatContext *s, int stream_index, int64_t timestamp, int flags)\n'
)

DASH_READ_SEEK_NEW = (
    '/* ' + MARKER + ': a representation lost to the network, or read to its\n'
    ' * end, has no demuxer and opens again. One whose streams are all discarded\n'
    ' * by now is closed, as the next read would do: it asks for nothing. An error\n'
    ' * of the network is the one of the next read, as in hls.c: a caller that\n'
    ' * seeks again after a failed seek would ask once more. */\n'
    'static int mak_seek(AVFormatContext *s, struct representation *pls, int64_t seek_pos_msec, int flags)\n'
    '{\n'
    '    DASHContext *c = s->priv_data;\n'
    '    int lost = pls->mak.error || pls->mak_ended;\n'
    '    int needed = !pls->nb_assoc_stream;\n'
    '\n'
    '    for (int i = 0; i < pls->nb_assoc_stream; i++)\n'
    '        needed |= pls->assoc_stream[i]->discard < AVDISCARD_ALL;\n'
    '    if (!needed && pls->ctx)\n'
    '        close_demux_for_component(pls);\n'
    '    if (lost || !needed)\n'
    '        mak_forget_error(pls);\n'
    '    else\n'
    '        mak_segment_reset(&pls->mak, c->mak_read_on, &c->mak_may_skip, &c->skipped_segments);\n'
    '    pls->mak_ended = 0;\n'
    '    int ret = dash_seek(s, pls, seek_pos_msec, flags, !needed || (!pls->ctx && !lost));\n'
    '    return pls->mak.error ? 0 : ret;\n'
    '}\n'
    '\n'
    + DASH_READ_SEEK
)


# mak_ended is what keeps recheck_discard_flags() from opening it again. With
# its streams discarded instead, a seek back found none of them, and the end.
DASH_ENDED = (
    '            // prevent recheck_discard_flags() from re-enabling the component\n'
    '            for (int i = 0; i < cur->nb_assoc_stream; i++)\n'
    '                cur->assoc_stream[i]->discard = AVDISCARD_ALL;\n'
    '            return FFERROR_REDO;\n'
    '        }\n'
    '    }\n'
    '    return ret;\n'
)

DASH_ENDED_NEW = (
    '            cur->mak_ended = 1; /* ' + MARKER + ' */\n'
    '            return FFERROR_REDO;\n'
    '        }\n'
    '    }\n'
    '    /* ' + MARKER + ': interrupted. Without an error the seek of a live\n'
    '     * manifest, which reads until one, never ended. */\n'
    '    return ret ? ret : AVERROR_EXIT;\n'
)

HLS_LIVE_START = (
    '        if (c->live_start_index < 0)\n'
    '            seq_no = pls->start_seq_no + FFMAX(pls->n_segments +\n')
HLS_LIVE_START_NEW = (
    '        /* ' + MARKER + ': nothing leaves an EVENT playlist. */\n'
    '        if (c->first_packet && pls->type == PLS_TYPE_EVENT)\n'
    '            seq_no = pls->start_seq_no;\n'
    '        else if (c->live_start_index < 0)\n'
    '            seq_no = pls->start_seq_no + FFMAX(pls->n_segments +\n')


def dash_seek_call(kind):
    old = (f'            ret = dash_seek(s, c->{kind}[i], seek_pos_msec, flags, '
           f'!c->{kind}[i]->ctx);\n')
    new = (f'            ret = mak_seek(s, c->{kind}[i], seek_pos_msec, flags); '
           f'/* {MARKER} */\n')
    return f'seek of the {kind}', old, new


DASH_OPTIONS_END = (
    '    {NULL}\n'
    '};\n'
    '\n'
    'static const AVClass dash_class = {\n'
)


MP3 = 'libavformat/mp3dec.c'

MP3_TAG = (
    '    s->metadata = si->id3v2_meta;\n'
    '    si->id3v2_meta = NULL;\n'
)

MP3_TAG_NEW = (
    '    if (si->id3v2_meta) { /* ' + MARKER + ': HLS gave the tag before */\n'
    '        av_dict_free(&s->metadata);\n'
    '        s->metadata = si->id3v2_meta;\n'
    '        si->id3v2_meta = NULL;\n'
    '    }\n'
)


def apply(p):
    # The forms of FFmpeg 9.0.3, 9.0 and 8.1.3 come first, then those of 8.1.1.
    p.new_file('libavformat/mak_segments.h', p.asset('segment_skips/mak_segments.h'))
    if p.edits(HLS, [
        ('HLSContext end', HLS_CONTEXT, HLS_CONTEXT_NEW),
        ('struct playlist end', HLS_PLAYLIST, HLS_PLAYLIST_NEW),
        ('avformat_internal.h', HLS_INCLUDE, HLS_INCLUDE_NEW),
        ('dict.h', HLS_FIFO, HLS_FIFO_NEW),
        ('a new playlist', HLS_NEW_PLAYLIST, HLS_NEW_PLAYLIST_NEW),
        ('end of a playlist', HLS_FREE_PLAYLIST, HLS_FREE_PLAYLIST_NEW),
        ('time in a tag', HLS_ID3, HLS_ID3_NEW),
        ('whether tags have times', HLS_ID3_KNOWN, HLS_ID3_KNOWN_NEW),
        ('struct segment', HLS_SEGMENT, HLS_SEGMENT_NEW),
        ('a new segment', HLS_NEW_SEGMENT, HLS_NEW_SEGMENT_NEW),
        ('parse_playlist', HLS_GAP_VAR, HLS_GAP_VAR_NEW),
        ('EXT-X-GAP', HLS_GAP, HLS_GAP_NEW),
        ('segment_continues', HLS_CONTINUES, HLS_CONTINUES_NEW),
        ('input opened', HLS_INPUT, HLS_INPUT_NEW),
        ('reload_playlist', HLS_RELOAD_FUNC, p.asset('segment_skips/hls_hold_insert.c')
         + HLS_RELOAD_FUNC),
        ('reload of a playlist failed', HLS_RELOAD, HLS_RELOAD_NEW),
        ('request for a playlist', HLS_LIST_KEEPALIVE, HLS_LIST_KEEPALIVE_NEW),
        ('start of read_data_continuous', HLS_READ_START, HLS_READ_START_NEW),
        ('playlist opened', HLS_PAGE, HLS_PAGE_NEW),
        ('init section failed', HLS_INIT, HLS_INIT_NEW),
        ('segment opened', HLS_OPENED, HLS_OPENED_NEW),
        ('request on the open connection', HLS_KEEPALIVE, HLS_KEEPALIVE_NEW),
        ('next segment', HLS_AHEAD, HLS_AHEAD_NEW),
        ('next segment failed', HLS_AHEAD_FAILED, HLS_AHEAD_FAILED_NEW),
        ('init section handed out', HLS_INIT_DATA, HLS_INIT_DATA_NEW),
        ('data of a segment', HLS_DATA, HLS_DATA_NEW),
        ('tags of a segment', HLS_DATA_ID3, HLS_DATA_ID3_NEW),
        ('packet of a playlist', HLS_TIMING, HLS_TIMING_NEW),
        ('first segment read', HLS_TS_FIRST, HLS_TS_FIRST_NEW),
        ('segments before the first one', HLS_TS_BEFORE, HLS_TS_BEFORE_NEW),
        ('start of the streams', HLS_START_TIME, HLS_START_TIME_NEW),
        ('the next segment', HLS_NEXT, HLS_NEXT_NEW),
        ('hls_read_packet', HLS_READ_PACKET,
         p.asset('segment_skips/hls_read_again_insert.c') + HLS_READ_PACKET),
        ('no packet buffered', HLS_BUFFERED, HLS_BUFFERED_NEW),
        ('seek of another playlist', HLS_SEEK_OTHER, HLS_SEEK_OTHER_NEW),
        ('end of the seek of a playlist', HLS_SEEK_LAST, HLS_SEEK_LAST_NEW),
        ('seg_max_retry spent', HLS_RETRIES, HLS_RETRIES_NEW),
        ('segment skipped after seg_max_retry', HLS_SKIP, HLS_SKIP_NEW),
        ('read error of the sub-demuxer', HLS_SUB_READ, HLS_SUB_READ_NEW),
        ('reset of a playlist on a seek', HLS_SEEK_RESET, HLS_SEEK_RESET_NEW),
        ('first segment', HLS_LIVE_START, HLS_LIVE_START_NEW),
        ('duration of the playlist', HLS_DURATION, HLS_DURATION_NEW),
        ('a playlist opened', HLS_VARIANT, HLS_VARIANT_NEW),
        ('a playlist that is not read', HLS_PROBED, HLS_PROBED_NEW),
        ('a playlist that does not open', HLS_SUB_OPEN, HLS_SUB_OPEN_NEW),
        ('the playlists opened', HLS_ALL_OPEN, HLS_ALL_OPEN_NEW),
        ('hls_options end', HLS_OPTIONS_END, HLS_OPTION + HLS_OPTIONS_END),
    ]):
        p.optional(HLS, [(HLS_END_903, HLS_COUNT + HLS_END_903),
                         (HLS_END_90, HLS_COUNT + HLS_END_90),
                         (HLS_END, HLS_COUNT + HLS_END)], 'end of a segment')
    p.edits(MP3, [('tag of an MP3', MP3_TAG, MP3_TAG_NEW)])
    # input_read_done is of patch_ffmpeg_dash_keepalive.py.
    keepalive = 'input_read_done' in p.text(DASH)
    errors = p.asset('segment_skips/dash_errors_insert.c').replace(
        '    pls->MAK_READ_DONE\n', '    pls->input_read_done = 0;\n' if keepalive else '')
    if p.edits(DASH, [
        ('dash.h', DASH_INCLUDE, DASH_INCLUDE_NEW),
        ('DASHContext end', DASH_CONTEXT, DASH_CONTEXT_NEW),
        ('struct representation', DASH_REP, DASH_REP_NEW),
        ('input opened', DASH_INPUT, DASH_INPUT_NEW),
        ('opening of a fragment', DASH_OPEN, DASH_OPEN_NEW),
        ('end of a fragment', DASH_READ, DASH_READ_NEW),
        ('get_current_fragment', DASH_FRAGMENT, p.asset('segment_skips/dash_hold_insert.c')
         + DASH_FRAGMENT),
        ('manifest of a list of fragments', DASH_REFRESH, DASH_REFRESH_NEW),
        ('manifest loaded again', DASH_CAN_REFRESH, DASH_CAN_REFRESH_NEW),
        ('start of read_data', DASH_READ_START, DASH_READ_START_NEW),
        ('manifest opened', DASH_PAGE, DASH_PAGE_NEW),
        ('manifest read', DASH_PAGE_END, DASH_PAGE_END_NEW),
        ('init section failed', DASH_INIT, DASH_INIT_NEW),
        ('recheck_discard_flags', DASH_RECHECK, DASH_RECHECK_NEW),
        ('dash_read_packet', DASH_READ_PACKET, errors + DASH_READ_PACKET),
        ('packet of a representation', DASH_PACKET, DASH_PACKET_NEW),
        ('streams checked', DASH_RECHECKED, DASH_RECHECKED_NEW),
        ('end of a representation', DASH_ENDED, DASH_ENDED_NEW),
        ('end of the sub-demuxer', DASH_SUB_READ, DASH_SUB_READ_NEW),
        ('fragment opened again', DASH_REOPENED, DASH_REOPENED_NEW),
        ('seek in a single fragment', DASH_SEEK_SINGLE, DASH_SEEK_SINGLE_NEW),
        ('dash_read_seek', DASH_READ_SEEK, DASH_READ_SEEK_NEW),
        ('a representation opened', DASH_VARIANT, DASH_VARIANT_NEW),
        dash_seek_call('videos'),
        dash_seek_call('audios'),
        dash_seek_call('subtitles'),
        ('dash_options end', DASH_OPTIONS_END, OPTION + DASH_OPTIONS_END),
    ]):
        if keepalive:
            p.edit(DASH, DASH_KEEPALIVE, DASH_KEEPALIVE_NEW, 'request on the open connection')
        p.optional(DASH, [(DASH_OPENED, DASH_OPENED_NEW)], 'fragment opened')
        p.optional(DASH, [(DASH_SKIP_813, DASH_SKIP_813_NEW),
                          (DASH_SKIP, DASH_SKIP_NEW)], 'fragment that does not open')


anchor.main(apply, 'patch_ffmpeg_segment_skips', marker=MARKER,
            usage='<ffmpeg_src_dir>')
