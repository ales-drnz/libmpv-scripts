#!/usr/bin/env python3
# Copyright © 2026 & onwards, Alessandro Di Ronza <ales.drnz@gmail.com>.
# All rights reserved.
# Use of this source code is governed by BSD 3-Clause license that can be found in the LICENSE file.

"""Adds a process-wide bulk waveform analyzer to libmpv.

Problem
=======

A waveform overview needs the *entire* min/max envelope of the track
immediately on file load, not progressively as the audio plays. The
existing `pcm-tap-frame` property only ever exposes the *latest*
~85 ms of post-DSP samples; a wrapper that polls it can build a
progressive envelope as playback advances, but cannot show the
silent / loud regions ahead of the playhead.

This patch ships a separate, libav-direct decode path that runs on a
detached coordinator thread the moment a file finishes loading. The
coordinator probes the source, partitions the bin output across
`MAK_WAVEFORM_WORKERS` worker threads (4 by default), and spawns one
worker per region. Each worker opens its own `AVFormatContext`, seeks
to its assigned `[sample_start, sample_end)` slice, decodes to mono
Float32, and updates a disjoint output slice — no locking on the
decode hot path.

Single-level fixed-resolution envelope
======================================

The output is a single envelope of exactly `MAK_WAVEFORM_BINS` min/max
pairs (2000), or fewer if the track is shorter than that many samples.
This is sized for a single-audio player's overview strip — not a DAW
with deep zoom — so one fixed resolution is enough.

Gating
======

The analyzer is OFF by default. It only runs when the read-write flag
property `waveform-enabled` is set true. `mak_scan_start()`
self-gates on this flag, so `loadfile.c` can call it unconditionally
on every file-load — it is a cheap no-op while disabled. Enabling the
flag mid-track kicks the analyzer for the already-loaded file.

Performance (Apple Silicon M-series, 5 minutes audio per file,
median of 5 runs, host ffmpeg 8.x):

    file                 single-thread    parallel-4w
    sine FLAC                  ~165 ms          ~46 ms
    complex FLAC               ~175 ms          ~49 ms
    pinknoise FLAC             ~190 ms          ~54 ms
    pinknoise MP3              ~200 ms          ~60 ms

Even single-thread is ~1500x realtime; parallel-4w is ~5000-6500x.

Threading
=========

One coordinator + N workers. Coordinator owns the per-track
`AVCodecParameters` snapshot, the global min/max bin arrays, and the
join point for the workers. Workers write to disjoint slices of those
arrays (no overlap by construction → no mutex on the hot path). Final
commit to the analysis (`struct mak_analysis`) is done by the coordinator
under its `wave_lock`, only if it was not cancelled.

Cancellation
============

Detached coordinator (never joined). Each `start()` cancels the analysis
of the same core and makes a new one, and the close of the file cancels
one that still runs. Coordinator and workers hold their own analysis and:
  - exit once it is cancelled: a worker within
    MAK_WAVE_CANCEL_CHECK_INTERVAL samples (4096, about 85 ms at
    48 kHz), the coordinator at its next pass of the 100 ms publish
    loop, a blocked open or read through the interrupt callback,
  - refuse to commit the final result once it is cancelled.

This avoids blocking the mpv main thread on a still-decoding analysis
during a track-change boundary.

Two strategies, one property
============================

The coordinator probes the source with libav and picks the strategy
automatically (no URL-scheme heuristic; the one caller hint is the length
of a stream that tells none, below), exposing the
result through the single `waveform-data` property so the wrapper never
has to care which path produced the envelope:

  * **Complete, seekable file** (local OR an HTTP byte-range file such as
    a Plex/Jellyfin direct-play part): the bulk path. Workers seek to
    disjoint regions and the full envelope lands at once (state `ready`).
    Local files fan out to all workers when their format seeks to an exact
    sample (FLAC, WAV, AIFF, MP4, Ogg, WavPack, TTA, APE, CAF, not ADPCM);
    each later worker decodes a pre-roll before its region and places
    frames where one sequential decode would, so the result is the same.
    Other formats, and an HTTP file, use ONE worker —
    re-opening a signed / connection-capped URL N times can throttle or
    desync, so a single sequential reader is the safe choice.

  * **HTTP file played from its start, with mpv's cache in memory** (the
    default): no re-open. `mak_feed.c` attaches a packet feed to the
    demuxer (`demux/mak_demux_feed.h`, a side consumer like `dump-cache`):
    the cached audio packets are replayed, then every new one is queued as
    mpv downloads it, and a thread of its own decodes them into the same
    bins (read as `decoding` while it fills, with the bins it reached as
    `coverage_bins`; af-tap fold off; `ready` after the pass reaches the
    end). The file is downloaded once. When one
    clean pass is not possible (playback starting further in, any seek the
    cache cannot serve, an audio track switch, a cut download, the cache off
    or on disk, a file larger than the forward cache, a read-ahead that
    stops before the end, a timeline), the analysis goes to the
    single-worker re-open above, so the result is never partial.

  * **HLS and DASH over HTTP, with a length**: decoded from the cache like
    the HTTP file above, and never re-opened, as with a hint (below). A
    segment that was lost leaves the scan incomplete.

  * **Live or non-seekable source, and DASH/HLS the cache cannot give
    whole**: PROGRESSIVE. The bulk path is invalid
    (no complete file to seek). Detected from the libav demuxer NAME
    (DASH/HLS report "seekable" within segments, so the name is the
    reliable discriminator) plus `AVFMTCTX_UNSEEKABLE` / a non-seekable
    AVIO. We lay out a fixed bin axis from mpv's duration and grow it
    bin-by-bin from playback: the af chain "in" filter (PRE side) folds
    each PRE-DSP frame into the envelope per-bin by PTS (state
    `progressive`). See `mak_waveform_fold_samples` and
    `patch_filter_label_tap.py` → `mak_waveform_tap_in`.

  * **HTTP stream that cannot seek and tells no length, with a hint** (a
    transcode from a music server: chunked, no byte ranges, no
    Content-Length). The client sets the per-file option
    `waveform-duration-hint` (seconds, 0 for none, at most 5e6) to the
    length it knows, and the cache feed above decodes the stream with that
    length as its axis, `decoding` while the cache fills. A duration mpv
    knows (Content-Length from a server without byte ranges) wins over the
    hint, and a stream that only seeks with `force-seekable` counts as one
    that cannot. The pass ends at the first of the end of the stream and
    the hinted length, so a wrong hint still ends `ready`: a short one
    covers the hint and leaves the rest of the stream out; a long one ends
    at the end of the stream, its bins trimmed after the last one filled as
    for a duration that overshoots (the reader leaves them out,
    `total_bins` keeps the hinted axis). A pass that cannot be clean, or
    that ends on a read error (the connection dropped before the end),
    grows from playback on the hinted axis instead of opening the stream
    again, which would start a second transcode, and the loudness scan
    reports unavailable. Not read for any other source; without a hint the
    stream goes to one of the two strategies below.

  * **Unknown duration** (true live): no fixed `[0, total]` axis exists, so
    state `rolling` — a sliding window of ABSOLUTE media-time bins, grown by
    the same af-tap fold and retained in lockstep with the demuxer's seekable
    cache (state `rolling`, `range_start_us`/`range_end_us` give the absolute
    span; bins older than the cache begin are evicted, never before). See
    `arm_rolling` + `mak_waveform_update_cache_range`.

The progressive path taps the af chain directly, so there is no link-time
dependency on `patch_pcm_tap.py` (which now serves only the visualizer).

Multi-Player note
=================

Each core has its own analysis and its own two flags (`struct mak_core`,
patch_core_state.py, which must run first). A file a Player loads or closes
touches no analysis of another one. Shared by the process on purpose: the
count of live threads, which the exit waits for, the flag that stops them
all then, and the descriptors kept for fd:// files.

Files patched
=============

    audio/mak_analysis.h/.c  NEW: one analysis, counted by reference
    audio/mak_waveform.h   NEW: waveform product API and scan-engine interface
    audio/mak_waveform.c   NEW: waveform state, with its parts
                           mak_waveform_grow.c, _fed.c, _read.c, _internal.h
    audio/mak_scan.h       NEW: scan engine API
    audio/mak_scan.c       NEW: lifetime, entry points
    audio/mak_scan_coord.c NEW: coordinator
    audio/mak_scan_fd.c    NEW: descriptors of fd:// files
    audio/mak_scan_worker.c  NEW: one worker's decode and binning
    audio/mak_scan_source.c  NEW: opening a URL or a descriptor
    audio/mak_scan_internal.h  NEW: what the parts share
    audio/mak_feed.h/.c    NEW: cache-fed engine
    demux/mak_demux_feed.h/.c  NEW: packet feed queue
    demux/demux.c          feed field, push, end of file, release, attach,
                           copy of the estimated duration flag
    demux/demux.h          the estimated duration flag of struct demuxer
    demux/demux_lavf.c     sets it when lavf took the duration from the
                           bitrate
    player/loadfile.c      kicks `mak_scan_start` before FILE_LOADED, and
                           `mak_scan_file_closed` when the file closes
    player/mak_property_headers.inc   the includes the getters need
    player/mak_property_getters.inc   the getter/setter
    player/mak_property_table.inc     the property entries
    player/command.c       duration-estimated notified with duration
    player/main.c          setup in mp_create, teardown in mp_destroy
    options/options.h/.c   the waveform-duration-hint option
    meson.build            new source files added to the build

Layout
======

The C sources are REAL files in `bulk_analysis/` next to this script:

    mak_wave_fold.h     shared min/max-per-bin kernel
    mak_analysis.h/.c   one analysis: its results, their locks, its cancel,
                        counted by reference
    mak_waveform.h      waveform product API + scan-engine interface
                        (MAK_WAVEFORM_BINS / _WORKERS #defines live here —
                        single source of truth)
    mak_waveform.c      waveform state and the scan-engine interface
                        (publish, commit)
    mak_waveform_grow.c progressive and rolling: grown from playback
    mak_waveform_fed.c  filled by one sequential decode, on a growing axis
    mak_waveform_read.c the waveform-data node
    mak_waveform_internal.h  what those four share
    mak_scan.h          scan engine API (mak_scan_start)
    mak_scan.c          lifetime of the threads and entry points
    mak_scan_coord.c    coordinator: source classify, workers, commit;
                        drives the waveform product, loudness rides woven
    mak_scan_fd.c       the duplicate a loaded fd://N file keeps
    mak_scan_worker.c   one worker: decode of its region, binning into its
                        slice, the loudness accumulator woven in
    mak_scan_source.c   opening a URL or an fd://N duplicate (pread)
    mak_scan_internal.h the worker's slice and the calls between the parts
    mak_feed.h/.c       cache-fed engine for a seekable network file
    mak_demux_feed.h/.c packet feed queue between demuxer and engine
    demux_feed_insert.c mak_demux_feed_attach, appended to demux/demux.c
    waveform_command_insert.c  property getters and setter added to
                        player/mak_property_getters.inc (waveform-data,
                        waveform-enabled, duration-estimated, source-live)

This script is only the applier: it copies the sources into the tree
and performs the anchored edits below. Tuning notes: BINS=2000 sizes
the overview strip of a single-audio player (16 KB/track); WORKERS=4
is near-linear on local files — beyond that I/O contention hurts.

Usage
=====

    python3 patch_bulk_analysis.py <mpv_source_dir>

Composes with `patch_pcm_tap.py`, `patch_audio_output_state.py`,
`patch_embedded_cover_art.py`, `patch_prefetch.py`: disjoint
anchors. The property edits go through the seam of player/command.c
(patch_property_seam.py, which must run first).
"""
import sys
from pathlib import Path

