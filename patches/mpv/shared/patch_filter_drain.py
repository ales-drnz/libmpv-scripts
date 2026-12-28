#!/usr/bin/env python3
# Copyright © 2026 & onwards, Alessandro Di Ronza <ales.drnz@gmail.com>.
# All rights reserved.
# Use of this source code is governed by BSD 3-Clause license that can be found in the LICENSE file.

"""Take a filter out of the audio chain without a jump in the sound.

Problem
=======

A change of `af` while a file plays freed each filter taken out with the
samples it held: a limiter switched off cut 5 ms out of the track, a click.
The frames between two filters whose link changed were dropped too, up to 85
ms of the track, whether a filter went out or came in.

Fix
===

  - A filter taken out that holds less than 0.2 s stays in the chain, in its
    place, until it gave its samples: it gets an EOF and no more input. Then
    it passes the audio on untouched, and the next change of `af` frees it. It
    gives no more than the audio that went in and did not come out, by its
    times: an EOF makes some filters play a tail (aecho, afir) or go on for
    good (apad). Its label is free at once.
  - A filter that holds more is freed, and the player seeks to where it is,
    as before.
  - alimiter does not say that it holds samples (its times are those of the
    input), nor gives them at an EOF, unless its option latency is on.
    MP_FILTER_COMMAND_MAK_DRAIN asks it for both, through the command of
    patch_ffmpeg_alimiter_drain.py.
  - The same when the format of the audio changes before a limiter that stays
    (an equalizer switched on before it, a 24-bit track after a 16-bit one):
    its graph starts over, and what it held was lost. The new graph starts
    with as much silence, which is not given: the sound goes on from what the
    old one held.
  - The frames in a link that changes go to the filter before it, which gives
    them first; if that one goes too, to the one before the next that stays,
    or the new one in its place would change them again.
  - What a filter holds goes through the filter after it also when that one is
    replaced by the same change (a preset with another gain after the
    limiter): the new one takes it.

A limiter put in without latency=1 still starts with 5 ms of silence, as its
option says.

Needs chain_eof.

Test: verify/tests/native/af_switch_test.c.

Usage: patch_filter_drain.py <mpv source dir>
"""
from __future__ import annotations

import sys
from pathlib import Path

sys.dont_write_bytecode = True
sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "_lib"))
import anchor  # noqa: E402

MARKER = "MAK_FILTER_DRAIN_PATCH_V2"

FIELDS = f"""\

    // {MARKER}: frames taken from a link that changed, given first.
    struct mp_frame *mak_queue;
    int num_mak_queue;
    // The ends of the audio that went into f and came out.
    double mak_in_end, mak_out_end;
    // Taken out of the user's list: f gives what it holds up to
    // mak_drain_end, then (mak_gone) the wrapper passes its input on.
    // mak_eof_due: f had the EOF of the input. mak_next: the user filter
    // that follows, or NULL.
    bool mak_leaving, mak_gone, mak_eof_due;
    double mak_drain_end;
    struct mp_user_filter *mak_next;
}};
"""

LEAVE = f"""\
// {MARKER}: a filter taken out of the chain gives what it holds.
static void mak_leave(struct mp_filter *f, struct mp_user_filter *u)
{{
    if (!u->mak_gone && mp_filter_has_failed(u->f))
        u->mak_gone = true;
    if (!u->mak_gone) {{
        if (!u->in_eof && mp_pin_in_needs_data(u->f->pins[0])) {{
            mp_pin_in_write(u->f->pins[0], MP_EOF_FRAME);
            u->in_eof = true;
        }}
        if (!mp_pin_can_transfer_data(f->ppins[1], u->f->pins[1]))
            return;
        struct mp_frame frame = mp_pin_out_read(u->f->pins[1]);
        double end = frame.type == MP_FRAME_AUDIO ?
                     mp_aframe_end_pts(frame.data) : MP_NOPTS_VALUE;
        if (end == MP_NOPTS_VALUE) {{
            mp_frame_unref(&frame);
            u->mak_gone = true;
        }} else if (end >= u->mak_drain_end) {{
            // A quarter of a sample, for the rounding of the times.
            mp_aframe_clip_timestamps(frame.data, MP_NOPTS_VALUE, u->mak_drain_end +
                                      0.25 / mp_aframe_get_effective_rate(frame.data));
            u->mak_gone = true;
        }}
        if (frame.type && mp_aframe_get_size(frame.data)) {{
            mp_pin_in_write(f->ppins[1], frame);
            return;
        }}
        mp_frame_unref(&frame);
        if (!u->mak_gone) {{
            mp_filter_internal_mark_progress(f);
            return;
        }}
    }}
    // Nothing held any more: mp_output_get_measured_total_delay().
    u->last_in_pts = u->last_out_pts = MP_NOPTS_VALUE;
    if (u->mak_eof_due) {{
        if (mp_pin_in_needs_data(f->ppins[1])) {{
            mp_pin_in_write(f->ppins[1], MP_EOF_FRAME);
            u->mak_eof_due = false;
        }}
        return;
    }}
    mp_pin_transfer_data(f->ppins[1], f->ppins[0]);
}}

static void user_wrapper_process(struct mp_filter *f)
{{
    struct mp_user_filter *mak_u = f->priv; // {MARKER}
    if (mak_u->num_mak_queue) {{
        if (mp_pin_in_needs_data(f->ppins[1])) {{
            struct mp_frame frame = mak_u->mak_queue[0];
            MP_TARRAY_REMOVE_AT(mak_u->mak_queue, mak_u->num_mak_queue, 0);
            mp_pin_in_write(f->ppins[1], frame);
        }}
        return;
    }}
    if (mak_u->mak_leaving) {{
        mp_filter_set_error_handler(mak_u->f, f);
        mak_leave(f, mak_u);
        return;
    }}

"""

