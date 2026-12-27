# Copyright © 2026 & onwards, Alessandro Di Ronza <ales.drnz@gmail.com>.
# All rights reserved.
# Use of this source code is governed by BSD 3-Clause license that can be found in the LICENSE file.

"""Keep the audio filters across a gapless change also with `end` and `start`.

Problem
=======

patch_gapless_chain.py keeps the filters from one file to the next: it holds
the decoder's EOF out of them. mpv cuts `end` and `start` after the filters
(ao_process, player/audio.c), so with entries cut from one recording (a CUE
sheet, chapters played as tracks):

  - at `end` no EOF comes into the chain, which is freed with its state and
    with the samples it holds back;
  - the audio between the point of the seek and `start` goes into the
    filters;
  - the samples the filters still hold of the entry before come out with its
    times. Past the `end` of the new entry they end it at once: with a
    filter that holds much (superequalizer) an entry was skipped.

Fix
===

Only at a gapless change with user filters (mak_hold_eof, or a chain kept
from the file before); any other playback is cut where upstream cuts it.

  - `end` cuts the input of the chain, and holds it there as an EOF, unless
    the filters hold a second or more: the player goes on to the next entry
    when the input is over, and it would seconds before the end is heard.
    Such a chain is not kept if audio past `end` went in: with the file's
    last seconds in it, the next entry started with them.
  - `start` cuts the input of a kept chain. The chain reads nothing until the
    player knows the point (mak_wait_start).
  - One timeline: the times of the new entry are shifted at the input to go on
    from the last sample of the entry before, and shifted back at the output.
    What the filters hold of the entry before so comes out just before the
    `start` of the new one, whatever the filter does with the samples. The
    shift is a whole number of samples, so the cut at an `end` after the
    filters rounds as without it. The taps read the times of the file.
  - ao_process does not cut those samples at `start`.
  - An entry with no `start` nor `end` keeps its own times, as before: a fade
    out (afade) placed on the time of the file must come at every file.
  - A chain with a filter that reads or changes the times (afade, asetrate,
    atempo, `enable`...: mak_reads_time) is never shifted nor cut at `end`
    before the filters: it is freed there, as without this patch.
  - A filter put in while such an entry plays hears that entry's own times
    (mak_own), until the next entry that is not shifted.
  - A new chain does not hear the half second decoded before `start`
    (patch_start_preroll.py), which an echo repeats and a loudness meter
    counts. It hears whole the frame that holds `start`, as without these
    patches: cut there, a limiter that starts gives 5 ms of silence.

Every cut of mpv (mp_aframe_clip_timestamps) now goes to the nearest sample:
rounded down, a time a hair below a whole sample, as those out of a lavfi
filter are, cost the last sample before an `end`.

A seek resets the chain, and with it the shift. A seek before the first frame
of the new entry leaves a kept chain alone, but the decoder forgets what the
chain asked it: the chain must ask again, or the entry never starts.

Needs gapless_chain.

Files patched
=============

    audio/aframe.c            mp_aframe_clip_timestamps: the rounding
    filters/filter.c          mp_filter_reset: the pins of a kept chain
    filters/filter.h          MP_FILTER_COMMAND_MAK_TIMED
    filters/f_lavfi.c         mak_reads_time
    filters/f_output_chain.h  struct mp_output_chain: the range and the shift
    filters/f_output_chain.c  mak_range_in, mak_file_time; the input, the
                              output, the reset, the taps
    player/audio.c            mak_update_hold, the start, ao_process
    player/playloop.c         the start of a new chain

Test: verify/tests/native/gapless_range_test.c (DISABLED_PATCHES=
gapless_range turns it red).

Usage: patch_gapless_range.py <mpv source dir>
"""
from __future__ import annotations

import sys
from pathlib import Path

sys.dont_write_bytecode = True
sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "_lib"))
import anchor  # noqa: E402

MARKER = "MAK_GAPLESS_RANGE_PATCH_V1"

TIMED = f"""\
// {MARKER}: whether a filter of the graph reads the time of the audio, or
// changes it.
static bool mak_reads_time(struct lavfi *c)
{{
    static const char *const names[] = {{
        "acue", "adrc", "aeval", "afade", "afftfilt", "arealtime", "aselect",
        "asendcmd", "asetpts", "asetrate", "ashowinfo", "atempo", "atrim",
        "silenceremove", NULL
    }};
    for (int n = 0; c->graph && n < c->graph->nb_filters; n++) {{
        AVFilterContext *flt = c->graph->filters[n];
        for (int i = 0; names[i]; i++) {{
            if (!strcmp(flt->filter->name, names[i]))
                return true;
        }}
        uint8_t *enable = NULL;
        bool timed = av_opt_get(flt, "enable", 0, &enable) >= 0 &&
                     enable && enable[0];
        av_free(enable);
        int64_t eval = 0; // 1: at every frame
        timed |= !strcmp(flt->filter->name, "volume") &&
                 av_opt_get_int(flt->priv, "eval", 0, &eval) >= 0 && eval == 1;
        if (timed)
            return true;
    }}
    return false;
}}

"""