sys.dont_write_bytecode = True
sys.path.insert(0, str(Path(__file__).resolve().parents[2] / '_lib'))
import anchor  # noqa: E402
import property_seam as seam  # noqa: E402

# Provenance tag stamped into every patched region and generated file so a
# patched mpv tree is easy to grep. A file that already carries it is left
# alone, so a second run changes nothing; the generated files are refreshed.
MARKER = 'MAK_WAVEFORM_PATCH_V5'


# ─── player/loadfile.c ────────────────────────────────────────────────

LOADFILE_INCLUDE_PRISTINE = '#include "audio/out/ao.h"'

LOADFILE_INCLUDE_PATCHED = (
    '#include "audio/out/ao.h"\n'
    '/* ' + MARKER + ' */\n'
    '#include "audio/mak_scan.h"'
)


# Anchor: the FILE_LOADED notification line. The start() call goes right
# before it: the scan duplicates an fd://N source in start(), and a client
# may reuse N as soon as it hears the event (dup2 in analysis_fd_test
# reuse), so the duplicate must exist by then. start() self-gates on
# waveform-enabled, so this unconditional call is a cheap no-op when the
# analyzer is disabled. Pristine line lifted from mpv 0.41.0.
LOADFILE_NOTIFY_PRISTINE = (
    '    mp_notify(mpctx, MPV_EVENT_FILE_LOADED, NULL);'
)

