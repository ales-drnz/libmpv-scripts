# Copyright © 2026 & onwards, Alessandro Di Ronza <ales.drnz@gmail.com>.
# All rights reserved.
# Use of this source code is governed by BSD 3-Clause license that can be found in the LICENSE file.

"""Hold the entry on a network error instead of moving to the next one.

Problem
=======

When the connection drops in the middle of a file, mpv plays what it has
read and then ends the file with MPV_END_FILE_REASON_EOF (the read error is
in mak_read_error of END_FILE, patch_read_error.py), and moves to the next
entry: the user loses the rest of the track for a blip of the network.
Worse, the demuxer reached its end at the drop, so the prefetch opens the
next entry right away (playloop.c, `s.eof`), seconds before the cache runs
out, and the gapless change holds the decoder's EOF for it. Parking the file
at the end of what it read, as keep-open does, is no cure: the decoder took
the end, flushed its last frames and lost its state, and the read can only
go on with a seek, which starts the decoder again at a keyframe, a frame
off or with a gap for most codecs (AAC, MP3, Opus in WebM).

When a file fails to open because the host did not answer or the name did
not resolve, mpv moves to the next entry as well, which fails the same way:
offline, a playlist runs through all its entries in a few minutes and ends
idle. A client cannot stop this from outside: the START_FILE of the next
entry comes before any hook it could run, and a stop races its own
commands.

Fix
===

A flag property, network-hold, no by default. With it:

  - A read error short of the end of the file (more than a second before
    a known duration, anywhere in a live stream) is no end: the demuxer
    stops reading and waits (demux.c, mak_stalled), the streams not at
    their end. The cache plays out, the decoder keeps its state, and once
    the cache is empty the player waits for it as on a slow network
    (paused-for-cache): no END_FILE, no prefetch of the next entry, no
    loop seek, no gapless change, the pause untouched. The read-only
    property network-held says that it waits there: the reading stopped
    and the playback reached the end of what was read.
  - demuxer-read-retry (write yes) tries the read again from the end of
    the cache, while the cache still plays or once it waits, with no seek
    of the player: mak_demux_read_retry() seeks the low level demuxer
    there, as a seek of the reader into that range does, and the packets
    read again are skipped up to the last one the decoder had (the
    refresh of a track switch). The decoder goes on with the next packet,
    sample for sample. It is refused when the reading did not stop on a
    read error, or when nothing was read yet (no range to resume from): a
    seek of the player reads again as well. With the flag off it is
    refused too once the decoder reached the end of what was read.
  - The demuxer learns the flag when the file opens (the open thread) and
    when the property changes. Turned off while the demuxer waits, the
    file ends as without it.
  - A file that failed to open for the network, a block or the server
    (mak_open_cause 1, 3 or 4, patch_open_error.py) ends with its END_FILE
    as before; then the player goes idle with the playlist kept and no
    current entry, as after `stop keep-playlist`, instead of opening the
    next entry. playlist-play-index opens it again. Reached by
    playlist-prev, it is held too: upstream goes on back past a file that
    fails, and offline would open every entry before it.

The content (a missing file, a 404, an unknown format) moves on as before,
and so does every error with the flag off. That holds in the middle of a
file too: a read error is held only for the network, a block or the
server, with the table of the open (mak_open_cause), on the error of the
read (patch_read_error.py keeps it, and patch_ffmpeg_http_read_errors.py V4
keeps the HTTP status of the last resume). Data the demuxer could not parse
ends the file. Two read-only properties tell the client what it
waits for: demuxer-read-cause ("network", "server", "blocked", "content")
and demuxer-retry-after (the seconds the Retry-After of the reply asked
for).

V2:

  - The error of a demuxer on a stream that read well is the content,
    whatever its code: a damaged local file whose demuxer gave EPERM or EIO
    was held for good. Only the error of the stream, when it is a protocol
    of FFmpeg, and of a demuxer that reads from the network by itself (HLS,
    DASH, RTSP) goes through the table.
  - Those HLS and DASH demuxers get the flag as their option
    mak_network_hold (patch_ffmpeg_segment_skips.py V3), at the open and
    before each read and seek: with it they return the error of a segment
    instead of skipping it, and read that segment again. demux_lavf.c stops
    at the first such error instead of the eleventh in a row, each of which
    could wait a whole network-timeout.
  - One attempt at a time: demuxer-read-retry is refused, and reads yes,
    until the read it started (or the one of a seek in the cached range)
    gave a packet or failed. Each one queued behind it was another wait of
    a whole network-timeout.
  - The analysis (bulk_analysis) goes on through the wait and the attempts:
    the packets read again are skipped up to the last one, so the ones it
    gets are in sequence. It took each attempt for a seek, opened the file
    on its own and failed with the server away.

V3: network-unresolved, for a client that gives the URL of a file in its
on_load hook (a source resolver): set there when it could not learn it (its
server does not answer), an open that fails for the content counts as the
network, so the entry is held. The name the client put in the playlist
(resolve://1) is no URL, and every entry of the playlist failed at once.

V4: the source is gone. A 404 in the middle of a file ended it, and so did a
session that the server dropped while a player was paused. What was there and
is refused now is no missing file:

  - demuxer-read-cause has a fifth value, "gone": a file whose resume gets a
    400, a 404 or a 410, and a segment of HLS or DASH, or the list itself,
    refused again and again (patch_ffmpeg_segment_skips.py V5: a segment has a
    code of its own, AVERROR_MAK_SOURCE_GONE, the list that of a file). It is
    held as the others are. A new URL gets past it, or demuxer-read-skip for a
    segment. Any other 4xx ends the file as before.
  - demuxer-read-skip (write yes) is demuxer-read-retry without the segment
    that was refused, which stays skipped until a seek of the player goes back
    there. It works with nothing read yet too, as in a file opened at that
    place. It is refused in any other state, for a file without segments, and
    when the list is what was refused.
  - The HLS and DASH demuxers ask how much is left to play (mak_demux_left(),
    through control_message_cb), and stop to ask the server again for a segment
    it refuses before that makes a silence, at once after a seek that read
    nothing yet.
  - A file that could not open for a refused segment is opened once more after
    the on_load_fail hook, also when the hook left the URL alone, and that
    open may skip the first segments, up to fifty. With none of them there it
    fails as the content.
  - An HLS or DASH list whose requests fail is not tried as another format: a
    server that refused the segments had their URLs taken for a playlist of
    files, which replaced the entry in the playlist.
  - The rule that an error in the last second of the file ends it does not count
    for an EVENT playlist: its duration at the open is no end, and a server
    that stopped answering while it converted a track ended the entry.
  - A cause that changes while the entry is held is notified: a server that
    is back without what it served.
  - The analysis ends where the reading waits and nobody will read on
    (mak_no_more): the source is gone, or no player that plays has the demuxer,
    as the client tries again for that one alone (mak_attended). It is the
    paused one, which is never held, and an entry opened ahead. A reader of HLS
    or DASH ends wherever the reading waits, as a retry begins another stretch.
  - A retry of a stream whose times go back (EXT-X-DISCONTINUITY) finds the
    end of what it had by the packets themselves. mpv goes by the times or the
    positions, gave up there, and played seconds of sound again.

Needs read_error and open_error, which run before it.

Files patched
=============

    player/core.h                 the flags, mak_network_held_set()
    player/command.c (seam)       network-hold, network-held,
                                  network-unresolved, demuxer-read-retry,
                                  demuxer-read-skip, demuxer-read-cause,
                                  demuxer-retry-after (notified with the
                                  cache)
    player/playloop.c             network-held from the reader state
    player/loadfile.c             the flag at the open, the hold at the
                                  open, network-unresolved, playlist-prev,
                                  the open after on_load_fail
    demux/demux.h, demux.c        the wait on a read error and its
                                  cause, mak_demux_read_retry(),
                                  mak_demux_set_network_hold(),
                                  mak_demux_left()
    demux/demux_lavf.c            mak_network_hold, mak_may_skip and
                                  mak_read_on of HLS and DASH

Usage: patch_network_hold.py <mpv source dir>
"""
from __future__ import annotations

