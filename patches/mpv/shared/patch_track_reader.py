#!/usr/bin/env python3
# Copyright © 2026 & onwards, Alessandro Di Ronza <ales.drnz@gmail.com>.
# All rights reserved.
# Use of this source code is governed by BSD 3-Clause license that can be found in the LICENSE file.

"""Reads the samples of a track, exactly, at any position, and measures it.

The asynchronous commands mak-track-*, described in
track_reader/track_command_insert.c, for the track that plays or any entry
of the playlist. The reader behind them is audio/mak_reader.c, whose header
says what sample N is and which formats are read with a seek; what it
measures is in audio/mak_levels.h. It opens the source as the analysis
does, with the functions of patch_bulk_analysis.py, which must run first:
this patch is part of it, without a switch of its own.

A file or a stream that the player downloads is read from the cache of its
demuxer, while it downloads (demux/mak_cursor.h): the packets the player reads
are the samples it plays, and the server sees one download.

The end of the file closes the readers of its entry: a read in progress stops
at its next packet, and answers "closed".

An entry that does not play yet is opened with its own options over those of
the player. During playback the player's hold those of the file that plays,
so mak_config_copy_base, in m_config_frontend.c, copies them with the values
they had before it.

Files touched
=============

    demux/mak_cursor.h                NEW, on functions of demux/demux.c
    demux/demux.c, packet.h           the stretch each packet belongs to
    audio/mak_reader.h/.c             NEW
    audio/mak_source.h/.c             NEW
    audio/mak_levels.h/.c             NEW
    options/m_config_frontend.h/.c    mak_config_copy_base
    player/mak_property_headers.inc   the includes
    player/mak_property_getters.inc   the commands' functions
    player/command.c                  the entries of mp_cmds[]
    player/loadfile.c                 closes the readers with the file
    player/main.c                     and all of them with the core
    meson.build                       the new sources

Usage: patch_track_reader.py <mpv source dir>
"""
from __future__ import annotations

import sys
from pathlib import Path

sys.dont_write_bytecode = True
sys.path.insert(0, str(Path(__file__).resolve().parents[2] / '_lib'))
import anchor  # noqa: E402
import property_seam as seam  # noqa: E402

MARKER = 'MAK_TRACK_READER_PATCH_V5'

# After the first command: the comparison with the release before splits the
# list at its commas, and the first one starts it.
IGNORE = '    { "ignore", cmd_ignore, .is_ignore = true, .is_noisy = true, },\n'

COMMANDS = f"""
    /* {MARKER} */
    {{ "mak-track-open", cmd_mak_track_open,
        {{
            {{"exact", OPT_BOOL(v.b), .defval = &(const bool){{true}}}},
            {{"entry", OPT_INT64(v.i64), .defval = &(const int64_t){{0}}}},
            {{"url", OPT_STRING(v.s), OPTDEF_STR("")}},
            {{"live", OPT_BOOL(v.b), .defval = &(const bool){{false}}}},
        }},
        .spawn_thread = true,
        .can_abort = true,
    }},
    {{ "mak-track-read", cmd_mak_track_read,
        {{
            {{"id", OPT_INT64(v.i64)}},
            {{"first", OPT_INT64(v.i64), M_RANGE(0, INT64_MAX / 4)}},
            {{"count", OPT_INT64(v.i64), M_RANGE(1, INT32_MAX)}},
        }},
        .spawn_thread = true,
        .can_abort = true,
    }},
    {{ "mak-track-bins", cmd_mak_track_bins,
        {{
            {{"id", OPT_INT64(v.i64)}},
            {{"first", OPT_INT64(v.i64), M_RANGE(0, INT64_MAX / 4)}},
            {{"per_bin", OPT_INT64(v.i64), M_RANGE(1, INT32_MAX)}},
            {{"bins", OPT_INT64(v.i64), M_RANGE(1, 1 << 24)}},
        }},
        .spawn_thread = true,
        .can_abort = true,
    }},
    {{ "mak-track-measure", cmd_mak_track_measure,
        {{
            {{"id", OPT_INT64(v.i64)}},
            {{"until", OPT_INT64(v.i64), .defval = &(const int64_t){{INT64_MAX}}}},
            {{"loudness", OPT_BOOL(v.b), .defval = &(const bool){{false}}}},
        }},
        .spawn_thread = true,
        .can_abort = true,
    }},
    {{ "mak-track-growth", cmd_mak_track_growth, {{ {{"id", OPT_INT64(v.i64)}} }} }},
    {{ "mak-track-close", cmd_mak_track_close, {{ {{"id", OPT_INT64(v.i64)}} }} }},
"""

