/* MAK_AF_COMMAND_ARGS_PATCH_V2 ─── a command the filter plays again when
 * its graph starts: target, option and value as af-command sent them. once
 * is set for a command whose value the arguments of a direct filter now
 * hold: the graph built before it needs it, the next ones do not. */
struct mak_replay_cmd {
    char *target, *cmd, *arg;
    bool once;
};

static bool mak_streq0(const char *a, const char *b)
{
    return !strcmp(a ? a : "all", b ? b : "all");
}

static void mak_replay_remove(struct lavfi *c, int n)
{
    struct mak_replay_cmd *e = &c->mak_replay[n];
    talloc_free(e->target);
    talloc_free(e->cmd);
    talloc_free(e->arg);
    MP_TARRAY_REMOVE_AT(c->mak_replay, c->mak_num_replay, n);
}

/* MAK_AF_COMMAND_ARGS_PATCH_V2 ─── a command for one user filter
 * (cmd->mak_replay) that took. The graph keeps its string and lavfi frees
 * it at every reset (seek, loop, format change), so a command the
 * arguments did not save is played again each time a graph starts
 * (cmd->mak_kept tells the output chain, which keeps it for the filters it
 * builds later). One that the arguments saved is not, and an older one for
 * the same option goes, unless the graph already built before the save
 * still needs it once. A later command for the same target and option
 * replaces the value and keeps the place. */
static void mak_lavfi_note_command(struct lavfi *c,
                                   struct mp_filter_command *cmd, bool started)
{
    if (!cmd->mak_replay)
        return;
    int i = -1;
    for (int n = 0; n < c->mak_num_replay; n++) {
        if (mak_streq0(c->mak_replay[n].target, cmd->target) &&
            !strcmp(c->mak_replay[n].cmd, cmd->cmd))
            i = n;
    }
    if (started && cmd->mak_saved) {
        if (i >= 0)
            mak_replay_remove(c, i);
        return;
    }
    if (i < 0) {
        struct mak_replay_cmd e = {
            .target = cmd->target ? talloc_strdup(c, cmd->target) : NULL,
            .cmd = talloc_strdup(c, cmd->cmd),
        };
        MP_TARRAY_APPEND(c, c->mak_replay, c->mak_num_replay, e);
        i = c->mak_num_replay - 1;
    }
    struct mak_replay_cmd *e = &c->mak_replay[i];
    talloc_free(e->arg);
    e->arg = talloc_strdup(c, cmd->arg);
    e->once = cmd->mak_saved;
    cmd->mak_kept = !e->once;
}

/* MAK_AF_COMMAND_ARGS_PATCH_V2 ─── called once the graph is configured:
 * the kept commands, in the order they first came. One the new graph
 * refuses (its filter is gone from it) is dropped. */
static void mak_lavfi_replay(struct lavfi *c)
{
    for (int n = 0; n < c->mak_num_replay; n++) {
        struct mak_replay_cmd *e = &c->mak_replay[n];
        int r = avfilter_graph_send_command(c->graph, e->target, e->cmd,
                                            e->arg, &(char){0}, 0, 0);
        if (r < 0) {
            MP_WARN(c, "%s %s=%s is refused by the new graph: dropped\n",
                    e->target ? e->target : "all", e->cmd, e->arg);
        } else {
            MP_VERBOSE(c, "%s %s=%s played again\n",
                       e->target ? e->target : "all", e->cmd, e->arg);
        }
        if (r < 0 || e->once)
            mak_replay_remove(c, n--);
    }
}

/* MAK_AF_COMMAND_ARGS_PATCH_V2 ─── a command for one user filter that
 * comes before the graph started (it starts with the first frame: after an
 * af set, a seek, a track switch). Upstream refuses it. It is taken when
 * the graph built for the next start can check it: every filter the
 * target names that has the option (the flags ff_filter_process_command
 * asks for) takes the value, and one does. It then plays as the graph
 * starts. A command the filter's own code handles, or a filter that cannot
 * build its graph, is refused as upstream. */
static bool mak_lavfi_command_before_start(struct lavfi *c,
                                           struct mp_filter_command *cmd)
{
    if (cmd->type != MP_FILTER_COMMAND_TEXT || !cmd->mak_replay ||
        !cmd->cmd || !cmd->arg || c->failed)
        return false;
    // The graph that init_graph would build at the next frame.
    if (!c->graph)
        precreate_graph(c, false);
    if (!c->graph)
        return false;
    const char *target = cmd->target ? cmd->target : "all";
    bool found = false;
    for (unsigned n = 0; n < c->graph->nb_filters; n++) {
        AVFilterContext *f = c->graph->filters[n];
        if (strcmp(target, "all") != 0 && strcmp(target, f->name) != 0 &&
            strcmp(target, f->filter->name) != 0)
            continue;
        if (!f->priv || !av_opt_find2(f->priv, cmd->cmd, NULL,
                                      AV_OPT_FLAG_RUNTIME_PARAM |
                                      AV_OPT_FLAG_FILTERING_PARAM,
                                      AV_OPT_SEARCH_CHILDREN, NULL))
            continue;
        bool is_default;
        if (!mak_check_value(f->filter, cmd->cmd, cmd->arg, &is_default)) {
            MP_VERBOSE(c, "%s=%s is not a value of the option: refused\n",
                       cmd->cmd, cmd->arg);
            return false;
        }
        found = true;
    }
    if (!found)
        return false;
    // A direct filter saves it in its arguments too (af reads it).
    mak_lavfi_save_command(c, cmd);
    mak_lavfi_note_command(c, cmd, false);
    return true;
}