import re
import sys
import textwrap
from pathlib import Path

sys.dont_write_bytecode = True
sys.path.insert(0, str(Path(__file__).resolve().parents[2] / '_lib'))
import anchor  # noqa: E402
import property_seam as seam  # noqa: E402

MARKER = 'MAK_NETWORK_HOLD_PATCH_V4'


# ─── core.h ────────────────────────────────────────────────────────────

CORE_FIELD = '    bool playback_initialized; // playloop can be run/is running\n'

CORE_FIELD_NEW = (
    '    // ' + MARKER + ': network-hold, the client\'s choice; network-held,\n'
    '    // the current file waits at the end of what it read. Core thread.\n'
    '    bool mak_network_hold, mak_network_held;\n'
    '    int mak_held_cause; // the demuxer-read-cause notified with it\n'
    '    // network-unresolved, for the open of the current file.\n'
    '    bool mak_unresolved;\n'
    + CORE_FIELD
)

CORE_OPEN = '    int open_url_flags;\n'

CORE_OPEN_NEW = CORE_OPEN + (
    '    // ' + MARKER + ': network-hold for the demuxer being opened.\n'
    '    bool mak_open_hold;\n'
    '    // Set for the one open that may skip refused segments (demux.h).\n'
    '    bool mak_open_may_skip;\n'
)

CORE_PROTO = 'void mp_wait_events(struct MPContext *mpctx);\n'

CORE_PROTO_NEW = CORE_PROTO + (
    '// ' + MARKER + ': sets network-held, for that demuxer-read-cause, and\n'
    '// notifies a change of either.\n'
    'void mak_network_held_set(struct MPContext *mpctx, bool held, int cause);\n'
)


# ─── demux ─────────────────────────────────────────────────────────────

DEMUX_PROTO = (
    'void demux_get_reader_state(struct demuxer *demuxer, struct demux_reader_state *r);\n'
)

DEMUX_PROTO_NEW = DEMUX_PROTO + (
    '#define MAK_DEMUX_NETWORK_HOLD 1\n'
    '// ' + MARKER + ': tries the read again from the end of the cache, or\n'
    '// (skip) reads on after the segment whose refusal stopped it.\n'
    'bool mak_demux_read_retry(struct demuxer *demuxer, bool skip);\n'
    '// ' + MARKER + ': a read error waits (hold) instead of ending the file.\n'
    'void mak_demux_set_network_hold(struct demuxer *demuxer, bool hold);\n'
    '// Whether the demuxer is that of the player, and it is not paused.\n'
    'void mak_demux_set_attended(struct demuxer *demuxer, bool attended);\n'
    'double mak_demux_left(struct demuxer *demuxer);\n'
)

READER_FIELD = (
    '    unsigned mak_retry_after;\n'
    '    // Positions that can be seeked to'
)

READER_FIELD_NEW = (
    '    unsigned mak_retry_after;\n'
    '    // ' + MARKER + ': the reading stopped on a read error and waits for\n'
    '    // a retry or a seek (network-hold), the streams not at their end.\n'
    '    bool mak_stalled;\n'
    '    // An attempt to read again has not given a packet or failed yet.\n'
    '    bool mak_retrying;\n'
    '    // The cause of that read error, as mak_open_cause of END_FILE: 1\n'
    '    // the network, 2 the content, 3 blocked, 4 the server; 0 for none.\n'
    '    // And 5: the source is gone (MAK_READ_CAUSE_GONE).\n'
    '    int mak_read_cause;\n'
    '    // Positions that can be seeked to'
)

DEMUX_FIELDS = (
    '    unsigned mak_retry_after;\n'
    '    double min_secs;\n'
)