CONFIG_H = 'void m_config_restore_backups(struct m_config *config);\n'

CONFIG_DECLARATION = f"""
// {MARKER}: sets every option of [dst] to the value it has in [src] outside
// of a file, before the per-file options. Both are of mp_opt_root.
void mak_config_copy_base(struct m_config *dst, struct m_config *src);
"""

CONFIG_C = 'void m_config_restore_backups(struct m_config *config)\n'

CONFIG_DEFINITION = f"""// {MARKER}
static void mak_copy_value(struct m_config *dst, struct m_config *src,
                           struct m_config_option *co, void *value)
{{
    struct m_config_option *to = &dst->opts[co - src->opts];
    if (co->data && to->data && !m_option_equal(co->opt, to->data, value))
        m_config_set_option_raw(dst, to, value, 0);
}}

void mak_config_copy_base(struct m_config *dst, struct m_config *src)
{{
    mp_assert(dst->num_opts == src->num_opts);
    for (int n = 0; n < src->num_opts; n++)
        mak_copy_value(dst, src, &src->opts[n], src->opts[n].data);
    for (struct m_opt_backup *bc = src->backup_opts; bc; bc = bc->next)
        mak_copy_value(dst, src, bc->co, bc->backup);
}}

"""

PACKET_FIELD = '    struct demux_packet *next;\n'

QUEUE_FIELD = '    bool is_eof;            // received true EOF here\n'

QUEUE_FIELDS = QUEUE_FIELD + f"""
    // {MARKER}: mak_serial, new each time the queue is emptied; mak_first,
    // the stretch it begins with, -1 before the first packet; mak_start and
    // mak_end, the track starts and ends here, with nothing missing since the
    // last packet; mak_count, the packets that came; mak_last, where the last
    // one ends.
    uint64_t mak_serial;
    int64_t mak_count;
    double mak_last;
    int64_t mak_from;       // the first packet since the last jump in time
    int mak_first;
    bool mak_start, mak_end;
"""

STREAM_FIELD = '    struct demux_queue *queue;\n'

STREAM_FIELDS = STREAM_FIELD + f"""
    // {MARKER}: the first packet the stream gave when it opened.
    struct mak_first_packet {{
        bool known;
        double pts, dts;
        int64_t pos;
        uint32_t skip;
    }} mak_start;
    // The packet before, while mak_first_times is at work.
    struct mak_early {{
        int packets;            // -1: done
        double dts, duration, by;
    }} mak_early;
"""

REFRESH = '        ds->back_seek_pos = ref_pts;\n    // Avoid refresh seek'

REFRESHED = f"""        ds->back_seek_pos = ref_pts;
    if (mak_at_start(in, ref_pts)) // {MARKER}
        return;
    // Avoid refresh seek"""

QUEUE = 'static bool queue_seek(struct demux_internal *in, double seek_pts, int flags,\n                       bool clear_back_state)\n{\n'

QUEUED = f"""// {MARKER}: whether [pts] is where a file that nothing was read from yet
// stands. A seek there can land after the first packet (an MP4 leaves out the
// one before time 0, an MP3 of 8 kHz a frame), which the decoder needs, and on
// the network it asks the server again.
static bool mak_at_start(struct demux_internal *in, double pts)
{{
    return in->after_seek_to_start && !in->seeking && !in->low_level_seeks &&
           pts != MP_NOPTS_VALUE && pts <= in->d_thread->start_time;
}}

""" + QUEUE