LOADFILE_NOTIFY_PATCHED = (
    '    /* ' + MARKER + ' */\n'
    '    mak_scan_start(mpctx->stream_open_filename, '
    'get_time_length(mpctx),\n'
    '                   mpctx->opts->mak_waveform_duration_hint,\n'
    '                   mpctx->demuxer ? mpctx->demuxer->filetype : NULL,\n'
    '                   mpctx->demuxer ? mpctx->demuxer->is_network : false,\n'
    '                   mpctx->demuxer ? mpctx->demuxer->seekable &&\n'
    '                       !mpctx->demuxer->partially_seekable : false,\n'
    '                   mpctx->global, mpctx->log, mpctx->demuxer,\n'
    '                   mpctx->current_track[0][STREAM_AUDIO]\n'
    '                       ? mpctx->current_track[0][STREAM_AUDIO]->stream\n'
    '                       : NULL);\n'
    '    mp_notify(mpctx, MPV_EVENT_FILE_LOADED, NULL);'
)


# Anchor: the close of the file in play_current_file, which every end goes
# through (stop, the next file, an error, the end of the playlist), right
# before the demuxer goes. An analysis still running for the file stops
# there, instead of downloading and decoding it for nobody. With keep-open
# the file stays loaded at its end and the analysis goes on. Pristine lines
# lifted from mpv 0.41.0.
LOADFILE_CLOSE_PRISTINE = (
    '    mpctx->playback_initialized = false;\n'
    '\n'
    '    uninit_demuxer(mpctx);\n'
)