DEMUX_FIELDS_NEW = (
    '    unsigned mak_retry_after;\n'
    '    // ' + MARKER + ': the cause of the read error that set eof (as\n'
    '    // mak_open_cause, or MAK_READ_CAUSE_GONE), 0 for none.\n'
    '    int mak_read_cause;\n'
    '    // ' + MARKER + ': mak_hold, network-hold of the player; mak_stalled,\n'
    '    // the reading stopped on a read error and waits for a retry or a\n'
    '    // seek (execute_seek), the streams not at their end. mak_open_len,\n'
    '    // the duration the file had when it opened, -1 for a list that was not\n'
    '    // whole yet (mak_growing): the one add_packet_locked\n'
    '    // raises with each packet read would put any cut of a file of no\n'
    '    // known length (a live stream) in its last second.\n'
    '    bool mak_hold, mak_stalled;\n'
    '    double mak_open_len;\n'
    '    // Somebody will try again a reading that stopped: mak_demux_set_attended.\n'
    '    bool mak_attended;\n'
    '    // An attempt to read again has not given a packet or failed yet. The\n'
    '    // queued seek (mak_resume) goes on from the end of the current range,\n'
    '    // skipping what is there; the analysis feed has every packet up to it\n'
    '    // (mak_feed_whole).\n'
    '    bool mak_retrying, mak_resume, mak_feed_whole;\n'
    '    // The next low level seek skips the segment that was refused.\n'
    '    bool mak_skip;\n'
    '    double min_secs;\n'
)

READ_GATE = (
    '    if (!was_reading || in->blocked || demux_cancel_test(in->d_thread))\n'
    '        return false;\n'
)

READ_GATE_NEW = READ_GATE + (
    '\n'
    '    // ' + MARKER + ': waiting after a read error: no read until a seek.\n'
    '    if (in->mak_stalled)\n'
    '        return false;\n'
)

READ_EOF = (
    '        in->current_range->mak_read_error = in->mak_read_error;\n'
    '        if (eof) {\n'
)

READ_EOF_NEW = (
    '        in->current_range->mak_read_error = in->mak_read_error;\n'
    '        /* ' + MARKER + ' ─── the cause of the read error, with the table\n'
    '         * of an open that failed: a bad format or a cut packet the\n'
    '         * demuxer could not parse (INVALIDDATA) is the content; a 401 or 403 (a signed URL that expired) is blocked; a\n'
    '         * 5xx is the server; the rest of a protocol is the network. The\n'
    '         * error of a demuxer whose stream did not fail is the content,\n'
    '         * whatever its code, unless it reads the network by itself.\n'
    '         * Only here, and not at an open, something was there before: a\n'
    '         * file whose resume gets a 404, a 410 or a 400, and a segment, or\n'
    '         * the list of them, refused again and again, are a source that is\n'
    '         * gone. */\n'
    '        in->mak_retrying = false;\n'
    '        in->mak_read_cause = 0;\n'
    '        if (in->mak_read_error) {\n'
    '            bool failed = demux->stream && demux->stream->mak_read_error;\n'
    '            bool net = failed ? !strcmp(demux->stream->info->name, "ffmpeg")\n'
    '                              : demux->mak_nested;\n'
    '            int err = in->mak_read_err ? in->mak_read_err : AVERROR(EIO);\n'
    '            bool gone = in->mak_hold && (err == AVERROR_MAK_SOURCE_GONE ||\n'
    '                err == AVERROR_HTTP_NOT_FOUND || err == AVERROR_HTTP_BAD_REQUEST);\n'
    '            in->mak_read_cause = !net ? MAK_READ_CAUSE_CONTENT :\n'
    '                gone ? MAK_READ_CAUSE_GONE : mak_open_cause(err, true, false);\n'
    '        }\n'
    '        /* ' + MARKER + ' ─── with network-hold a read error is no end:\n'
    '         * the streams are not marked at their end, so the decoder keeps\n'
    '         * its state and the player waits for the cache as on a slow\n'
    '         * network; a retry (mak_demux_read_retry) or a seek reads on.\n'
    '         * Within the last second of the duration known at the open (a server\n'
    '         * that closed a few bytes early) it ends as before, and so does a\n'
    '         * cancel, and an error of the content: reading again would give\n'
    '         * the same. */\n'
    '        if (eof && in->mak_read_error && in->mak_hold &&\n'
    '            in->mak_read_cause != MAK_READ_CAUSE_CONTENT &&\n'
    '            !demux_cancel_test(in->d_thread))\n'
    '        {\n'
    '            double len = in->mak_open_len;\n'
    '            double start = demux->start_time == MP_NOPTS_VALUE\n'
    '                           ? 0 : demux->start_time;\n'
    '            bool near_end = len > 0 && in->demux_ts != MP_NOPTS_VALUE &&\n'
    '                            in->demux_ts - start >= len - 1.0;\n'
    '            if (!near_end) {\n'
    '                if (!in->mak_stalled) {\n'
    '                    MP_WARN(in, "Read error: waiting to read again.\\n");\n'
    '                    if (in->wakeup_cb)\n'
    '                        in->wakeup_cb(in->wakeup_cb_ctx);\n'
    '                    mp_cond_signal(&in->wakeup);\n'
    '                }\n'
    '                in->mak_stalled = in->mak_feed_whole = true;\n'
    '                @FEED@\n'
    '                in->eof = false;\n'
    '                in->reading = false;\n'
    '                in->mak_skipped_segments = demux->mak_skipped_segments;\n'
    '                in->mak_holes = demux->mak_holes;\n'
    '                return true;\n'
    '            }\n'
    '        }\n'
    '        if (eof) {\n'
)

# For the player, which asks whether the end of the stream is known.
DEMUX_COPY = '    dst->seekable = src->seekable;\n'

DEMUX_COPY_NEW = DEMUX_COPY + '    dst->mak_growing = src->mak_growing; // ' + MARKER + '\n'

# With bulk_analysis: the scan ends where nobody will read on, when the reading
# stops and when the player is paused after that (demux_read_retry_insert.c).
FEED_OVER = (
    'if (mak_no_more(in))\n'
    '    mak_feed_end(in);\n'
)


def feed_over(text, feed):
    """[text] with FEED_OVER, or nothing, in place of its line @FEED@."""
    return re.sub(r'^( *)@FEED@\n', lambda m: textwrap.indent(FEED_OVER, m[1])
                  if feed else '', text, flags=re.M)


OPEN_LEN = (
    '        in->duration = in->d_thread->duration;\n'
    '        demuxer_sort_chapters(demuxer);\n'
)

OPEN_LEN_NEW = (
    '        in->duration = in->d_thread->duration;\n'
    '        // ' + MARKER + '\n'
    '        in->mak_open_len = in->d_thread->mak_growing ? -1 : in->d_thread->duration;\n'
    '        demuxer_sort_chapters(demuxer);\n'
)