HELPERS = f"""\
// {MARKER}: the filters hear the times of the file, as they are.
static void mak_own_times(struct chain *p)
{{
    for (int n = 0; n < p->num_user_filters; n++)
        p->user_filters[n]->mak_own = 0;
}}

// {MARKER}: whether a user filter reads the time, or changes it.
static bool mak_chain_timed(struct chain *p)
{{
    for (int n = 0; n < p->num_user_filters; n++) {{
        struct mp_filter_command cmd = {{.type = MP_FILTER_COMMAND_MAK_TIMED}};
        if (mp_filter_command(p->user_filters[n]->f, &cmd))
            return true;
    }}
    return false;
}}

// {MARKER}: moves the time of an audio frame by secs.
static void mak_move_time(struct mp_frame frame, double secs)
{{
    if (frame.type != MP_FRAME_AUDIO || !secs)
        return;
    double pts = mp_aframe_get_pts(frame.data);
    if (pts != MP_NOPTS_VALUE)
        mp_aframe_set_pts(frame.data, pts + secs);
}}

// {MARKER}: cuts a decoded frame to the range of its entry and moves it to
// the time of the chain. Returns whether some of it goes in.
static bool mak_range_in(struct chain *p, struct mp_aframe *af)
{{
    struct mp_output_chain *c = &p->public;
    double pts = mp_aframe_get_pts(af), end = mp_aframe_end_pts(af);
    if (end == MP_NOPTS_VALUE) {{
        c->mak_join = false;
        c->mak_in_end = MP_NOPTS_VALUE;
        return true;
    }}
    // The entry is over for the player once its end is in the chain. Filters
    // that look further ahead (dynaudnorm, loudnorm) are cut at the output, as
    // upstream: the next entry would start seconds before it is heard.
    double held = c->mak_in_end == MP_NOPTS_VALUE ||
                  c->mak_out_end == MP_NOPTS_VALUE ? 0 :
                  c->mak_in_end - c->mak_out_end;
    if (c->mak_cut_start && !c->mak_join && c->mak_clip_start != MP_NOPTS_VALUE &&
        end - c->mak_clip_start < 0.5 / mp_aframe_get_effective_rate(af))
        return false;
    c->mak_cut_start = false;
    bool over = c->mak_clip_end != MP_NOPTS_VALUE && end >= c->mak_clip_end;
    bool timed = (over || c->mak_join) && mak_chain_timed(p);
    bool cut = over && c->mak_hold_eof && p->num_user_filters > 0 &&
               held < 1.0 && !c->mak_past_end && !timed;
    mp_aframe_clip_timestamps(af, c->mak_join ? c->mak_clip_start : MP_NOPTS_VALUE,
                              cut ? c->mak_clip_end : MP_NOPTS_VALUE);
    c->mak_past_end |= over && !cut;
    if (cut) {{
        MP_VERBOSE(p, "end reached, holding the input for a gapless change\\n");
        c->mak_eof_held = true;
    }}
    if (!mp_aframe_get_size(af))
        return false;
    if (c->mak_join) {{
        c->mak_join = false;
        c->mak_shift = 0;
        pts = mp_aframe_get_pts(af);
        double rate = mp_aframe_get_effective_rate(af);
        bool whole = c->mak_from_start && c->mak_clip_end == MP_NOPTS_VALUE;
        if (!whole && !timed && c->mak_in_end != MP_NOPTS_VALUE && rate > 0) {{
            c->mak_shift = rint((c->mak_in_end - pts) * rate) / rate;
            c->mak_joined = true;
        }} else {{
            mak_own_times(p);
        }}
    }}
    mak_move_time((struct mp_frame){{MP_FRAME_AUDIO, af}}, c->mak_shift);
    if (c->mak_out_end == MP_NOPTS_VALUE)
        c->mak_out_end = mp_aframe_get_pts(af);
    c->mak_in_end = mp_aframe_end_pts(af);
    return true;
}}

"""