LOADFILE_CLOSE_PATCHED = (
    '    mpctx->playback_initialized = false;\n'
    '\n'
    '    /* ' + MARKER + ' */\n'
    '    mak_scan_file_closed(mpctx->global, mpctx->demuxer);\n'
    '    uninit_demuxer(mpctx);\n'
)


# ─── options/options.h, options/options.c ─────────────────────────────

# The per-file option waveform-duration-hint: the length a client already
# knows for a network stream that tells none (a transcode from a music
# server), read by mak_scan_start at FILE_LOADED. At most
# MAK_WAVEFORM_FED_MAX_SECS (5e6 s, mak_waveform.h), the longest axis the
# analysis lays out: a longer hint is refused, as the option refuses any
# value out of range, and the file plays without one. Next to
# prefetch-playlist, whose opener never reads it (patch_prefetch.py ignores
# it when it compares the per-file options of two entries). Pristine lines lifted from mpv
# 0.41.0.
OPTIONS_H_PRISTINE = '    bool prefetch_open;\n'

OPTIONS_H_PATCHED = (
    '    bool prefetch_open;\n'
    '    /* ' + MARKER + ' ─── waveform-duration-hint */\n'
    '    double mak_waveform_duration_hint;\n'
)

OPTIONS_C_PRISTINE = '    {"prefetch-playlist", OPT_BOOL(prefetch_open)},\n'

OPTIONS_C_PATCHED = (
    '    {"prefetch-playlist", OPT_BOOL(prefetch_open)},\n'
    '    /* ' + MARKER + ' */\n'
    '    {"waveform-duration-hint", OPT_DOUBLE(mak_waveform_duration_hint),\n'
    '        M_RANGE(0, 5e6)}, /* MAK_WAVEFORM_FED_MAX_SECS */\n'
)


# ─── the property seam of player/command.c ───────────────────────────

# The two entries, in player/mak_property_table.inc.
COMMAND_TABLE = (
    '    /* ' + MARKER + ' */\n'
    '    {"waveform-data", mp_property_waveform_data},\n'
    '    {"waveform-enabled", mp_property_waveform_enabled},\n'
    '    {"duration-estimated", mp_property_duration_estimated},\n'
    '    {"source-live", mp_property_source_live},\n'
)

# The getter/setter, bulk_analysis/waveform_command_insert.c, goes in
# player/mak_property_getters.inc; its headers in
# player/mak_property_headers.inc.
COMMAND_INCLUDE = (
    '/* ' + MARKER + ' */\n'
    '#include "audio/mak_analysis.h"\n'
    '#include "audio/mak_core.h"\n'
    '#include "audio/mak_scan.h"\n'
    '#include "audio/mak_waveform.h"\n'
    '#include "demux/demux.h"\n'
)


# duration-estimated changes with the duration: the same event notifies it.
# Pristine line lifted from mpv 0.41.0.
COMMAND_EVENT_PRISTINE = '    E(MP_EVENT_DURATION_UPDATE, "duration"),\n'
COMMAND_EVENT_PATCHED = (
    '    /* ' + MARKER + ' */\n'
    '    E(MP_EVENT_DURATION_UPDATE, "duration", "duration-estimated"),\n'
)


# ─── player/main.c ────────────────────────────────────────────────────

# Bracket every core's lifetime so the last mp_destroy drains the detached
# analysis threads (see "lifetime" in mak_scan.c). Pristine lines lifted from
# mpv 0.41.0.
MAIN_INCLUDE_PRISTINE = '#include "screenshot.h"'