# The state of the demuxer implementation, set under the lock before each read
# and seek of it.
READ_CALL = (
    '    in->after_seek_to_start = false;\n'
    '    mp_mutex_unlock(&in->lock);\n'
    '\n'
    '    struct demuxer *demux = in->d_thread;\n'
)

READ_CALL_NEW = (
    '    in->after_seek_to_start = false;\n'
    '    in->d_thread->mak_hold = in->mak_hold; // ' + MARKER + '\n'
    '    mp_mutex_unlock(&in->lock);\n'
    '\n'
    '    struct demuxer *demux = in->d_thread;\n'
)

SEEK_CALL = (
    '    mp_mutex_unlock(&in->lock);\n'
    '\n'
    '    MP_VERBOSE(in, "execute seek (to %f flags %d)\\n", pts, flags);\n'
)

SEEK_CALL_NEW = (
    '    in->d_thread->mak_hold = in->mak_hold; // ' + MARKER + '\n'
    '    in->d_thread->mak_may_skip = in->mak_skip;\n'
    '    in->mak_skip = false;\n'
    + SEEK_CALL
)

DEMUXER_INIT = (
    '        .depth = params->depth,\n'
    '    };\n'
)

DEMUXER_INIT_NEW = (
    '        .depth = params->depth,\n'
    '        .mak_hold = params->mak_hold, // ' + MARKER + '\n'
    '        .mak_may_skip = params->mak_may_skip,\n'
    '    };\n'
)

QUEUE_SEEK = (
    '    in->eof = false;\n'
    '    in->reading = false;\n'
    '    in->back_demuxing = set_backwards;\n'
)

QUEUE_SEEK_NEW = QUEUE_SEEK + (
    '    in->mak_resume = false; // ' + MARKER + '\n'
)

REFRESH_SEEK = '    MP_VERBOSE(in, "refresh seek to %f\\n", start_ts);\n'

REFRESH_SEEK_NEW = REFRESH_SEEK + (
    '    in->mak_resume = false; // ' + MARKER + '\n'
)

# A seek in the cached range that ends on the read error (patch_read_error.py)
# reads again from its end, as a retry.
CACHE_SEEK = (
    '        if (in->current_range != range)\n'
    '            switch_current_range(in, range);\n'
)

CACHE_SEEK_NEW = (
    '        // ' + MARKER + '\n'
    '        in->mak_resume = in->current_range == range;\n'
    '        in->mak_retrying = range->mak_read_error;\n'
    + CACHE_SEEK
)

# With bulk_analysis: a seek that goes on from the end of the range gives the
# feed the next packet, as long as the stream has positions to skip by
# (add_packet_locked).
FEED_SEEK = (
    '    if (in->mak_feed)\n'
    '        mak_demux_feed_seek(in->mak_feed);\n'
    '    in->eof = false;\n'
)

FEED_SEEK_NEW = (
    '    // ' + MARKER + ': but a retry of the read, whose packets go on from\n'
    '    // the last one it had.\n'
    '    if (in->mak_feed) {\n'
    '        struct demux_queue *q =\n'
    '            in->streams[mak_demux_feed_stream(in->mak_feed)]->ds->queue;\n'
    '        in->mak_feed_whole = in->mak_feed_whole && in->mak_resume &&\n'
    '                             (q->correct_dts || q->correct_pos);\n'
    '        if (!in->mak_feed_whole)\n'
    '            mak_demux_feed_seek(in->mak_feed);\n'
    '    }\n'
    '    in->d_thread->mak_read_on = in->mak_resume || in->mak_skip;\n'
    '    in->mak_resume = false;\n'
    '    in->eof = false;\n'
)

SEEK_CLEAR = (
    '    in->eof = false;\n'
    '    in->seeking = false;\n'
    '    in->seeking_in_progress = pts;\n'
)

SEEK_CLEAR_NEW = SEEK_CLEAR + (
    '    in->mak_stalled = false; // ' + MARKER + ': the seek reads again\n'
)

READER_STATE = '        .mak_read_error = in->mak_read_error, // MAK_READ_ERROR_PATCH_V6\n'

READER_STATE_NEW = READER_STATE + (
    '        // ' + MARKER + ': not while a seek that reads again is queued.\n'
    '        .mak_stalled = in->mak_stalled && !in->seeking,\n'
    '        .mak_retrying = in->mak_retrying,\n'
    '        .mak_read_cause = in->mak_read_cause,\n'
)

# mak_open_cause() is defined by open_error further down in demux.c
# (open_error/open_cause_insert.c), after read_packet, which needs it.
PROTOS = 'static void demuxer_sort_chapters(demuxer_t *demuxer);\n'

PROTOS_NEW = PROTOS + (
    '// ' + MARKER + ': the cause of a read error (open_error, below).\n'
    'static int mak_open_cause(int err, bool net, bool page);\n'
    '#define MAK_READ_CAUSE_CONTENT 2\n'
    '#define MAK_READ_CAUSE_GONE 5\n'
    '// Whether the reading waits and nobody will read on: the source no longer\n'
    '// has the rest, or nobody tries again. The analysis ends there.\n'
    'static bool mak_no_more(const struct demux_internal *in)\n'
    '{\n'
    '    return in->mak_stalled && !in->seeking &&\n'
    '           (in->mak_read_cause == MAK_READ_CAUSE_GONE || !in->mak_attended);\n'
    '}\n'
)

# A demuxer that knew the format and failed on a request of its own: the
# others would read its list of segments as something else (demux_playlist.c
# takes an HLS one for a playlist of files).
OPEN_LOOP = (
    '                    log = NULL;\n'
    '                    goto done;\n'
    '                }\n'
)

OPEN_LOOP_NEW = OPEN_LOOP + (
    '                // ' + MARKER + ': HLS or DASH that failed on a request, not\n'
    '                // on what it read, is no other format.\n'
    '                if (params->mak_hold && params->mak_open_nested &&\n'
    '                    params->mak_open_error != AVERROR_INVALIDDATA)\n'
    '                    goto done;\n'
)

