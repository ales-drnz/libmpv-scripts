# Copyright © 2026 & onwards, Alessandro Di Ronza <ales.drnz@gmail.com>.
# All rights reserved.
# Use of this source code is governed by BSD 3-Clause license that can be found in the LICENSE file.

"""af-command that updates the arguments the filter keeps.

Upstream af-command (and vf-command) moves only the live libavfilter
graph. mpv keeps the arguments of every filter in three places, and none
of them learns the new value:

    filters/f_lavfi.c        direct_filter_opts, which the graph is created
                             from again at every reset: a seek, a loop or a
                             format change brings the old value back
    filters/f_output_chain.c the creation args of each user filter, which an
                             af set compares to keep a filter: an af set
                             with the old value keeps the live one (F50)
    player/command.c         the af and vf options: af reads the old value,
                             and a chain made again from them (another
                             audio track, the next file) starts with it

mpv_audio_kit worked around it by writing the whole chain again after a
seek or a track switch, and its rollback after a refused write could not
bring the audio back (F50).

===== One authority =====

lavfi, which knows the AVOptions, decides. When avfilter_graph_send_command
succeeded on a direct filter (lavfi-<name>), the target names it and the
command is an option of the filter that takes commands, it updates
direct_filter_opts and hands the new arguments up in struct
mp_filter_command (mak_opts). f_output_chain copies them into the filter's
creation args and command.c into the entry of af or vf, both equal. The
three stay equal to the live values: a reset makes the graph with them, a
track switch or the next file keeps them, an af set with the old values
builds the filter again, and an af set with the live ones keeps it.

The new value replaces the argument of the same option (name, alias or
position), keeping its spelling. An option with no argument gets one in
name order, the order mpv_audio_kit writes (its codegen sorts the options
by name, not by the AVOption table). A value equal to the option's default
drops the argument, as mpv_audio_kit leaves defaults out. So af reads the
string the kit would write for the live values, and its next af set keeps
the filter instead of building it again. A value that the option refuses
(a command the filter's own code handles) is not saved, since the graph
would no longer start.

A lavfi=[graph] filter, lavfi-bridge (whose entry holds name= and opts=,
not the filter's arguments), a command that is not an option, a refused
command and the "all" target keep the arguments as they were, as
upstream.

===== Replay (V2) =====

A graph keeps its string, so the commands to a lavfi=[graph] filter or to
lavfi-bridge, and any other that took without being saved, are played
again instead. The filter keeps them, the latest value for each target
and option, and sends them each time its graph starts (after a seek, a
loop, a format change). The player keeps them for each filter list across
the chains it builds (a track switch, audio-reload, the next file): a new
filter with the same label and the same creation args gets them, and they
go once the list holds no such filter (an af set with another graph for
the label) or the new graph refuses them.

Before its graph starts (after an af set, a seek, a track switch, until
the first frame) a filter refuses every command upstream. It now takes
one it can check on the graph it will start: every filter the target
names that has the option takes the value, and one does. It plays once
the graph starts, and a direct filter saves it as above. The "all" target
keeps the upstream behaviour.

===== Capability =====

The read-only flags af-command-saves-args and af-command-replays-graphs
(V2) are yes. Without the patch, or with V1, they do not exist, so a
client knows which behaviour it has.

Files patched
=============

    filters/filter.h          struct mp_filter_command: mak_ta, mak_saved,
                              mak_opts, mak_old, mak_index, mak_replay,
                              mak_kept
    filters/f_lavfi.c         lavfi_command saves the arguments
                              (af_command_args/lavfi_insert.c), keeps and
                              replays the others, takes one before the
                              graph starts (af_command_args/lavfi_replay.c)
    filters/f_output_chain.c  mp_output_chain_command copies them for a
                              lavfi-<name> filter
                              (af_command_args/output_chain_insert.c); the
                              "all" target saves nothing; the memory of
                              the kept ones, given to the filters an update
                              builds (af_command_args/output_chain_memory.c)
    filters/f_output_chain.h  mp_output_chain_set_memory
    player/core.h             the memories of af and vf
    player/audio.c, video.c   the chain gets its memory before an update
    player/command.c          cmd_filter_command updates af or vf
                              (af_command_args/command_insert.c)
    player/mak_property_getters.inc  the af-command-saves-args property
                              (af_command_args/property_insert.c)
    player/mak_property_table.inc    its entry (the seam of
                              patch_property_seam.py, which runs first)

Usage: patch_af_command_args.py <mpv source dir>
"""
from __future__ import annotations

import sys
from pathlib import Path