MAIN_INCLUDE_PATCHED = (
    '#include "screenshot.h"\n'
    '/* ' + MARKER + ' */\n'
    '#include "audio/mak_scan.h"'
)

MAIN_DESTROY_PRISTINE = (
    'void mp_destroy(struct MPContext *mpctx)\n'
    '{\n'
    '    mp_shutdown_clients(mpctx);'
)

MAIN_DESTROY_PATCHED = (
    'void mp_destroy(struct MPContext *mpctx)\n'
    '{\n'
    '    mp_shutdown_clients(mpctx);\n'
    '    /* ' + MARKER + ' */\n'
    '    mak_scan_core_release(mpctx->global->mak_core);'
)

MAIN_CREATE_PRISTINE = '    mp_time_init();\n'

MAIN_CREATE_PATCHED = (
    '    mp_time_init();\n'
    '    /* ' + MARKER + ' */\n'
    '    mak_scan_core_acquire();\n'
)


# ─── demux/demux.h, demux/demux_lavf.c: an estimated duration ──────────

# Whether lavf estimated the duration from the bitrate (an MP3 without a
# Xing header, a body whose length a server guessed). The waveform of a
# stream with a duration hint takes the hint over such a duration (see
# mak_scan_start), and the property duration-estimated tells a client,
# which may hold the real length. Copied to the player's demuxer with the
# duration. Pristine lines lifted from mpv 0.41.0.
DEMUX_H_EDITS = [
    ('demuxer field',
     '    double duration;  // -1 if unknown\n',
     '    double duration;  // -1 if unknown\n'
     '    /* ' + MARKER + ' */\n'
     '    bool mak_duration_estimated; // duration from the bitrate\n'
     '    bool mak_duration_unknown; // no duration when it opened\n'),
]

DEMUX_LAVF_EDITS = [
    ('duration set',
     '    demuxer->duration = duration;\n',
     '    demuxer->duration = duration;\n'
     '    /* ' + MARKER + ' */\n'
     '    demuxer->mak_duration_estimated =\n'
     '        priv->avfc->duration_estimation_method == AVFMT_DURATION_FROM_BITRATE;\n'),
]


# ─── demux/demux.c ────────────────────────────────────────────────────