DEMUX_FUNC = (
    'void demux_get_reader_state(struct demuxer *demuxer, struct demux_reader_state *r)\n'
)


PARAMS_HOLD = '    bool allow_playlist_create;\n'

PARAMS_HOLD_NEW = PARAMS_HOLD + (
    '    // ' + MARKER + ': network-hold during the open; whether it may skip\n'
    '    // the first segments that the server refuses (HLS, DASH).\n'
    '    bool mak_hold, mak_may_skip;\n'
)

DEMUXER_FIELD = '    int mak_read_err;\n} demuxer_t;\n'

DEMUXER_FIELD_NEW = (
    '    int mak_read_err;\n'
    '    // ' + MARKER + ': network-hold, set by demux.c before each read and\n'
    '    // seek. mak_nested: the demuxer reads from the network by itself, not\n'
    '    // through its stream (HLS, DASH, RTSP). mak_may_skip: the open may\n'
    '    // skip the first segments refused, the seek one (demuxer_params). mak_read_on:\n'
    '    // the seek goes on from the end of what was read, the segments skipped\n'
    '    // stay so.\n'
    '    bool mak_hold, mak_nested, mak_read_on, mak_may_skip;\n'
    '    // mak_growing: an HLS playlist the server goes on adding to, whose\n'
    '    // duration is that of what was in it at the open.\n'
    '    bool mak_growing;\n'
    '} demuxer_t;\n'
)


# ─── demux_lavf.c ──────────────────────────────────────────────────────

LAVF_PRIV = '    int retry_counter;\n'

LAVF_PRIV_NEW = LAVF_PRIV + (
    '    bool mak_hold_set; // ' + MARKER + ': the last mak_network_hold set\n'
)

LAVF_OPEN_FUNC = 'static int demux_open_lavf(demuxer_t *demuxer, enum demux_check check)\n{\n'

LAVF_OPEN_FUNC_NEW = (
    '// ' + MARKER + ': network-hold for the HLS and DASH demuxers of\n'
    '// libmpv-scripts (mak_network_hold, patch_ffmpeg_segment_skips.py): with it\n'
    '// they return the error of a segment lost to the network, and read it\n'
    '// again, instead of skipping it.\n'
    'static void mak_apply_hold(struct demuxer *demuxer)\n'
    '{\n'
    '    lavf_priv_t *priv = demuxer->priv;\n'
    '    if (!priv->mak_skips || priv->mak_hold_set == demuxer->mak_hold)\n'
    '        return;\n'
    '    priv->mak_hold_set = demuxer->mak_hold;\n'
    '    av_opt_set_int(priv->avfc, "mak_network_hold", priv->mak_hold_set,\n'
    '                   AV_OPT_SEARCH_CHILDREN);\n'
    '}\n'
    '\n'
    '// What they ask: how much is left to play, in milliseconds. They ask the\n'
    '// server again for a segment it refused only while that leaves time.\n'
    'static int mak_control_message(struct AVFormatContext *s, int type, void *data,\n'
    '                               size_t size)\n'
    '{\n'
    '    if (type != MKTAG(\'m\', \'k\', \'l\', \'f\') || size != sizeof(int64_t))\n'
    '        return AVERROR(ENOSYS);\n'
    '    double left = mak_demux_left(s->opaque);\n'
    '    if (left < 0)\n'
    '        return AVERROR(EAGAIN);\n'
    '    *(int64_t *)data = left * 1000;\n'
    '    return 0;\n'
    '}\n'
    '\n'
    '// Whether they may skip a segment the server refuses, from here on.\n'
    'static void mak_set_may_skip(struct demuxer *demuxer, bool may_skip)\n'
    '{\n'
    '    lavf_priv_t *priv = demuxer->priv;\n'
    '    if (priv->mak_skips && demuxer->mak_may_skip)\n'
    '        av_opt_set_int(priv->avfc, "mak_may_skip", may_skip, AV_OPT_SEARCH_CHILDREN);\n'
    '}\n'
    '\n'
    + LAVF_OPEN_FUNC
)

LAVF_OPTS = '    mp_set_avdict(&dopts, lavfdopts->avopts);\n'

LAVF_OPTS_NEW = (
    '    // ' + MARKER + ': the open reads the first segments.\n'
    '    demuxer->mak_nested = (priv->avif_flags & AVFMT_NOFILE) ||\n'
    '                          priv->format_hack.nested_network;\n'
    '    if (priv->format_hack.nested_network) {\n'
    '        priv->mak_hold_set = demuxer->mak_hold;\n'
    '        av_dict_set_int(&dopts, "mak_network_hold", priv->mak_hold_set, 0);\n'
    '        av_dict_set_int(&dopts, "mak_may_skip", demuxer->mak_may_skip, 0);\n'
    '    }\n'
    '\n'
    + LAVF_OPTS
)

LAVF_OPAQUE = '    avfc->opaque = demuxer;\n'

LAVF_OPAQUE_NEW = LAVF_OPAQUE + (
    '    avfc->control_message_cb = mak_control_message; // ' + MARKER + '\n'
)

LAVF_OPENED = '    for (int i = 0; i < avfc->nb_chapters; i++) {\n'

LAVF_OPENED_NEW = (
    '    mak_set_may_skip(demuxer, false); // ' + MARKER + ': the open is over\n'
    '    int64_t mak_growing = 0;\n'
    '    if (priv->mak_skips &&\n'
    '        av_opt_get_int(avfc, "mak_growing", AV_OPT_SEARCH_CHILDREN, &mak_growing) >= 0)\n'
    '        demuxer->mak_growing = mak_growing;\n'
    '\n'
    + LAVF_OPENED
)

LAVF_READ = (
    '    AVPacket *pkt = av_packet_alloc();\n'
    '    MP_HANDLE_OOM(pkt);\n'
    '    // MAK_READ_ERROR_PATCH_V6: a packet held back'
)

LAVF_READ_NEW = '    mak_apply_hold(demux); // ' + MARKER + '\n' + LAVF_READ

LAVF_TRIES = '        if (priv->retry_counter >= 10) {\n'