HOLD = f"""\
// {MARKER}: whether a gapless change comes at the end of this file, and
// where it ends.
static void mak_update_hold(struct MPContext *mpctx)
{{
    struct MPOpts *opts = mpctx->opts;
    struct ao_chain *ao_c = mpctx->ao_chain;
"""
HOLD_BODY = """\
    // MAK_GAPLESS_CHAIN_PATCH_V1: hold the decoder's EOF out of the filters when
    // the next file follows gapless on the same output.
    ao_c->filter->mak_hold_eof =
        opts->gapless_audio && mpctx->ao && ao_c->track &&
        !mpctx->vo_chain && !opts->loop_file &&
        opts->ab_loop[0] == MP_NOPTS_VALUE &&
        opts->ab_loop[1] == MP_NOPTS_VALUE &&
        mpctx->stop_play == KEEP_PLAYING &&
        mp_next_file(mpctx, +1, false, false);
"""
HOLD_END = """\
    ao_c->filter->mak_clip_end =
        mpctx->play_dir > 0 ? get_play_end_pts(mpctx) : MP_NOPTS_VALUE;
}

"""


def apply(p):
    p.edits("audio/aframe.c", [(
        "                int new = (end - f->pts) * rate;\n",
        f"                int new = lrint((end - f->pts) * rate); // {MARKER}\n",
    ), (
        "                int skip = (start - f->pts) * rate;\n",
        f"                int skip = lrint((start - f->pts) * rate); // {MARKER}\n",
    )])
    p.edits("filters/filter.c", [(
        "    if (!filter || filter->mak_keep_state) /* MAK_GAPLESS_CHAIN_PATCH_V1 */\n"
        "        return;\n",
        "    if (!filter)\n"
        "        return;\n"
        f"    // {MARKER}: a kept chain forgets what it asked the decoder,\n"
        "    // which this reset stops, or it would wait for it for good.\n"
        "    if (filter->mak_keep_state) { /* MAK_GAPLESS_CHAIN_PATCH_V1 */\n"
        "        for (int n = 0; n < filter->num_pins; n++) {\n"
        "            reset_pin(filter->ppins[n]);\n"
        "            reset_pin(filter->ppins[n]->other);\n"
        "        }\n"
        "        return;\n"
        "    }\n",
    )])

    p.edits("filters/filter.h", [(
        "    MP_FILTER_COMMAND_IS_ACTIVE,\n",
        f"    MP_FILTER_COMMAND_MAK_TIMED, // {MARKER}: whether it reads the time\n"
        "    MP_FILTER_COMMAND_IS_ACTIVE,\n",
    )])

    p.edits("filters/f_lavfi.c", [(
        "static bool lavfi_command(struct mp_filter *f, struct mp_filter_command *cmd)\n"
        "{\n"
        "    struct lavfi *c = f->priv;\n"
        "\n",
        TIMED +
        "static bool lavfi_command(struct mp_filter *f, struct mp_filter_command *cmd)\n"
        "{\n"
        "    struct lavfi *c = f->priv;\n"
        "\n"
        f"    if (cmd->type == MP_FILTER_COMMAND_MAK_TIMED) // {MARKER}\n"
        "        return mak_reads_time(c);\n"
        "\n",
    )])

    p.edits("filters/f_output_chain.h", [(
        "    bool mak_hold_eof;\n"
        "    bool mak_eof_held;\n",
        "    bool mak_hold_eof;\n"
        "    bool mak_eof_held;\n"
        "\n"
        f"    // {MARKER}: the range of the entry, cut at the input of the\n"
        "    // chain: the end while mak_hold_eof is set, the start on the first\n"
        "    // frame of a kept chain (mak_join), which reads nothing while\n"
        "    // mak_wait_start. Set by the player.\n"
        "    double mak_clip_start, mak_clip_end;\n"
        "    bool mak_join, mak_wait_start;\n"
        "    // A new chain hears no frame before the start; the entry plays\n"
        "    // from the start of its file.\n"
        "    bool mak_cut_start, mak_from_start;\n"
        "    // What the times in the chain are ahead of the file's, and the ends\n"
        "    // of the last frames that went in and out. mak_joined: the chain went on from\n"
        "    // the file before, so what it gives before the start is that file's\n"
        "    // end.\n"
        "    double mak_shift, mak_in_end, mak_out_end;\n"
        "    bool mak_joined;\n"
        "    // Audio past the end went in: the chain is not kept, or the next\n"
        "    // entry would start with it.\n"
        "    bool mak_past_end;\n",
    )])

    chain = "filters/f_output_chain.c"
    edits = [
        ("#include \"audio/aframe.h\"\n",
         "#include <math.h>\n\n#include \"audio/aframe.h\"\n"),
        (
            "    bool last_is_active;\n",
            "    bool last_is_active;\n"
            f"    double mak_own; // {MARKER}: what its times are behind the chain's\n",
        ),
        (
            "static void user_wrapper_process(struct mp_filter *f)\n{\n",
            "static void mak_move_time(struct mp_frame frame, double secs);\n"
            "\n"
            "static void user_wrapper_process(struct mp_filter *f)\n{\n",
        ),
        (
            "        mp_pin_in_write(u->f->pins[0], frame);\n",
            f"        mak_move_time(frame, -u->mak_own); // {MARKER}\n"
            "        mp_pin_in_write(u->f->pins[0], frame);\n",
        ),
        (
            "        struct mp_frame frame = mp_pin_out_read(u->f->pins[1]);\n",
            "        struct mp_frame frame = mp_pin_out_read(u->f->pins[1]);\n"
            f"        mak_move_time(frame, u->mak_own); // {MARKER}\n",
        ),
        (
            "                                         entry->attribs);\n",
            "                                         entry->attribs);\n"
            f"            u->mak_own = c->mak_shift; // {MARKER}\n",
        ),
        (
            "static void output_chain_process(struct mp_filter *f)\n{\n",
            HELPERS + "static void output_chain_process(struct mp_filter *f)\n{\n",
        ),
        (
            "    if (!p->public.mak_eof_held && ",
            "    if (!p->public.mak_eof_held && !p->public.mak_wait_start && ",
        ),
        (
            "        if (frame.type == MP_FRAME_AUDIO)\n"
            "            f->mak_keep_state = false;\n",
            f"        if (frame.type == MP_FRAME_AUDIO) {{ // {MARKER}\n"
            "            if (!mak_range_in(p, frame.data)) {\n"
            "                mp_frame_unref(&frame);\n"
            "                mp_filter_internal_mark_progress(f);\n"
            "                goto mak_output;\n"
            "            }\n"
            "            f->mak_keep_state = false;\n"
            "        }\n",
        ),
        (
            "        if (frame.type == MP_FRAME_EOF && p->public.mak_hold_eof &&\n",
            "        if (frame.type == MP_FRAME_EOF && p->public.mak_hold_eof &&\n"
            f"            !p->public.mak_past_end && // {MARKER}\n",
        ),
        (
            "            MP_VERBOSE(p, \"filter output EOF\\n\");\n"
            "\n"
            "        mp_pin_in_write(f->ppins[1], frame);\n",
            "            MP_VERBOSE(p, \"filter output EOF\\n\");\n"
            "\n"
            f"        if (frame.type == MP_FRAME_AUDIO) {{ // {MARKER}\n"
            "            p->public.mak_out_end = mp_aframe_end_pts(frame.data);\n"
            "            mak_move_time(frame, -p->public.mak_shift);\n"
            "        }\n"
            "        mp_pin_in_write(f->ppins[1], frame);\n",
        ),
        (
            "    p->public.mak_eof_held = false; /* MAK_GAPLESS_CHAIN_PATCH_V1 */\n",
            "    p->public.mak_eof_held = false; /* MAK_GAPLESS_CHAIN_PATCH_V1 */\n"
            f"    p->public.mak_joined = false; // {MARKER}\n"
            "    p->public.mak_past_end = false;\n"
            "    p->public.mak_shift = 0;\n"
            "    mak_own_times(p);\n"
            "    p->public.mak_in_end = MP_NOPTS_VALUE;\n"
            "    p->public.mak_out_end = MP_NOPTS_VALUE;\n",
        ),
    ]
    # The taps of filter_label_tap, when it is on, read the times of the file.
    if "MAK_TAP_PATCH" in p.text(chain):
        edits += [
            (
                "    struct mp_user_filter *u = f->priv;\n"
                "    struct chain *p = u->p;\n"
                "\n"
                "    mp_filter_set_error_handler(u->f, f);\n",
                "    struct mp_user_filter *u = f->priv;\n"
                "    struct chain *p = u->p;\n"
                f"    double mak_shift = p->public.mak_shift; // {MARKER}\n"
                "\n"
                "    mp_filter_set_error_handler(u->f, f);\n",
            ),
            (
                "        /* MAK_TAP_PATCH_V6 */\n"
                "        if (frame.type == MP_FRAME_AUDIO && u->label &&\n"
                "            mak_tap_label_active(f->global->mak_core, u->label))\n"
                "            mak_tap_write(f->global->mak_core, u->label, false, frame.data);\n",
                f"        mak_move_time(frame, -mak_shift); // {MARKER}\n"
                "        /* MAK_TAP_PATCH_V6 */\n"
                "        if (frame.type == MP_FRAME_AUDIO && u->label &&\n"
                "            mak_tap_label_active(f->global->mak_core, u->label))\n"
                "            mak_tap_write(f->global->mak_core, u->label, false, frame.data);\n",
            ),
            (
                "            mak_waveform_tap_in(f->global->mak_core, u->name, frame.data);\n",
                "            mak_waveform_tap_in(f->global->mak_core, u->name, frame.data);\n"
                f"        mak_move_time(frame, mak_shift); // {MARKER}\n",
            ),
            (
                "            mak_tap_label_active(f->global->mak_core, u->label))\n"
                "            mak_tap_write(f->global->mak_core, u->label, true, frame.data);\n",
                f"            mak_tap_label_active(f->global->mak_core, u->label)) {{ // {MARKER}\n"
                "            mak_move_time(frame, -mak_shift);\n"
                "            mak_tap_write(f->global->mak_core, u->label, true, frame.data);\n"
                "            mak_move_time(frame, mak_shift);\n"
                "        }\n",
            ),
        ]
    p.edits(chain, edits)

    p.edits("player/audio.c", [
        (HOLD_BODY, f"    mak_update_hold(mpctx); // {MARKER}\n"),
        (
            "void fill_audio_out_buffers(struct MPContext *mpctx)\n{\n",
            HOLD + HOLD_BODY + HOLD_END +
            "void fill_audio_out_buffers(struct MPContext *mpctx)\n{\n",
        ),
        (
            "        if (reinit_audio_filters_and_output(mpctx) < 0)\n"
            "            return;\n"
            "    }\n",
            "        if (reinit_audio_filters_and_output(mpctx) < 0)\n"
            "            return;\n"
            f"        // {MARKER}: the output is open now, and the filters run\n"
            "        // before the next call: a short first range could end there.\n"
            "        mak_update_hold(mpctx);\n"
            "    }\n",
        ),
        (
            "            ao_c->start_pts = pts;\n"
            "            mp_filter_wakeup(ao_c->ao_filter);\n",
            "            ao_c->start_pts = pts;\n"
            f"            if (ok) {{ // {MARKER}\n"
            "                ao_c->filter->mak_clip_start = pts;\n"
            "                ao_c->filter->mak_from_start = get_play_start_pts(mpctx) <=\n"
            "                    get_start_time(mpctx, mpctx->play_dir) + 1e-6;\n"
            "                ao_c->filter->mak_wait_start = false;\n"
            "                mp_filter_wakeup(ao_c->filter->f);\n"
            "            }\n"
            "            mp_filter_wakeup(ao_c->ao_filter);\n",
        ),
        (
            "    ao_c->start_pts = MP_NOPTS_VALUE;\n",
            "    ao_c->start_pts = MP_NOPTS_VALUE;\n"
            f"    // {MARKER}: a kept chain cuts the start before the filters.\n"
            "    ao_c->filter->mak_wait_start = ao_c->filter->mak_join;\n",
        ),
        (
            "        ao_c->filter->got_output_eof = false;\n"
            "        mak_kept = true;\n",
            "        ao_c->filter->got_output_eof = false;\n"
            f"        ao_c->filter->mak_join = mpctx->play_dir > 0; // {MARKER}\n"
            "        mak_kept = true;\n",
        ),
        (
            "        double startpts = mpctx->audio_status == STATUS_SYNCING ?\n",
            f"        // {MARKER}: a kept chain was cut at its input: what comes\n"
            "        // before the start is the end of the file before.\n"
            "        double startpts = mpctx->audio_status == STATUS_SYNCING &&\n"
            "                          !ao_c->filter->mak_joined ?\n",
        ),
    ])

    p.edits("player/playloop.c", [(
        "    if (hr_seek) {\n"
        "        mpctx->hrseek_active = true;\n",
        f"    // {MARKER}: the filters start from the target.\n"
        "    if (mpctx->ao_chain) {\n"
        "        struct mp_output_chain *mak_c = mpctx->ao_chain->filter;\n"
        "        mak_c->mak_cut_start = hr_seek && !mpctx->in_playloop && play_dir > 0;\n"
        "        if (mak_c->mak_cut_start)\n"
        "            mak_c->mak_clip_start = seek_pts;\n"
        "    }\n"
        "\n"
        "    if (hr_seek) {\n"
        "        mpctx->hrseek_active = true;\n",
    )])


anchor.main(apply, "patch_gapless_range", marker=MARKER)