# The packet feed of the cache-fed analysis (mak_demux_feed.h): the demuxer
# owns one reference, pushes each new packet of the fed stream and its end of
# file, and lets go when it is freed. Pristine lines lifted from mpv 0.41.0.
DEMUX_EDITS = [
    ('demux_copy estimated duration',
     '    dst->duration = src->duration;\n',
     '    dst->duration = src->duration;\n'
     '    /* ' + MARKER + ' */\n'
     '    dst->mak_duration_estimated = src->mak_duration_estimated;\n'
     '    dst->mak_duration_unknown = src->mak_duration_unknown;\n'),
    # A stream that opens with no duration (a radio, a chunked transcode)
    # reads one later: demux.c raises it to the highest timestamp seen.
    # That is how far the cache got, no length to lay an axis on.
    ('demux_open unknown duration',
     '        demux_copy(in->d_user, in->d_thread);\n'
     '        in->duration = in->d_thread->duration;\n',
     '        /* ' + MARKER + ' */\n'
     '        in->d_thread->mak_duration_unknown = !(in->d_thread->duration > 0);\n'
     '        demux_copy(in->d_user, in->d_thread);\n'
     '        in->duration = in->d_thread->duration;\n'),
    ('includes',
     '#include "packet_pool.h"',
     '#include "packet_pool.h"\n'
     '/* ' + MARKER + ' */\n'
     '#include "mak_demux_feed.h"'),
    ('demux_internal field',
     '    struct mp_recorder *dumper;\n'
     '    int dumper_status;\n',
     '    struct mp_recorder *dumper;\n'
     '    int dumper_status;\n'
     '\n'
     '    /* ' + MARKER + ' ─── the bulk analysis packet feed, if attached,\n'
     '     * and the guard its consumer reaches the cache through. */\n'
     '    struct mak_demux_feed *mak_feed;\n'
     '    struct mak_feed_guard *mak_guard;\n'),
    ('add_packet_locked push',
     '    record_packet(in, dp);\n',
     '    record_packet(in, dp);\n'
     '\n'
     '    /* ' + MARKER + ' ─── queue a reference for the analysis. */\n'
     '    if (in->mak_feed && dp->stream == mak_demux_feed_stream(in->mak_feed) &&\n'
     '        !mak_demux_feed_push(in->mak_feed, dp, queue,\n'
     '                             queue->is_bof && !queue->head))\n'
     '    {\n'
     '        mak_demux_feed_owner_release(in->mak_feed);\n'
     '        in->mak_feed = NULL;\n'
     '    }\n'),
    ('read_packet cache full',
     '    if (total_fw_bytes >= in->max_bytes) {\n',
     '    if (total_fw_bytes >= in->max_bytes) {\n'
     '        /* ' + MARKER + ' ─── the cache of a file of unknown size is\n'
     '         * full before its end: the file may be far larger than the\n'
     '         * cache, and the rest would come at the playback pace. The\n'
     '         * re-open takes over, as for a file known to be that large. */\n'
     '        if (in->mak_feed && !in->eof && in->stream_size <= 0)\n'
     '            mak_demux_feed_cut(in->mak_feed);\n'),
    ('read_packet read-ahead reached',
     '    if (!read_more && !prefetch_more && !refresh_more) {\n'
     '        in->hyst_active = in->hyst_secs > 0 || in->hyst_bytes > 0;\n',
     '    if (!read_more && !prefetch_more && !refresh_more) {\n'
     '        /* ' + MARKER + ' ─── the read-ahead (cache-secs) is reached\n'
     '         * before the end of the file: from now on the demuxer reads at\n'
     '         * the playback pace, a few seconds ahead of it, and the analysis\n'
     '         * would trail playback. The re-open takes over. */\n'
     '        if (in->mak_feed && !in->eof)\n'
     '            mak_demux_feed_cut(in->mak_feed);\n'
     '        in->hyst_active = in->hyst_secs > 0 || in->hyst_bytes > 0;\n'),
    ('read_packet lost segment',
     '    mp_mutex_lock(&in->lock);\n'
     '    update_cache(in);\n'
     '\n'
     '    if (pkt) {\n',
     '    mp_mutex_lock(&in->lock);\n'
     '    update_cache(in);\n'
     '\n'
     '#ifdef MAK_DEMUX_READ_ERROR\n'
     '    /* ' + MARKER + ' ─── a segment that did not come is a hole, however\n'
     '     * short, and wherever the axis of the analysis ends. */\n'
     '    if (in->mak_feed && demux->mak_skipped_segments > 0)\n'
     '        mak_demux_feed_cut(in->mak_feed);\n'
     '#endif\n'
     '    if (pkt) {\n'),
    ('mark_stream_eof',
     'static void mark_stream_eof(struct demux_stream *ds)\n'
     '{\n'
     '    if (!ds->eof) {\n'
     '        ds->eof = true;\n',
     '/* ' + MARKER + ' ─── no packet follows for the analysis. With\n'
     ' * patch_read_error.py, read_packet() sets the read error before, and the\n'
     ' * feed takes it with the end. */\n'
     'static void mak_feed_end(struct demux_internal *in)\n'
     '{\n'
     '    if (!in->mak_feed)\n'
     '        return;\n'
     '#ifdef MAK_DEMUX_READ_ERROR\n'
     '    mak_demux_feed_replay_state(in->mak_feed)->read_error =\n'
     '        in->mak_read_error;\n'
     '#endif\n'
     '    mak_demux_feed_mark(in->mak_feed, MAK_FEED_EOF);\n'
     '}\n'
     '\n'
     'static void mark_stream_eof(struct demux_stream *ds)\n'
     '{\n'
     '    if (!ds->eof) {\n'
     '        ds->eof = true;\n'
     '        /* ' + MARKER + ' ─── a cancelled read also ends here: not an\n'
     '         * end of file for the analysis. */\n'
     '        if (ds->in->mak_feed && !demux_cancel_test(ds->in->d_thread) &&\n'
     '            ds->index == mak_demux_feed_stream(ds->in->mak_feed))\n'
     '            mak_feed_end(ds->in);\n'),
    ('execute_seek',
     'static void execute_seek(struct demux_internal *in)\n'
     '{\n'
     '    int flags = in->seek_flags;\n'
     '    double pts = in->seek_pts;\n',
     'static void execute_seek(struct demux_internal *in)\n'
     '{\n'
     '    int flags = in->seek_flags;\n'
     '    double pts = in->seek_pts;\n'
     '    /* ' + MARKER + ' ─── every low-level seek, whatever asked for it\n'
     '     * (the user, a cache range resumed or joined, a track refresh),\n'
     '     * breaks the continuity the analysis feed relies on. */\n'
     '    if (in->mak_feed)\n'
     '        mak_demux_feed_seek(in->mak_feed);\n'),
    ('switch_current_range',
     'static void switch_current_range(struct demux_internal *in,\n'
     '                                 struct demux_cached_range *range)\n'
     '{\n',
     'static void switch_current_range(struct demux_internal *in,\n'
     '                                 struct demux_cached_range *range)\n'
     '{\n'
     '    /* ' + MARKER + ' ─── the range the feed follows is left, and may\n'
     '     * be freed below: cut before a replay could reach its queue. */\n'
     '    if (in->mak_feed)\n'
     '        mak_demux_feed_seek(in->mak_feed);\n'),
    ('select_track',
     '    ds->selected = selected;\n'
     '    update_stream_selection_state(in, ds);\n',
     '    ds->selected = selected;\n'
     '    /* ' + MARKER + ' ─── a deselected fed stream gets no more\n'
     '     * packets and loses its cache: the pass cannot go on. */\n'
     '    if (!selected && in->mak_feed &&\n'
     '        stream->index == mak_demux_feed_stream(in->mak_feed))\n'
     '        mak_demux_feed_cut(in->mak_feed);\n'
     '    update_stream_selection_state(in, ds);\n'),
    ('demux_shutdown',
     'static void demux_shutdown(struct demux_internal *in)\n'
     '{\n'
     '    struct demuxer *demuxer = in->d_user;\n',
     'static void demux_shutdown(struct demux_internal *in)\n'
     '{\n'
     '    struct demuxer *demuxer = in->d_user;\n'
     '\n'
     '    /* ' + MARKER + ' ─── the flush below frees the cache ranges and\n'
     '     * their queues, without the lock, and on the demux thread when the\n'
     '     * demuxer is freed asynchronously (stop, playlist advance), long\n'
     '     * before demux_dealloc(). Let go of the feed first: killing the\n'
     '     * guard waits for a replay batch in progress, and the next one\n'
     '     * finds the demuxer gone. Not under the lock: the guard comes\n'
     '     * first in the lock order. */\n'
     '    if (in->mak_guard)\n'
     '        mak_feed_guard_kill(in->mak_guard);\n'
     '    in->mak_guard = NULL;\n'
     '    if (in->mak_feed)\n'
     '        mak_demux_feed_owner_release(in->mak_feed);\n'
     '    in->mak_feed = NULL;\n'),
    ('demux_dealloc',
     'static void demux_dealloc(struct demux_internal *in)\n'
     '{\n',
     'static void demux_dealloc(struct demux_internal *in)\n'
     '{\n'
     '    /* ' + MARKER + ' ─── the demux thread is stopped: no more pushes.\n'
     '     * demux_shutdown() already let go of the feed; this covers a\n'
     '     * demuxer freed without it. */\n'
     '    if (in->mak_guard)\n'
     '        mak_feed_guard_kill(in->mak_guard);\n'
     '    in->mak_guard = NULL;\n'
     '    if (in->mak_feed)\n'
     '        mak_demux_feed_owner_release(in->mak_feed);\n'
     '    in->mak_feed = NULL;\n'),
]