LAVF_TRIES_NEW = (
    '        // ' + MARKER + ': a segment that did not come may have waited a\n'
    '        // whole network-timeout: the client says when to try again.\n'
    '        if (priv->mak_skips && priv->mak_hold_set &&\n'
    '            r != AVERROR_INVALIDDATA && r != AVERROR(EAGAIN))\n'
    '            return false;\n'
    '        // Nor a seek of the demuxer inside its read (MP4): each try would be\n'
    '        // a new request.\n'
    '        if (demux->mak_hold && priv->stream && priv->stream->mak_seek_failed)\n'
    '            return false;\n'
    + LAVF_TRIES
)

LAVF_SEEK = (
    '    int64_t seek_pts_av = 0;\n'
    '    int seek_stream = -1;\n'
)

LAVF_SEEK_NEW = LAVF_SEEK + (
    '\n'
    '    mak_apply_hold(demuxer); // ' + MARKER + '\n'
)

LAVF_SEEK_CALL = '    int r = av_seek_frame(priv->avfc, seek_stream, seek_pts_av, avsflags);\n'

LAVF_SEEK_CALL_NEW = (
    '    mak_set_may_skip(demuxer, true); // ' + MARKER + '\n'
    '    if (priv->mak_skips)\n'
    '        av_opt_set_int(priv->avfc, "mak_read_on", demuxer->mak_read_on, AV_OPT_SEARCH_CHILDREN);\n'
    + LAVF_SEEK_CALL
)

LAVF_SEEK_FAILED = (
    '    if (r < 0) {\n'
    '        char buf[180];\n'
    '        av_strerror(r, buf, sizeof(buf));\n'
    '        MP_VERBOSE(demuxer, "Seek failed (%s)\\n", buf);\n'
)

LAVF_SEEK_FAILED_NEW = (
    '    mak_set_may_skip(demuxer, false); // ' + MARKER + '\n'
    + LAVF_SEEK_FAILED
)


REFRESH_PACKET = 'static void add_packet_locked(struct sh_stream *stream, demux_packet_t *dp)\n{\n'

REFRESH_FAILED = (
    '        } else {\n'
    '            ds->refreshing = false; // should not happen\n'
    '            MP_WARN(in, "stream %d: demux refreshing failed\\n", ds->index);\n'
    '        }\n'
    '        drop = true;\n'
)

# The times of a stream made of several (EXT-X-DISCONTINUITY) go back, so
# correct_dts is false, and its packets have no position.
REFRESH_FAILED_NEW = (
    '        } else if (in->mak_hold) { // ' + MARKER + '\n'
    '            const struct demux_packet *had = mak_find_packet(queue, dp);\n'
    '            ds->refreshing = had && had != queue->tail;\n'
    '            again = had;\n'
    + REFRESH_FAILED.replace('drop = true', 'drop = again')
)

REFRESH_START = '    if (!drop && ds->refreshing) {\n'

REFRESH_START_NEW = REFRESH_START + (
    '        bool again = true; // ' + MARKER + ': the queue has it already\n'
)


# ─── playloop.c ────────────────────────────────────────────────────────

WAIT_EVENTS = (
    '// Wait until mp_wakeup_core() is called, since the last time\n'
    '// mp_wait_events() was called.\n'
)

WAIT_EVENTS_NEW = (
    'void mak_network_held_set(struct MPContext *mpctx, bool held, int cause)\n'
    '{\n'
    '    if (!held)\n'
    '        cause = 0;\n'
    '    // The cause alone changes when an attempt fails for another one and\n'
    '    // the wait goes on: a server that is back without what it served.\n'
    '    if (mpctx->mak_network_held == held && mpctx->mak_held_cause == cause)\n'
    '        return;\n'
    '    mpctx->mak_network_held = held;\n'
    '    mpctx->mak_held_cause = cause;\n'
    '    // Why it waits, notified with it: a client that decides at\n'
    '    // network-held has it, not with the next cache update.\n'
    '    mp_notify_property(mpctx, "demuxer-read-cause");\n'
    '    mp_notify_property(mpctx, "demuxer-retry-after");\n'
    '    mp_notify_property(mpctx, "network-held");\n'
    '}\n'
    '\n'
    + WAIT_EVENTS
)

RESET_STATE = (
    '    mpctx->hrseek_active = false;\n'
    '    mpctx->hrseek_lastframe = false;\n'
    '    mpctx->hrseek_backstep = false;\n'
    '    mpctx->current_seek = (struct seek_params){0};\n'
)

RESET_STATE_NEW = (
    '    mak_network_held_set(mpctx, false, 0); // ' + MARKER + ': a seek, a file\n'
    + RESET_STATE
)

PAUSE = '    opts->pause = user_pause;\n'

PAUSE_NEW = PAUSE + (
    '    if (mpctx->demuxer)\n'
    '        mak_demux_set_attended(mpctx->demuxer, !user_pause); // ' + MARKER + '\n'
)

CACHE_HELD = '    mpctx->demux_underrun |= s.underrun;\n'

CACHE_HELD_NEW = (
    '    // ' + MARKER + ': the reading waits on a read error and the playback\n'
    '    // reached the end of what was read.\n'
    '    mak_network_held_set(mpctx, s.mak_stalled && s.underrun, s.mak_read_cause);\n'
    '\n'
    + CACHE_HELD
)


# ─── loadfile.c ────────────────────────────────────────────────────────

START_OPEN = '    mpctx->open_url_flags = url_flags;\n'

START_OPEN_NEW = START_OPEN + (
    '    mpctx->mak_open_hold = mpctx->mak_network_hold; // ' + MARKER + '\n'
)

OPEN_PARAMS = (
    '        .allow_playlist_create = mpctx->playlist->num_entries <= 1 &&\n'
    '                                 !mpctx->playlist->playlist_dir,\n'
)

OPEN_PARAMS_NEW = OPEN_PARAMS + (
    '        .mak_hold = mpctx->mak_open_hold, // ' + MARKER + '\n'
    '        .mak_may_skip = mpctx->mak_open_may_skip,\n'
)

OPEN_DONE = (
    '    if (demux) {\n'
    '        MP_VERBOSE(mpctx, "Opening done: %s\\n", mpctx->open_url);\n'
)

OPEN_DONE_NEW = OPEN_DONE + (
    '        // ' + MARKER + ': before the demuxer thread starts reading.\n'
    '        mak_demux_set_network_hold(demux, mpctx->mak_open_hold);\n'
)