FRESH = '    } else {\n        switch_to_fresh_cache_range(in);\n'

FRESHER = f"""    }} else if (!set_backwards && !(flags & (SEEK_FACTOR | SEEK_FORWARD)) &&
               mak_at_start(in, seek_pts)) {{
        // {MARKER}: there already.
""" + FRESH

INTERNAL_FIELD = '    struct mak_feed_guard *mak_guard;\n'

INTERNAL_FIELDS = INTERNAL_FIELD + f"""
    // {MARKER}: the stretches of packets that follow each other (cursors,
    // below). mak_idle: the reading stopped, ahead of the playback.
    int mak_run, mak_run_first, mak_run_latest;
    uint64_t mak_serials;
    bool mak_idle;
"""

PROTO = 'static void add_packet_locked(struct sh_stream *stream, demux_packet_t *dp);\n'

PROTOS = PROTO + f"""// {MARKER}
static void mak_run_seek(struct demux_internal *in);
static void mak_run_packet(struct demux_internal *in, struct demux_queue *q,
                           struct demux_packet *dp);
static void mak_run_clear(struct demux_queue *q);
static void mak_first_times(struct demux_stream *ds, struct demux_packet *dp);
static void mak_queues_end(struct demux_internal *in);
"""

CLEAR = '    queue->is_eof = false;\n    queue->is_bof = false;\n}\n'

ADD = '    double ts = dp->dts == MP_NOPTS_VALUE ? dp->pts : dp->dts;\n    if (dp->segmented)\n        ts = MP_PTS_MIN(ts, dp->end);\n\n    if (ts != MP_NOPTS_VALUE)\n        in->demux_ts = ts;\n'

APPEND = '        queue->head = queue->tail = dp;\n    }\n'

JOIN = '            q1->tail = q2->tail;\n'

FULL = '    if (total_fw_bytes >= in->max_bytes) {\n'

AHEAD = '    if (!read_more && !prefetch_more && !refresh_more) {\n'

READ = '    in->nav_pump = false;\n    in->after_seek = false;\n'

END = '                mark_stream_eof(in->streams[n]->ds);\n'

SEEK = '    int flags = in->seek_flags;\n    double pts = in->seek_pts;\n'

# A range of a second or less is resumed from before the start of the file
# (execute_cache_seek goes back 1 s from its end), and mpv forgets that it
# begins the track: with refreshing set nothing is added at its front, so it
# does as much as before.
SEEK_START = '                ds->selected && !ds->refreshing;\n'

SEEK_START_NEW = (
    '                ds->selected && (!ds->refreshing ||  // ' + MARKER + '\n'
    '                                 in->current_range->streams[n]->is_bof);\n'
)

DEMUX = [
    ('read_packet start', SEEK_START, SEEK_START_NEW),
    ('includes', '#include "mak_demux_feed.h"\n',
     '#include "mak_demux_feed.h"\n#include "mak_cursor.h"\n'
     '#include <libavcodec/packet.h>\n#include <libavutil/intreadwrite.h>\n'),
    ('demux_queue fields', QUEUE_FIELD, QUEUE_FIELDS),
    ('demux_stream field', STREAM_FIELD, STREAM_FIELDS),
    ('refresh_track', REFRESH, REFRESHED),
    ('queue_seek', QUEUE, QUEUED),
    ('queue_seek at the start', FRESH, FRESHER),
    ('demux_internal fields', INTERNAL_FIELD, INTERNAL_FIELDS),
    ('prototypes', PROTO, PROTOS),
    ('clear_queue', CLEAR, CLEAR[:-2] + '    mak_run_clear(queue);\n}\n'),
    ('add_packet_locked times', ADD, '    mak_first_times(ds, dp);\n' + ADD),
    ('add_packet_locked', APPEND,
     APPEND + '    mak_run_packet(in, queue, dp);\n'),
    ('attempt_range_joining', JOIN,
     JOIN + '            q1->mak_end = q2->mak_end;\n'
     '            q1->mak_last = q2->mak_last;\n'),
    ('read_packet cache full', FULL, FULL + '        in->mak_idle = true;\n'),
    ('read_packet read-ahead reached', AHEAD,
     AHEAD + '        in->mak_idle = true;\n'),
    ('read_packet read', READ, READ + '    in->mak_idle = false;\n'),
    ('read_packet end', END, END + '            mak_queues_end(in);\n'),
    ('execute_seek', SEEK, SEEK + '    mak_run_seek(in);\n'),
]

