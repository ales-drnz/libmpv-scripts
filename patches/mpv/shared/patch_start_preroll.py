#!/usr/bin/env python3
# Copyright © 2026 & onwards, Alessandro Di Ronza <ales.drnz@gmail.com>.
# All rights reserved.
# Use of this source code is governed by BSD 3-Clause license that can be found in the LICENSE file.

"""Start on the right samples, at `start` and after a seek.

The demuxer seeks to the packet that holds that time. A lossy
decoder needs the packets before it: an MP3 frame overlaps the one before and
may keep its data in earlier frames, and AAC in ADTS and Opus overlap too. The
first samples heard were wrong: some 60 ms of an MP3 at 128 kbit/s, 0.4 s at
8 kbit/s.

The seek to `start` now asks the demuxer for a point 0.5 s earlier, as a frame
step does, and so does an exact seek in an MP3 that plays. It never asks for a
point before the start of the file. The audio up to the target is decoded and
thrown away, as it already was from the packet to the target, before the
filters up to the frame that holds the target (patch_gapless_range.py).

Only an MP3 during the playback: the other lossy codecs are wrong for a frame,
and for a lossless one the earlier point costs a network more bytes for the
same sound. Such a seek does not leave the cache for this: when the point
0.5 s earlier is not cached and the target is, it goes to the target alone,
as upstream. A stream that cannot seek goes on seeking in what is cached.

An M4A lost its first 1024 samples. The packet before time 0 has the samples
the AAC encoder added and is decoded for the next one alone, but mpv did not
count it, and left out as many samples again of the frame after it.

Test: verify/tests/native/start_preroll_test.c.

Usage: patch_start_preroll.py <mpv source dir>
"""
from __future__ import annotations

import sys
from pathlib import Path

sys.dont_write_bytecode = True
sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "_lib"))
import anchor  # noqa: E402

MARKER = "MAK_START_PREROLL_PATCH_V3"


def apply(p):
    p.edits("player/playloop.c", [
        (
            "        if (hr_seek_very_exact)\n"
            "            hr_seek_offset = MPMAX(hr_seek_offset, 0.5); // arbitrary\n",
            f"        // {MARKER}: a lossy decoder needs the packets before the\n"
            "        // first one heard.\n"
            "        struct track *mak_t = mpctx->current_track[0][STREAM_AUDIO];\n"
            "        const char *mak_codec = mak_t && mak_t->stream ? mak_t->stream->codec->codec : NULL;\n"
            "        mak_preroll = play_dir > 0 && (!mpctx->in_playloop ||\n"
            "                                       (mak_codec && !strcmp(mak_codec, \"mp3\")));\n"
            "        if (hr_seek_very_exact || mak_preroll)\n"
            "            hr_seek_offset = MPMAX(hr_seek_offset, 0.5); // arbitrary\n",
        ),
        (
            "        demux_pts -= hr_seek_offset * play_dir;\n",
            "        demux_pts -= hr_seek_offset * play_dir;\n"
            f"        if (mak_preroll) // {MARKER}\n"
            "            demux_pts = MPMAX(demux_pts, MPMIN(seek_pts, get_start_time(mpctx, 1)));\n",
        ),
        (
            "    if (hr_seek) {\n"
            "        double hr_seek_offset = opts->hr_seek_demuxer_offset;\n",
            f"    bool mak_preroll = false; // {MARKER}\n"
            "    if (hr_seek) {\n"
            "        double hr_seek_offset = opts->hr_seek_demuxer_offset;\n",
        ),
        (
            "    if (!demux_seek(mpctx->demuxer, demux_pts, demux_flags)) {\n",
            f"    // {MARKER}: the target is cached and the point before it is\n"
            "    // not: no new read for it.\n"
            "    bool mak_cached = false;\n"
            "    if (mak_preroll && mpctx->in_playloop) {\n"
            "        int cached = demux_flags | SEEK_CACHED;\n"
            "        mak_cached = demux_seek(mpctx->demuxer, demux_pts, cached);\n"
            "        if (!mak_cached && demux_seek(mpctx->demuxer, seek_pts, cached)) {\n"
            "            demux_pts = seek_pts;\n"
            "            mak_cached = true;\n"
            "        }\n"
            "    }\n"
            "\n"
            "    if (!mak_cached && !demux_seek(mpctx->demuxer, demux_pts, demux_flags)) {\n",
        ),
    ])
    p.edits("audio/decode/ad_lavc.c", [
        (
            "    if (priv->avframe->flags & AV_FRAME_FLAG_DISCARD)\n"
            "        av_frame_unref(priv->avframe);\n",
            "    if (priv->avframe->flags & AV_FRAME_FLAG_DISCARD) {\n"
            f"        // {MARKER}: it is a part of what the encoder added.\n"
            "        AVFrameSideData *mak_sd =\n"
            "            av_frame_get_side_data(priv->avframe, AV_FRAME_DATA_SKIP_SAMPLES);\n"
            "        if (mak_sd && mak_sd->size >= 10)\n"
            "            priv->skip_samples += AV_RL32(mak_sd->data);\n"
            "        priv->skip_samples -= MPMIN(priv->skip_samples,\n"
            "                                    priv->avframe->nb_samples);\n"
            "        priv->preroll_done = true;\n"
            "        av_frame_unref(priv->avframe);\n"
            "    }\n",
        ),
    ])


anchor.main(apply, "patch_start_preroll", marker=MARKER)