ADOPT = (
    '        mpctx->demuxer = mpctx->open_res_demuxer;\n'
    '        mpctx->open_res_demuxer = NULL;\n'
)

ADOPT_NEW = ADOPT + (
    '        // ' + MARKER + ': network-hold may have changed while it opened.\n'
    '        mak_demux_set_network_hold(mpctx->demuxer, mpctx->mak_network_hold);\n'
    '        mak_demux_set_attended(mpctx->demuxer, !mpctx->opts->pause);\n'
)

OPEN_CAUSE = (
    '        mpctx->mak_open_cause = mpctx->open_res_mak_cause; // MAK_OPEN_ERROR_PATCH_V6\n'
)

OPEN_CAUSE_NEW = OPEN_CAUSE + (
    '        if (mpctx->mak_unresolved && mpctx->mak_open_cause == 2) // ' + MARKER + '\n'
    '            mpctx->mak_open_cause = 1;\n'
)

# A server that refuses a segment while the file opens leaves nothing to hold.
# The hook gives the client its chance of another URL; the one open after it,
# of the same URL if nobody changed it, may do without the first segments.
LOAD_FAIL = (
    '        process_hooks(mpctx, "on_load_fail");\n'
    '        if (strcmp(mpctx->stream_open_filename, mpctx->filename) != 0 &&\n'
    '            !mpctx->stop_play)\n'
    '        {\n'
    '            mpctx->error_playing = MPV_ERROR_LOADING_FAILED;\n'
    '            open_demux_reentrant(mpctx);\n'
    '        }\n'
)

LOAD_FAIL_NEW = (
    '        // ' + MARKER + ': a segment was refused, not the file. Opened once\n'
    '        // more in any case, and that open may skip the first ones.\n'
    '        bool mak_gone = mpctx->mak_open_error == AVERROR_MAK_SOURCE_GONE;\n'
    '        process_hooks(mpctx, "on_load_fail");\n'
    '        if ((mak_gone || strcmp(mpctx->stream_open_filename, mpctx->filename) != 0) &&\n'
    '            !mpctx->stop_play)\n'
    '        {\n'
    '            mpctx->error_playing = MPV_ERROR_LOADING_FAILED;\n'
    '            mpctx->mak_open_may_skip = mak_gone;\n'
    '            open_demux_reentrant(mpctx);\n'
    '            mpctx->mak_open_may_skip = false;\n'
    '        }\n'
)

FILE_START = (
    '    mpctx->mak_open_retry_after = 0;\n'
    '    mpctx->shown_aframes = 0;\n'
)

FILE_START_NEW = '    mpctx->mak_unresolved = false; // ' + MARKER + '\n' + FILE_START

NEXT_ENTRY = (
    '        struct playlist_entry *new_entry = NULL;\n'
    '        if (mpctx->stop_play == PT_NEXT_ENTRY || mpctx->stop_play == PT_ERROR ||\n'
)

NEXT_ENTRY_NEW = (
    '        struct playlist_entry *new_entry = NULL;\n'
    '        mak_network_held_set(mpctx, false, 0);\n'
    '        // ' + MARKER + ': a file that failed to open for the network, a\n'
    '        // block or the server (patch_open_error.py) is held: idle with\n'
    '        // the playlist kept and no current entry, as after stop\n'
    '        // keep-playlist, instead of the next entry.\n'
    '        bool mak_held = mpctx->mak_network_hold &&\n'
    '            mpctx->stop_play == PT_ERROR &&\n'
    '            (mpctx->mak_open_cause == 1 || mpctx->mak_open_cause == 3 ||\n'
    '             mpctx->mak_open_cause == 4);\n'
    '        if (mak_held) {\n'
    '            MP_WARN(mpctx, "Holding the playlist: the file failed to open "\n'
    '                    "for the network.\\n");\n'
    '        } else\n'
    '        if (mpctx->stop_play == PT_NEXT_ENTRY || mpctx->stop_play == PT_ERROR ||\n'
)

PREV_CONTINUE = (
    '            playlist_prev_continue = mpctx->playing->playlist_prev_attempt &&\n'
    '                                     nothing_played;\n'
)

PREV_CONTINUE_NEW = (
    '            // ' + MARKER + ': not back past a file held for the network,\n'
    '            // a block or the server (mp_play_files).\n'
    '            playlist_prev_continue = mpctx->playing->playlist_prev_attempt &&\n'
    '                                     nothing_played &&\n'
    '                                     !(mpctx->mak_network_hold &&\n'
    '                                       mpctx->stop_play == PT_ERROR &&\n'
    '                                       (mpctx->mak_open_cause == 1 ||\n'
    '                                        mpctx->mak_open_cause == 3 ||\n'
    '                                        mpctx->mak_open_cause == 4));\n'
)

COMPLETED = (
    '        if (!new_entry)\n'
    '            mpctx->playlist->playlist_completed = true;\n'
)

COMPLETED_NEW = (
    '        if (!new_entry && !mak_held) // ' + MARKER + '\n'
    '            mpctx->playlist->playlist_completed = true;\n'
)


# ─── properties ────────────────────────────────────────────────────────

COMMAND_TABLE = (
    '    /* ' + MARKER + ' */\n'
    '    {"network-hold", mp_property_network_hold},\n'
    '    {"network-held", mp_property_network_held},\n'
    '    {"network-unresolved", mp_property_network_unresolved},\n'
    '    {"demuxer-read-retry", mp_property_demuxer_read_retry},\n'
    '    {"demuxer-read-skip", mp_property_demuxer_read_retry, .priv = (void *)1},\n'
    '    {"demuxer-read-cause", mp_property_demuxer_read_cause},\n'
    '    {"demuxer-retry-after", mp_property_demuxer_retry_after},\n'
)


# The cause and the Retry-After change with demuxer-read-error, which the
# cache update notifies (patch_read_error.py).
COMMAND_NOTIFY = (
    '      /* MAK_READ_ERROR_PATCH_V6 */ "demuxer-read-error", "demuxer-skipped-segments"),\n'
)