RELEASE = '    mak_scan_core_release(mpctx->global->mak_core);'

CLOSE = '    mak_scan_file_closed(mpctx->global, mpctx->demuxer);\n'


def apply(p):
    for name in ('mak_reader.h', 'mak_reader.c', 'mak_source.h',
                 'mak_source.c', 'mak_levels.h', 'mak_levels.c'):
        p.new_file(f'audio/{name}', p.asset(f'track_reader/{name}'))
    p.new_file('demux/mak_cursor.h', p.asset('track_reader/mak_cursor.h'))
    p.edits('demux/packet.h', [
        ('demux_packet field', PACKET_FIELD,
         PACKET_FIELD + f'    int mak_run;      // {MARKER}: demux.c internal\n'
         '    int64_t mak_nth;  // the packets before it in its queue\n'
         '    bool mak_jump;    // its time does not follow the one before\n'),
    ])
    if p.edits('demux/demux.c', DEMUX):
        p.write('demux/demux.c', p.text('demux/demux.c').rstrip('\n') + '\n'
                + p.asset('track_reader/cursor_insert.c'))
    seam.headers(p, (
        f'/* {MARKER} */\n'
        '#include "audio/mak_reader.h"\n'
        '#include "audio/mak_scan_internal.h"\n'
        '#include "common/av_common.h"\n'
        '#include "demux/mak_cursor.h"\n'
        '#include "misc/node.h"\n'))
    seam.getters(p, p.asset('track_reader/track_command_insert.c'))
    p.edits('player/command.c', [
        ('mp_cmds', IGNORE, IGNORE + COMMANDS),
    ])
    p.edits('player/loadfile.c', [
        ('includes', '#include "audio/mak_scan.h"\n',
         f'#include "audio/mak_scan.h"\n#include "audio/mak_reader.h" // {MARKER}\n'),
        ('file close', CLOSE,
         CLOSE + '    if (mpctx->playing)\n'
         '        mak_readers_close(mpctx->global, mpctx->playing->id);\n'),
    ])
    p.edits('player/main.c', [
        ('includes', '#include "audio/mak_core.h" // MAK_CORE_STATE_PATCH_V1\n',
         '#include "audio/mak_core.h" // MAK_CORE_STATE_PATCH_V1\n'
         f'#include "audio/mak_reader.h" // {MARKER}\n'),
        ('mp_destroy', RELEASE,
         '    mak_readers_close(mpctx->global, 0);\n' + RELEASE),
    ])
    p.edits('options/m_config_frontend.h', [
        ('declaration', CONFIG_H, CONFIG_H + CONFIG_DECLARATION),
    ])
    p.edits('options/m_config_frontend.c', [
        ('definition', CONFIG_C, CONFIG_DEFINITION + CONFIG_C),
    ])
    p.edits('meson.build', [
        ('source list', "    'audio/mak_scan.c',\n",
         f"    # {MARKER}\n    'audio/mak_levels.c',\n    'audio/mak_reader.c',\n    'audio/mak_source.c',\n    'audio/mak_scan.c',\n"),
    ])


anchor.main(apply, 'patch_track_reader', marker=MARKER)