QUEUE = f"""\
// {MARKER}
static void mak_clear_queue(struct mp_user_filter *u)
{{
    for (int n = 0; n < u->num_mak_queue; n++)
        mp_frame_unref(&u->mak_queue[n]);
    u->num_mak_queue = 0;
}}

"""

UPDATE = f"""\
// {MARKER}: whether u, taken out of the user's list, is to give what
// it holds first.
static bool mak_start_leaving(struct mp_user_filter *u)
{{
    if (u->p->type != MP_OUTPUT_CHAIN_AUDIO || u->failed ||
        u->mak_in_end == MP_NOPTS_VALUE || u->mak_out_end == MP_NOPTS_VALUE)
        return false;
    double held = u->mak_in_end - u->mak_out_end;
    if (held >= 0.2)
        return false; // the player seeks to where it is (reinit_audio_filters)
    struct mp_filter_command cmd = {{.type = MP_FILTER_COMMAND_MAK_DRAIN}};
    if (!u->in_eof && mp_filter_command(u->f, &cmd))
        held += cmd.speed;
    if (held < 1e-6)
        return false;
    MP_VERBOSE(u->p, "[%s] taken out, playing the %.4f s it holds\\n", u->name, held);
    u->mak_leaving = true;
    u->mak_drain_end = u->mak_out_end + held;
    u->mak_eof_due = u->eof_held;
    u->eof_held = false;
    TA_FREEP(&u->label);
    return true;
}}

static bool mak_has(struct mp_user_filter **list, int num, struct mp_user_filter *u)
{{
    for (int n = 0; n < num; n++) {{
        if (list[n] == u)
            return true;
    }}
    return false;
}}

// {MARKER}: whether a new filter takes the place of an old one.
static bool mak_same_place(struct mp_user_filter *a, struct mp_user_filter *b)
{{
    const char *la = a->label && !a->generated_label ? a->label : "";
    const char *lb = b->label && !b->generated_label ? b->label : "";
    return !strcmp(a->name, b->name) && !strcmp(la, lb);
}}

// {MARKER}: replaces the user filters with res. Those that hold samples stay
// for a while (p->mak_leaving), and no frame between two filters is lost.
static void mak_replace_filters(struct mp_output_chain *c,
                                struct mp_user_filter **res, int num_res)
{{
    struct chain *p = c->f->priv;
    void *tmp = talloc_new(NULL);
    int num_old = p->num_all_filters;
    struct mp_user_filter **old =
        talloc_memdup(tmp, p->all_filters, num_old * sizeof(old[0]));
    struct mp_user_filter **drop = NULL, **leaving = NULL;
    int num_drop = 0, num_leaving = 0;

    for (int n = 0; n < num_old; n++) {{
        struct mp_user_filter *u = old[n];
        bool was_leaving = u->mak_leaving;
        if (!was_leaving && (!mak_has(p->user_filters, p->num_user_filters, u) ||
                             mak_has(res, num_res, u)))
            continue;
        if (was_leaving ? u->mak_gone && !u->mak_eof_due : !mak_start_leaving(u)) {{
            if (u->eof_held) /* MAK_CHAIN_EOF_PATCH_V1 */
                c->dropped_eof = true;
            MP_TARRAY_APPEND(tmp, drop, num_drop, u);
            continue;
        }}
        u->mak_next = NULL;
        for (int i = n + 1; i < num_old && !u->mak_next; i++) {{
            if (mak_has(res, num_res, old[i])) {{
                u->mak_next = old[i];
                break;
            }}
            // Or the one that takes its place: what u holds goes through it.
            // At the same distance from the end first.
            for (int k = 0; k < num_res && !u->mak_next; k++) {{
                int at = (num_res - num_old + i + k) % num_res;
                at += at < 0 ? num_res : 0;
                if (!mak_has(old, num_old, res[at]) &&
                    mak_same_place(res[at], old[i]))
                    u->mak_next = res[at];
            }}
        }}
        MP_TARRAY_APPEND(p, leaving, num_leaving, u);
    }}

    talloc_free(p->mak_leaving);
    p->mak_leaving = leaving;
    p->num_mak_leaving = num_leaving;
    talloc_free(p->user_filters);
    p->user_filters = res;
    p->num_user_filters = num_res;
    mak_list_filters(p);

    // From the output to the input, so the oldest frame comes first.
    struct mp_frame *frames = NULL;
    int num_frames = 0;
    for (int n = num_old - 1; n > 0; n--) {{
        struct mp_user_filter *a = old[n - 1], *b = old[n];
        bool linked = false;
        for (int i = 1; i < p->num_all_filters; i++)
            linked |= p->all_filters[i - 1] == a && p->all_filters[i] == b;
        if (!linked && mp_pin_out_has_data(b->wrapper->ppins[0])) {{
            MP_TARRAY_APPEND(tmp, frames, num_frames,
                             mp_pin_out_read(b->wrapper->ppins[0]));
        }}
        for (int i = 0; i < a->num_mak_queue; i++)
            MP_TARRAY_APPEND(tmp, frames, num_frames, a->mak_queue[i]);
        a->num_mak_queue = 0;
        if (mak_has(drop, num_drop, a)) {{
            // They had the effect of a, so not again of the filter in its
            // place: they go in front of the first filter that stays after a.
            struct mp_user_filter *next = NULL, *to = NULL;
            for (int i = n; i < num_old && !next; i++) {{
                if (!mak_has(drop, num_drop, old[i]))
                    next = old[i];
            }}
            for (int i = 1; i < p->num_all_filters && !to; i++) {{
                if (p->all_filters[i] == next)
                    to = p->all_filters[i - 1];
            }}
            for (int i = 0; to && i < num_frames; i++)
                MP_TARRAY_APPEND(to, to->mak_queue, to->num_mak_queue, frames[i]);
            if (to)
                num_frames = 0;
            continue;
        }}
        for (int i = 0; i < num_frames; i++)
            MP_TARRAY_APPEND(a, a->mak_queue, a->num_mak_queue, frames[i]);
        num_frames = 0;
    }}

    for (int n = 0; n < num_drop; n++)
        talloc_free(drop[n]->wrapper);
    talloc_free(tmp);

    relink_filter_list(p);
    for (int n = 0; n < p->num_all_filters; n++)
        mp_filter_wakeup(p->all_filters[n]->wrapper);
}}

"""