# ─── meson.build ──────────────────────────────────────────────────────

# Anchor on the same `audio/out/ao.c` line patch_pcm_tap uses, but
# extend further down — adding a NEW file in the audio/ subtree.
# Because patch_pcm_tap appends `audio/out/mak_pcm_tap.c` after
# `audio/out/ao.c`, we anchor on patch_pcm_tap's marker if present,
# falling back to the pristine line. This way the two patches compose
# in any order.
MESON_AFTER_PCM_TAP = (
    "    'audio/out/ao.c',\n"
    "    # MAK_PCM_TAP_PATCH_V2\n"
    "    'audio/out/mak_pcm_tap.c',"
)

MESON_AFTER_PCM_TAP_PATCHED = (
    "    'audio/out/ao.c',\n"
    "    # MAK_PCM_TAP_PATCH_V2\n"
    "    'audio/out/mak_pcm_tap.c',\n"
    "    # " + MARKER + "\n"
    "    'audio/mak_waveform.c',\n"
    "    'audio/mak_analysis.c',\n"
    "    'audio/mak_waveform_grow.c',\n"
    "    'audio/mak_waveform_fed.c',\n"
    "    'audio/mak_waveform_read.c',\n"
    "    'audio/mak_scan.c',\n"
    "    'audio/mak_scan_coord.c',\n"
    "    'audio/mak_scan_fd.c',\n"
    "    'audio/mak_scan_source.c',\n"
    "    'audio/mak_scan_worker.c',\n"
    "    'audio/mak_feed.c',\n"
    "    'demux/mak_demux_feed.c',"
)

MESON_PRISTINE = "    'audio/out/ao.c',"

