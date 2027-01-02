# Copyright © 2026 & onwards, Alessandro Di Ronza <ales.drnz@gmail.com>.
# All rights reserved.
# Use of this source code is governed by BSD 3-Clause license that can be found in the LICENSE file.

"""Keep the time of the track through an effect that changes how long it lasts.

Problem
=======

asetrate and atempo make the audio last more or less. The times libavfilter
gives after them are the ones of what comes out, and mpv takes them as the
ones of the track, at a speed of 1:

  - with asetrate at half the rate, second 12 of the track reads 24: a seek
    lands at twice its target or ends the file, an A-B loop stays at A, and
    `start` with `end` plays nothing;
  - with atempo a seek is right, and the position then goes on at 1 second a
    second whatever the tempo, so an A-B loop ends early or late. In a chain
    kept through a gapless change the next file goes on from the time of the
    one before.

mpv's own filters that change the speed (scaletempo2) say it on the frame
(mp_aframe_mul_speed) and give the time of the track.

Fix
===

f_lavfi does the same for a graph of one audio input and one audio output. It
counts what goes in and what comes out, in seconds of input: what comes out at
a count has the time that went in at it. The speed is the one of the filters
(asetrate's rates, atempo's tempo, read at every frame, as af-command changes
it) times the one of the frame that went in.

A graph after such a filter takes frames of another speed, which f_lavfi
refused to follow ("speed changing filters before libavfilter are not
supported"): it gives time and speed on in the same way. Its filters get times
that go on with the samples, as in a single graph. The ones of the track would
be a hole or an overlap at every frame: aresample with async would fill it or
leave audio out, and afade would step.

The speed travels on the AVFrame, where it was written once and never again: a
chain that goes back to a speed of 1 (asetrate to twice the rate, then atempo
at 0.5) left the one before on it, and the position ran ahead and fell back. It
is written at every change.

Any other graph keeps the times libavfilter gives, as before. So does one that
has atrim, aselect, asetpts or aloop besides: what they leave out, or write,
cannot be counted.

Files patched
=============

    audio/aframe.c      mp_aframe_to_avframe
    filters/f_lavfi.c   struct lavfi, free_graph, feed_input_pads,
                        read_output_pads; effect_time/lavfi_insert.c

Test: verify/tests/native/effect_time_test.c (DISABLED_PATCHES=effect_time
turns it red).

Usage: patch_effect_time.py <mpv source dir>
"""
from __future__ import annotations

import sys
from pathlib import Path

sys.dont_write_bytecode = True
sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "_lib"))
import anchor  # noqa: E402

MARKER = "MAK_EFFECT_TIME_PATCH_V1"

STATE = "    double delay;       // seconds of audio apparently buffered by filter\n"
STATE_NEW = STATE + f"""
    // {MARKER}: the audio that went in and came out, in seconds of input,
    // and from which count on it has which time and speed.
    struct mak_time {{
        double at, pts, speed;
    }} *mak_times;
    int mak_num_times;
    double mak_in, mak_out;
    bool mak_timed; // audio of another speed went in,
    double mak_first; // and the time its filters count from
"""

RESET = "    c->in_samples = 0;\n    c->delay = 0;\n"
RESET_NEW = RESET + f"""    c->mak_num_times = 0; // {MARKER}
    c->mak_in = c->mak_out = 0;
    c->mak_timed = false;
"""

FEED = "static bool feed_input_pads(struct lavfi *c)\n{\n"

WARN = "        if (pad->pending.type == MP_FRAME_AUDIO && !c->warned_nospeed) {\n"
WARN_NEW = f"""        // {MARKER}: one input and one output follow the speed.
        if (pad->pending.type == MP_FRAME_AUDIO && !c->warned_nospeed &&
            !mak_one_audio(c)) {{
"""

TAKEN = "        mp_frame_unref(&pad->pending);\n\n        if (!frame && !eof) {\n"
TAKEN_NEW = f"""        if (frame && pad->pending.type == MP_FRAME_AUDIO)
            mak_time_in(c, pad->pending.data, frame, pad->timebase); // {MARKER}

""" + TAKEN

GIVEN = "            if (frame.type == MP_FRAME_VIDEO) {\n                struct mp_image *vframe = frame.data;\n"
GIVEN_NEW = f"""            if (frame.type == MP_FRAME_AUDIO)
                mak_time_out(c, frame.data); // {MARKER}
""" + GIVEN


OPAQUE = """    if (!frame->av_frame->opaque_ref && frame->speed != 1.0) {
        frame->av_frame->opaque_ref =
"""
OPAQUE_NEW = f"""    // {MARKER}: the speed it came with may not be its own any more.
    if (frame->av_frame->opaque_ref &&
        ((struct avframe_opaque *)frame->av_frame->opaque_ref->data)->speed != frame->speed)
        av_buffer_unref(&frame->av_frame->opaque_ref);
""" + OPAQUE


def apply(p):
    p.edits("audio/aframe.c", [(OPAQUE, OPAQUE_NEW)])
    p.edits("filters/f_lavfi.c", [
        (STATE, STATE_NEW),
        (RESET, RESET_NEW),
        (FEED, p.asset("effect_time/lavfi_insert.c") + FEED),
        (WARN, WARN_NEW),
        (TAKEN, TAKEN_NEW),
        (GIVEN, GIVEN_NEW),
    ])


anchor.main(apply, "patch_effect_time", marker=MARKER)