LAVFI = f"""\
    // {MARKER}
    if (cmd->type == MP_FILTER_COMMAND_MAK_DRAIN) {{
        if (c->initialized && !c->draining_recover)
            mak_drain_limiters(c);
        cmd->speed = c->mak_drained;
        return c->initialized;
    }}

"""

LIMITERS = f"""\
// {MARKER}: before an EOF that does not end the audio: the limiters of the
// graph give what they hold at it. Adds the seconds that their times do not
// show to mak_drained.
static void mak_drain_limiters(struct lavfi *c)
{{
    for (int n = 0; n < c->graph->nb_filters; n++) {{
        AVFilterContext *flt = c->graph->filters[n];
        char res[64] = "";
        int held, rate;
        if (!strcmp(flt->filter->name, "alimiter") &&
            avfilter_graph_send_command(c->graph, flt->name, "mak_drain", "",
                                        res, sizeof(res), 0) >= 0 &&
            sscanf(res, "%d/%d", &held, &rate) == 2 && rate > 0)
            c->mak_drained += held / (double)rate;
    }}
}}

"""


def apply(p):
    p.edits("filters/filter.h", [(
        "    MP_FILTER_COMMAND_IS_ACTIVE,\n};\n",
        "    MP_FILTER_COMMAND_IS_ACTIVE,\n"
        f"    MP_FILTER_COMMAND_MAK_DRAIN, // {MARKER}: before an EOF that takes\n"
        "        // the filter out; speed: seconds it holds beyond its times\n"
        "};\n",
    )])

    p.edits("filters/f_lavfi.c", [
        (
            "    bool draining_recover;\n",
            "    bool draining_recover;\n"
            f"    double mak_drained; // {MARKER}: mak_drain_limiters()\n"
            "    double mak_silence; // seconds the graph starts with, not to give\n",
        ),
        (
            "    c->draining_recover = false;\n"
            "    c->in_pts = MP_NOPTS_VALUE;\n",
            "    c->draining_recover = false;\n"
            "    c->mak_drained = c->mak_silence = 0;\n"
            "    c->in_pts = MP_NOPTS_VALUE;\n",
        ),
        (
            "        if (!c->draining_recover)\n"
            "            MP_VERBOSE(c, \"format change on %s\\n\", pad->name);\n",
            "        if (!c->draining_recover)\n"
            "            MP_VERBOSE(c, \"format change on %s\\n\", pad->name);\n"
            f"        if (c->initialized && !c->draining_recover && !pad->buffer_is_eof)\n"
            f"            mak_drain_limiters(c); // {MARKER}\n",
        ),
        (
            "static void send_global_eof(struct lavfi *c)\n{\n",
            LIMITERS + "static void send_global_eof(struct lavfi *c)\n{\n",
        ),
        (
        "static bool lavfi_command(struct mp_filter *f, struct mp_filter_command *cmd)\n"
        "{\n"
        "    struct lavfi *c = f->priv;\n"
        "\n",
        "static bool lavfi_command(struct mp_filter *f, struct mp_filter_command *cmd)\n"
        "{\n"
        "    struct lavfi *c = f->priv;\n"
        "\n" + LAVFI,
        ),
        (
            "            free_graph(c);\n"
            "            mp_filter_internal_mark_progress(c->f);\n",
            f"            double drained = c->mak_drained; // {MARKER}\n"
            "            free_graph(c);\n"
            "            c->mak_silence = drained;\n"
            "            mp_filter_internal_mark_progress(c->f);\n",
        ),
        (
            "            av_frame_unref(c->tmp_frame);\n"
            "            if (frame.type) {\n",
            "            av_frame_unref(c->tmp_frame);\n"
            f"            if (frame.type == MP_FRAME_AUDIO && c->mak_silence > 0) {{ // {MARKER}\n"
            "                double rate = mp_aframe_get_rate(frame.data);\n"
            "                int size = mp_aframe_get_size(frame.data);\n"
            "                int cut = MPMIN(lrint(c->mak_silence * rate), size);\n"
            "                mp_aframe_skip_samples(frame.data, cut);\n"
            "                c->mak_silence = cut < size ? 0 : c->mak_silence - cut / rate;\n"
            "                if (cut == size) {\n"
            "                    mp_frame_unref(&frame);\n"
            "                    progress = true;\n"
            "                    continue;\n"
            "                }\n"
            "            }\n"
            "            if (frame.type) {\n",
        ),
    ])

    # What a filter gives comes on its own times (patch_gapless_range.py).
    chain, leave = "filters/f_output_chain.c", LEAVE
    if "mak_own" in p.text(chain):
        read = "        struct mp_frame frame = mp_pin_out_read(u->f->pins[1]);\n"
        leave = leave.replace(read, read + "        mak_move_time(frame, u->mak_own);\n")

    p.edits(chain, [
        (
            "    int num_user_filters;\n",
            "    int num_user_filters;\n"
            "\n"
            f"    // {MARKER}: taken out, in the order of the chain.\n"
            "    struct mp_user_filter **mak_leaving;\n"
            "    int num_mak_leaving;\n",
        ),
        (
            "    /* MAK_CHAIN_EOF_PATCH_V1: an EOF went into f and has not come out. */\n"
            "    bool eof_held;\n"
            "};\n",
            "    /* MAK_CHAIN_EOF_PATCH_V1: an EOF went into f and has not come out. */\n"
            "    bool eof_held;\n" + FIELDS,
        ),
        (
            "static void user_wrapper_process(struct mp_filter *f)\n{\n",
            leave,
        ),
        (
            "            u->last_in_pts = pts;\n",
            "            u->last_in_pts = pts;\n"
            f"        if (frame.type == MP_FRAME_AUDIO) {{ // {MARKER}\n"
            "            u->mak_in_end = mp_aframe_end_pts(frame.data);\n"
            "            if (u->mak_out_end == MP_NOPTS_VALUE)\n"
            "                u->mak_out_end = pts;\n"
            "        }\n",
        ),
        (
            "            u->last_out_pts = pts;\n",
            "            u->last_out_pts = pts;\n"
            f"        if (frame.type == MP_FRAME_AUDIO) // {MARKER}\n"
            "            u->mak_out_end = mp_aframe_end_pts(frame.data);\n",
        ),
        (
            "static void user_wrapper_reset(struct mp_filter *f)\n"
            "{\n"
            "    struct mp_user_filter *u = f->priv;\n",
            QUEUE +
            "static void user_wrapper_reset(struct mp_filter *f)\n"
            "{\n"
            "    struct mp_user_filter *u = f->priv;\n"
            "\n"
            f"    mak_clear_queue(u); // {MARKER}\n"
            "    u->mak_in_end = u->mak_out_end = MP_NOPTS_VALUE;\n"
            "    u->mak_gone = u->mak_leaving;\n"
            "    u->mak_eof_due = false;\n",
        ),
        (
            "static void user_wrapper_destroy(struct mp_filter *f)\n"
            "{\n"
            "    struct mp_user_filter *u = f->priv;\n",
            "static void user_wrapper_destroy(struct mp_filter *f)\n"
            "{\n"
            "    struct mp_user_filter *u = f->priv;\n"
            f"    mak_clear_queue(u); // {MARKER}\n",
        ),
        (
            "    wrapper->last_is_active = true;\n",
            "    wrapper->last_is_active = true;\n"
            f"    wrapper->mak_in_end = wrapper->mak_out_end = MP_NOPTS_VALUE; // {MARKER}\n",
        ),
        (
            "static void relink_filter_list(struct chain *p)\n{\n",
            f"// {MARKER}: the filters in the order of the chain.\n"
            "static void mak_list_filters(struct chain *p)\n{\n",
        ),
        (
            "        for (int i = 0; i < filters_num; i++)\n"
            "            MP_TARRAY_APPEND(p, p->all_filters, p->num_all_filters, filters[i]);\n"
            "    }\n",
            "        for (int i = 0; i < filters_num + (n == 1); i++) {\n"
            "            struct mp_user_filter *u = i < filters_num ? filters[i] : NULL;\n"
            f"            // {MARKER}: before the filter it was before, or last.\n"
            "            for (int l = 0; n == 1 && l < p->num_mak_leaving; l++) {\n"
            "                if (p->mak_leaving[l]->mak_next == u)\n"
            "                    MP_TARRAY_APPEND(p, p->all_filters, p->num_all_filters,\n"
            "                                     p->mak_leaving[l]);\n"
            "            }\n"
            "            if (u)\n"
            "                MP_TARRAY_APPEND(p, p->all_filters, p->num_all_filters, u);\n"
            "        }\n"
            "    }\n"
            "}\n"
            "\n"
            "static void relink_filter_list(struct chain *p)\n{\n"
            "    mak_list_filters(p);\n",
        ),
        (
            "bool mp_output_chain_update_filters(struct mp_output_chain *c,\n"
            "                                    struct m_obj_settings *list)\n{\n",
            UPDATE +
            "bool mp_output_chain_update_filters(struct mp_output_chain *c,\n"
            "                                    struct m_obj_settings *list)\n{\n",
        ),
        (
            "    for (int n = 0; n < p->num_user_filters; n++) {\n"
            "        if (!used[n]) {\n"
            "            if (p->user_filters[n]->eof_held) /* MAK_CHAIN_EOF_PATCH_V1 */\n"
            "                c->dropped_eof = true;\n"
            "            talloc_free(p->user_filters[n]->wrapper);\n"
            "        }\n"
            "    }\n"
            "\n"
            "    talloc_free(p->user_filters);\n"
            "    p->user_filters = res;\n"
            "    p->num_user_filters = num_res;\n"
            "\n"
            "    relink_filter_list(p);\n",
            f"    mak_replace_filters(c, res, num_res); // {MARKER}\n",
        ),
    ])


anchor.main(apply, "patch_filter_drain", marker=MARKER)