MESON_PATCHED = (
    "    'audio/out/ao.c',\n"
    "    # " + MARKER + "\n"
    "    'audio/mak_waveform.c',\n"
    "    'audio/mak_analysis.c',\n"
    "    'audio/mak_waveform_grow.c',\n"
    "    'audio/mak_waveform_fed.c',\n"
    "    'audio/mak_waveform_read.c',\n"
    "    'audio/mak_scan.c',\n"
    "    'audio/mak_scan_coord.c',\n"
    "    'audio/mak_scan_fd.c',\n"
    "    'audio/mak_scan_source.c',\n"
    "    'audio/mak_scan_worker.c',\n"
    "    'audio/mak_feed.c',\n"
    "    'demux/mak_demux_feed.c',"
)



# The generated sources and where they go in the tree.
NEW_FILES = [
    ('audio', 'mak_wave_fold.h'),
    ('audio', 'mak_waveform.h'),
    ('audio', 'mak_analysis.h'),
    ('audio', 'mak_analysis.c'),
    ('audio', 'mak_waveform_internal.h'),
    ('audio', 'mak_waveform.c'),
    ('audio', 'mak_waveform_grow.c'),
    ('audio', 'mak_waveform_fed.c'),
    ('audio', 'mak_waveform_read.c'),
    ('audio', 'mak_scan.h'),
    ('audio', 'mak_scan_internal.h'),
    ('audio', 'mak_scan.c'),
    ('audio', 'mak_scan_coord.c'),
    ('audio', 'mak_scan_fd.c'),
    ('audio', 'mak_scan_source.c'),
    ('audio', 'mak_scan_worker.c'),
    ('audio', 'mak_feed.h'),
    ('audio', 'mak_feed.c'),
    ('demux', 'mak_demux_feed.h'),
    ('demux', 'mak_demux_feed.c'),
]


def apply(p):
    # The real C sources ship next to this script (see "Layout" above). A
    # second run refreshes them: patch_loudness_scan.py edits two of them
    # after this patch, and redoes its edits on the fresh copies.
    for d, name in NEW_FILES:
        p.new_file(f'{d}/{name}', p.asset(f'bulk_analysis/{name}'))
    p.edits('demux/demux.h', DEMUX_H_EDITS)
    p.edits('demux/demux_lavf.c', DEMUX_LAVF_EDITS)
    if p.edits('demux/demux.c', DEMUX_EDITS):
        p.write('demux/demux.c', p.text('demux/demux.c').rstrip('\n') + '\n'
                + p.asset('bulk_analysis/demux_feed_insert.c'))
    p.edits('player/loadfile.c', [
        ('loadfile.c includes', LOADFILE_INCLUDE_PRISTINE, LOADFILE_INCLUDE_PATCHED),
        ('FILE_LOADED notify', LOADFILE_NOTIFY_PRISTINE, LOADFILE_NOTIFY_PATCHED),
        ('file close', LOADFILE_CLOSE_PRISTINE, LOADFILE_CLOSE_PATCHED),
    ])
    seam.headers(p, COMMAND_INCLUDE)
    seam.table(p, COMMAND_TABLE)
    seam.getters(p, p.asset('bulk_analysis/waveform_command_insert.c'))
    p.edits('player/command.c', [
        ('duration-estimated event', COMMAND_EVENT_PRISTINE, COMMAND_EVENT_PATCHED),
    ])
    p.edits('options/options.h', [
        ('MPOpts field', OPTIONS_H_PRISTINE, OPTIONS_H_PATCHED),
    ])
    p.edits('options/options.c', [
        ('option table entry', OPTIONS_C_PRISTINE, OPTIONS_C_PATCHED),
    ])
    p.edits('player/main.c', [
        ('main.c includes', MAIN_INCLUDE_PRISTINE, MAIN_INCLUDE_PATCHED),
        ('main.c mp_destroy', MAIN_DESTROY_PRISTINE, MAIN_DESTROY_PATCHED),
        ('main.c mp_create', MAIN_CREATE_PRISTINE, MAIN_CREATE_PATCHED),
    ])
    if p.marked('meson.build'):
        print('Already patched: meson.build')
    else:
        # Composes with patch_pcm_tap when it has already run.
        p.optional('meson.build', [
            (MESON_AFTER_PCM_TAP, MESON_AFTER_PCM_TAP_PATCHED),
            (MESON_PRISTINE, MESON_PATCHED),
        ], 'audio/out/ao.c entry')


anchor.main(apply, 'patch_bulk_analysis', marker=MARKER, usage='<mpv_src_dir>')