sys.dont_write_bytecode = True
sys.path.insert(0, str(Path(__file__).resolve().parents[2] / '_lib'))
import anchor  # noqa: E402
import property_seam as seam  # noqa: E402

MARKER = 'MAK_AF_COMMAND_ARGS_PATCH_V2'

FILTER_H = 'filters/filter.h'
LAVFI = 'filters/f_lavfi.c'
CHAIN = 'filters/f_output_chain.c'
COMMAND = 'player/command.c'


# ─── filter.h ──────────────────────────────────────────────────────────

FILTER_CMD = (
    '    // For MP_FILTER_COMMAND_IS_ACTIVE\n'
    '    bool is_active;\n'
    '};\n'
)

FILTER_CMD_NEW = (
    '    // For MP_FILTER_COMMAND_IS_ACTIVE\n'
    '    bool is_active;\n'
    '\n'
    '    /* ' + MARKER + ' ─── for MP_FILTER_COMMAND_TEXT. The caller sets\n'
    '     * mak_ta when it keeps the arguments of the filter in sync. A lavfi\n'
    '     * filter whose option the command set then saves the value: it sets\n'
    '     * mak_saved and mak_opts, its new arguments (key, value, ...,\n'
    '     * NULL) under mak_ta. mp_output_chain_command copies them into the\n'
    '     * filter\'s creation args and sets mak_old, the old ones, and\n'
    '     * mak_index, the index of the filter among the user filters. */\n'
    '    void *mak_ta;\n'
    '    bool mak_saved;\n'
    '    char **mak_opts;\n'
    '    char **mak_old;\n'
    '    int mak_index;\n'
    '\n'
    '    /* ' + MARKER + ' ─── mak_replay: set by the output chain for a\n'
    '     * command to one user filter. A lavfi filter then keeps a command\n'
    '     * that took and that its arguments did not save, plays it again at\n'
    '     * each start of its graph, and takes one before the graph started.\n'
    '     * It sets mak_kept for a command it keeps. */\n'
    '    bool mak_replay;\n'
    '    bool mak_kept;\n'
    '};\n'
)

LAVFI_STRUCT = 'struct lavfi {\n'

LAVFI_STRUCT_NEW = (
    '/* ' + MARKER + ': af_command_args/lavfi_replay.c */\n'
    'struct mak_replay_cmd;\n'
    'struct lavfi;\n'
    'static void mak_lavfi_replay(struct lavfi *c);\n'
    '\n'
    'struct lavfi {\n'
)

LAVFI_FIELDS = '    bool warned_nospeed;\n'

LAVFI_FIELDS_NEW = (
    '    bool warned_nospeed;\n'
    '\n'
    '    /* ' + MARKER + ': the commands played again at each start. */\n'
    '    struct mak_replay_cmd *mak_replay;\n'
    '    int mak_num_replay;\n'
)

LAVFI_STARTED = (
    '        c->initialized = true;\n'
    '\n'
    '        if (!c->direct_filter) // (output uninteresting for direct filters)\n'
)

LAVFI_STARTED_NEW = (
    '        c->initialized = true;\n'
    '        mak_lavfi_replay(c); /* ' + MARKER + ' */\n'
    '\n'
    '        if (!c->direct_filter) // (output uninteresting for direct filters)\n'
)

LAVFI_NOT_STARTED = (
    '    struct lavfi *c = f->priv;\n'
    '\n'
    '    if (!c->initialized)\n'
    '        return false;\n'
    '\n'
    '    switch (cmd->type) {\n'
)

LAVFI_NOT_STARTED_NEW = (
    '    struct lavfi *c = f->priv;\n'
    '\n'
    '    /* ' + MARKER + ': a command it can check waits for the start. */\n'
    '    if (!c->initialized)\n'
    '        return mak_lavfi_command_before_start(c, cmd);\n'
    '\n'
    '    switch (cmd->type) {\n'
)


# ─── f_lavfi.c ─────────────────────────────────────────────────────────

LAVFI_COMMAND = (
    'static bool lavfi_command(struct mp_filter *f, struct mp_filter_command *cmd)\n'
)

LAVFI_SEND = (
    '    case MP_FILTER_COMMAND_TEXT: {\n'
    '        return avfilter_graph_send_command(c->graph, cmd->target,\n'
    '                                           cmd->cmd, cmd->arg,\n'
    '                                           &(char){0}, 0, 0) >= 0;\n'
    '    }\n'
)