COMMAND_NOTIFY_NEW = (
    '      /* MAK_READ_ERROR_PATCH_V6 */ "demuxer-read-error", "demuxer-skipped-segments",\n'
    '      /* ' + MARKER + ' */ "demuxer-read-cause", "demuxer-retry-after"),\n'
)


def apply(p):
    for rel, marker in (('player/loadfile.c', 'MAK_READ_ERROR_PATCH_V6'),
                        ('player/loadfile.c', 'MAK_OPEN_ERROR_PATCH_V6')):
        if not p.marked(rel, marker):
            p.fail(f'{rel} has no {marker}: read_error and open_error run first')
            return
    feed = 'mak_demux_feed_seek(in->mak_feed);' in p.text('demux/demux.c')
    p.edits('player/core.h', [
        ('MPContext flags', CORE_FIELD, CORE_FIELD_NEW),
        ('MPContext open flag', CORE_OPEN, CORE_OPEN_NEW),
        ('prototypes', CORE_PROTO, CORE_PROTO_NEW),
    ])
    p.edits('demux/demux.h', [
        ('demux_get_reader_state proto', DEMUX_PROTO, DEMUX_PROTO_NEW),
        ('demux_reader_state mak_stalled', READER_FIELD, READER_FIELD_NEW),
        ('demuxer_params', PARAMS_HOLD, PARAMS_HOLD_NEW),
        ('struct demuxer', DEMUXER_FIELD, DEMUXER_FIELD_NEW),
    ])
    p.edits('demux/demux.c', [
        ('demux_internal fields', DEMUX_FIELDS, DEMUX_FIELDS_NEW),
        ('prototypes', PROTOS, PROTOS_NEW),
        ('read_packet wait', READ_GATE, READ_GATE_NEW),
        ('read_packet call', READ_CALL, READ_CALL_NEW),
        ('read_packet read error', READ_EOF,
         feed_over(READ_EOF_NEW, feed)),
        ('execute_seek', SEEK_CLEAR, SEEK_CLEAR_NEW),
        ('add_packet_locked', REFRESH_PACKET,
         p.asset('network_hold/demux_find_packet_insert.c').lstrip('\n') + '\n' + REFRESH_PACKET),
        ('add_packet_locked refresh', REFRESH_START, REFRESH_START_NEW),
        ('add_packet_locked refresh failed', REFRESH_FAILED, REFRESH_FAILED_NEW),
        ('execute_seek call', SEEK_CALL, SEEK_CALL_NEW),
        ('demux_open demuxer', DEMUXER_INIT, DEMUXER_INIT_NEW),
        ('queue_seek', QUEUE_SEEK, QUEUE_SEEK_NEW),
        ('initiate_refresh_seek', REFRESH_SEEK, REFRESH_SEEK_NEW),
        ('execute_cache_seek', CACHE_SEEK, CACHE_SEEK_NEW),
        ('open_given_type duration', OPEN_LEN, OPEN_LEN_NEW),
        ('demux_open loop', OPEN_LOOP, OPEN_LOOP_NEW),
        ('reader state', READER_STATE, READER_STATE_NEW),
        ('mak_demux_read_retry', DEMUX_FUNC,
         feed_over(p.asset('network_hold/demux_read_retry_insert.c'), feed).lstrip('\n') +
         '\n' + DEMUX_FUNC),
        ('demux_copy', DEMUX_COPY, DEMUX_COPY_NEW),
    ] + ([('execute_seek analysis', FEED_SEEK, FEED_SEEK_NEW)] if feed else []))
    p.edits('demux/demux_lavf.c', [
        ('lavf_priv_t', LAVF_PRIV, LAVF_PRIV_NEW),
        ('demux_open_lavf', LAVF_OPEN_FUNC, LAVF_OPEN_FUNC_NEW),
        ('demux_open_lavf options', LAVF_OPTS, LAVF_OPTS_NEW),
        ('demux_open_lavf opaque', LAVF_OPAQUE, LAVF_OPAQUE_NEW),
        ('demux_lavf_read_packet', LAVF_READ, LAVF_READ_NEW),
        ('demux_lavf_read_packet tries', LAVF_TRIES, LAVF_TRIES_NEW),
        ('demux_seek_lavf', LAVF_SEEK, LAVF_SEEK_NEW),
        ('demux_open_lavf opened', LAVF_OPENED, LAVF_OPENED_NEW),
        ('demux_seek_lavf seek', LAVF_SEEK_CALL, LAVF_SEEK_CALL_NEW),
        ('demux_seek_lavf failed', LAVF_SEEK_FAILED, LAVF_SEEK_FAILED_NEW),
    ])
    p.edits('player/playloop.c', [
        ('helpers', WAIT_EVENTS, WAIT_EVENTS_NEW),
        ('reset_playback_state', RESET_STATE, RESET_STATE_NEW),
        ('set_pause_state', PAUSE, PAUSE_NEW),
        ('handle_update_cache', CACHE_HELD, CACHE_HELD_NEW),
    ])
    p.edits('player/loadfile.c', [
        ('start_open', START_OPEN, START_OPEN_NEW),
        ('open_demux_thread params', OPEN_PARAMS, OPEN_PARAMS_NEW),
        ('open_demux_thread', OPEN_DONE, OPEN_DONE_NEW),
        ('open_demux_reentrant adopt', ADOPT, ADOPT_NEW),
        ('open_demux_reentrant cause', OPEN_CAUSE, OPEN_CAUSE_NEW),
        ('play_current_file start', FILE_START, FILE_START_NEW),
        ('play_current_file on_load_fail', LOAD_FAIL, LOAD_FAIL_NEW),
        ('play_current_file playlist-prev', PREV_CONTINUE, PREV_CONTINUE_NEW),
        ('mp_play_files next entry', NEXT_ENTRY, NEXT_ENTRY_NEW),
        ('mp_play_files completed', COMPLETED, COMPLETED_NEW),
    ])
    seam.getters(p, p.asset('network_hold/network_hold_command_insert.c'))
    seam.table(p, COMMAND_TABLE)
    p.edits('player/command.c', [
        ('cache update notification', COMMAND_NOTIFY, COMMAND_NOTIFY_NEW),
    ])


anchor.main(apply, 'patch_network_hold', marker=MARKER)