LAVFI_SEND_NEW = (
    '    case MP_FILTER_COMMAND_TEXT: {\n'
    '        /* ' + MARKER + ': a value that took is saved, or kept. */\n'
    '        if (avfilter_graph_send_command(c->graph, cmd->target,\n'
    '                                        cmd->cmd, cmd->arg,\n'
    '                                        &(char){0}, 0, 0) < 0)\n'
    '            return false;\n'
    '        mak_lavfi_save_command(c, cmd);\n'
    '        mak_lavfi_note_command(c, cmd, true);\n'
    '        return true;\n'
    '    }\n'
)


# ─── f_output_chain.c ──────────────────────────────────────────────────

CHAIN_COMMAND = (
    'bool mp_output_chain_command(struct mp_output_chain *c, const char *target,\n'
    '                             struct mp_filter_command *cmd)\n'
)

CHAIN_ALL = (
    '        // (Following old semantics.)\n'
    '        for (int n = 0; n < p->num_user_filters; n++)\n'
    '            mp_filter_command(p->user_filters[n]->f, cmd);\n'
    '        return true;\n'
)

CHAIN_ALL_NEW = (
    '        // (Following old semantics.)\n'
    '        /* ' + MARKER + ': "all" saves no argument. */\n'
    '        struct mp_filter_command all = *cmd;\n'
    '        all.mak_ta = NULL;\n'
    '        for (int n = 0; n < p->num_user_filters; n++)\n'
    '            mp_filter_command(p->user_filters[n]->f, &all);\n'
    '        return true;\n'
)

CHAIN_ONE = (
    '    struct mp_user_filter *f = find_by_label(p, target);\n'
    '    if (!f)\n'
    '        return false;\n'
    '\n'
    '    return mp_filter_command(f->f, cmd);\n'
    '}\n'
)

CHAIN_ONE_NEW = (
    '    struct mp_user_filter *f = find_by_label(p, target);\n'
    '    if (!f)\n'
    '        return false;\n'
    '\n'
    '    /* ' + MARKER + ': the creation args follow what the filter saved. */\n'
    '    return mak_chain_command(p, f, cmd);\n'
    '}\n'
)


CHAIN_STRUCT = (
    '    struct mp_user_filter **user_filters;\n'
    '    int num_user_filters;\n'
)

CHAIN_STRUCT_NEW = (
    '    struct mp_user_filter **user_filters;\n'
    '    int num_user_filters;\n'
    '\n'
    '    /* ' + MARKER + ': the player\'s memory of the kept commands. */\n'
    '    struct mak_chain_memory *mak_memory;\n'
)

CHAIN_UPDATED = (
    '    mp_filter_wakeup(p->f);\n'
    '\n'
    '    talloc_free(add);\n'
    '    talloc_free(used);\n'
    '    return true;\n'
)

CHAIN_UPDATED_NEW = (
    '    mp_filter_wakeup(p->f);\n'
    '\n'
    '    mak_memory_update(p, add, num_add); /* ' + MARKER + ' */\n'
    '\n'
    '    talloc_free(add);\n'
    '    talloc_free(used);\n'
    '    return true;\n'
)

CHAIN_H = 'filters/f_output_chain.h'

CHAIN_H_COMMAND = (
    'bool mp_output_chain_command(struct mp_output_chain *p, const char *target,\n'
    '                             struct mp_filter_command *cmd);\n'
)

CHAIN_H_COMMAND_NEW = CHAIN_H_COMMAND + (
    '\n'
    '/* ' + MARKER + ' ─── the memory of the commands its lavfi filters\n'
    ' * keep, which the player holds for one filter list across the chains it\n'
    ' * builds: created under ta_parent the first time (*memory NULL). Set\n'
    ' * before mp_output_chain_update_filters. */\n'
    'struct mak_chain_memory;\n'
    'void mp_output_chain_set_memory(struct mp_output_chain *p, void *ta_parent,\n'
    '                                struct mak_chain_memory **memory);\n'
)

CORE_H = 'player/core.h'

CORE_LAVFI = (
    '    struct mp_filter *lavfi;\n'
    '    char *lavfi_graph;\n'
)

CORE_LAVFI_NEW = CORE_LAVFI + (
    '\n'
    '    /* ' + MARKER + ': the commands the af and vf filters keep, across\n'
    '     * the chains (filters/f_output_chain.h). */\n'
    '    struct mak_chain_memory *mak_af_memory, *mak_vf_memory;\n'
)

AUDIO = 'player/audio.c'

AUDIO_UPDATE = (
    '    if (!mp_output_chain_update_filters(ao_c->filter, mpctx->opts->af_settings))\n'
)

AUDIO_UPDATE_NEW = (
    '    /* ' + MARKER + ' */\n'
    '    mp_output_chain_set_memory(ao_c->filter, mpctx, &mpctx->mak_af_memory);\n'
    + AUDIO_UPDATE
)

VIDEO = 'player/video.c'

VIDEO_UPDATE = (
    '    return mp_output_chain_update_filters(vo_c->filter, opts->vf_settings);\n'
)

VIDEO_UPDATE_NEW = (
    '    /* ' + MARKER + ' */\n'
    '    mp_output_chain_set_memory(vo_c->filter, mpctx, &mpctx->mak_vf_memory);\n'
    + VIDEO_UPDATE
)


# ─── command.c ─────────────────────────────────────────────────────────

# The entry, in player/mak_property_table.inc; the getter,
# af_command_args/property_insert.c, in player/mak_property_getters.inc.
TABLE_ENTRY = (
    '    /* ' + MARKER + ' */\n'
    '    {"af-command-saves-args", mp_property_af_command_saves_args},\n'
    '    {"af-command-replays-graphs", mp_property_af_command_replays_graphs},\n'
)

FILTER_COMMAND = 'static void cmd_filter_command(void *p)\n'

FILTER_COMMAND_RUN = (
    '        .arg = cmd->args[2].v.s,\n'
    '    };\n'
    '    cmd->success = mp_output_chain_command(chain, cmd->args[0].v.s, &filter_cmd);\n'
    '}\n'
)

FILTER_COMMAND_RUN_NEW = (
    '        .arg = cmd->args[2].v.s,\n'
    '        .mak_ta = talloc_new(NULL), /* ' + MARKER + ' */\n'
    '    };\n'
    '    cmd->success = mp_output_chain_command(chain, cmd->args[0].v.s, &filter_cmd);\n'
    '    /* ' + MARKER + ': af or vf takes what the filter saved. */\n'
    '    if (cmd->success && filter_cmd.mak_saved)\n'
    '        mak_filter_command_saved(mpctx, type, &filter_cmd);\n'
    '    talloc_free(filter_cmd.mak_ta);\n'
    '}\n'
)


def apply(p):
    p.edits(FILTER_H, [('struct mp_filter_command end', FILTER_CMD, FILTER_CMD_NEW)])
    p.edits(LAVFI, [
        ('struct lavfi', LAVFI_STRUCT, LAVFI_STRUCT_NEW),
        ('struct lavfi fields', LAVFI_FIELDS, LAVFI_FIELDS_NEW),
        ('init_graph started', LAVFI_STARTED, LAVFI_STARTED_NEW),
        ('lavfi_command', LAVFI_COMMAND,
         p.asset('af_command_args/lavfi_insert.c') +
         p.asset('af_command_args/lavfi_replay.c') + LAVFI_COMMAND),
        ('lavfi_command not started', LAVFI_NOT_STARTED, LAVFI_NOT_STARTED_NEW),
        ('lavfi_command text', LAVFI_SEND, LAVFI_SEND_NEW),
    ])
    p.edits(CHAIN, [
        ('struct chain', CHAIN_STRUCT, CHAIN_STRUCT_NEW),
        ('mp_output_chain_command', CHAIN_COMMAND,
         p.asset('af_command_args/output_chain_memory.c') +
         p.asset('af_command_args/output_chain_insert.c') + CHAIN_COMMAND),
        ('mp_output_chain_command all', CHAIN_ALL, CHAIN_ALL_NEW),
        ('mp_output_chain_command label', CHAIN_ONE, CHAIN_ONE_NEW),
        ('mp_output_chain_update_filters end', CHAIN_UPDATED, CHAIN_UPDATED_NEW),
    ])
    p.edits(CHAIN_H, [('mp_output_chain_command', CHAIN_H_COMMAND, CHAIN_H_COMMAND_NEW)])
    p.edits(CORE_H, [('lavfi_graph', CORE_LAVFI, CORE_LAVFI_NEW)])
    p.edits(AUDIO, [('recreate_audio_filters', AUDIO_UPDATE, AUDIO_UPDATE_NEW)])
    p.edits(VIDEO, [('recreate_video_filters', VIDEO_UPDATE, VIDEO_UPDATE_NEW)])
    seam.getters(p, p.asset('af_command_args/property_insert.c').rstrip('\n') + '\n\n')
    seam.table(p, TABLE_ENTRY)
    p.edits(COMMAND, [
        ('cmd_filter_command', FILTER_COMMAND,
         p.asset('af_command_args/command_insert.c') + FILTER_COMMAND),
        ('cmd_filter_command run', FILTER_COMMAND_RUN, FILTER_COMMAND_RUN_NEW),
    ])


anchor.main(apply, 'patch_af_command_args', marker=MARKER)
