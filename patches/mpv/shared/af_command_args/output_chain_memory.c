/* MAK_AF_COMMAND_ARGS_PATCH_V2 ─── the commands a lavfi user filter plays
 * again at each start of its graph (f_lavfi.c), kept by the player for one
 * filter list (af or vf) across the output chains it builds: a track
 * switch, the next file, audio-reload. Each one belongs to the filter with
 * that label and those creation args: a new filter that has both gets it
 * before its graph starts, and it goes once the list no longer holds such
 * a filter (an af set with another graph string for the label), or the
 * filter refuses it. */
struct mak_remembered {
    char *label;
    struct m_obj_settings *args; // the filter's creation args, 1 entry
    char *target, *cmd, *arg;
};

struct mak_chain_memory {
    struct mak_remembered *items;
    int num_items;
};

static bool mak_target_eq(const char *a, const char *b)
{
    return !strcmp(a ? a : "all", b ? b : "all");
}

static void mak_remembered_free(struct mak_remembered *r)
{
    struct m_option objs = {.type = &m_option_type_obj_settings_list};
    m_option_free(&objs, &r->args);
    talloc_free(r->label);
    talloc_free(r->target);
    talloc_free(r->cmd);
    talloc_free(r->arg);
}

static void mak_memory_remove(struct mak_chain_memory *m, int n)
{
    mak_remembered_free(&m->items[n]);
    MP_TARRAY_REMOVE_AT(m->items, m->num_items, n);
}

static void mak_memory_destroy(void *ptr)
{
    struct mak_chain_memory *m = ptr;
    while (m->num_items)
        mak_memory_remove(m, m->num_items - 1);
}

void mp_output_chain_set_memory(struct mp_output_chain *c, void *ta_parent,
                                struct mak_chain_memory **memory)
{
    if (!*memory) {
        *memory = talloc_zero(ta_parent, struct mak_chain_memory);
        talloc_set_destructor(*memory, mak_memory_destroy);
    }
    struct chain *p = c->f->priv;
    p->mak_memory = *memory;
}

static bool mak_memory_belongs(struct mak_remembered *r,
                               struct mp_user_filter *u)
{
    return u->label && u->args && !strcmp(r->label, u->label) &&
           m_obj_settings_equal(r->args, u->args);
}

/* MAK_AF_COMMAND_ARGS_PATCH_V2 ─── after a command to the user filter u
 * that took: one its lavfi graph keeps (cmd->mak_kept) is kept here, in
 * place of the value of an older one for the same target and option; one
 * its arguments saved replaces it. The others of u follow its creation
 * args, which a save changes. */
static void mak_memory_note(struct chain *p, struct mp_user_filter *u,
                            struct mp_filter_command *cmd)
{
    struct mak_chain_memory *m = p->mak_memory;
    if (!m || !u->label || !u->args || (!cmd->mak_kept && !cmd->mak_saved))
        return;
    struct m_option objs = {.type = &m_option_type_obj_settings_list};
    int i = -1;
    for (int n = 0; n < m->num_items; n++) {
        struct mak_remembered *r = &m->items[n];
        if (strcmp(r->label, u->label) != 0)
            continue;
        if (!m_obj_settings_equal(r->args, u->args)) {
            m_option_free(&objs, &r->args);
            m_option_copy(&objs, &r->args, &u->args);
        }
        if (mak_target_eq(r->target, cmd->target) && !strcmp(r->cmd, cmd->cmd))
            i = n;
    }
    if (cmd->mak_saved) {
        if (i >= 0)
            mak_memory_remove(m, i);
        return;
    }
    if (i < 0) {
        struct mak_remembered r = {
            .label = talloc_strdup(m, u->label),
            .target = cmd->target ? talloc_strdup(m, cmd->target) : NULL,
            .cmd = talloc_strdup(m, cmd->cmd),
        };
        m_option_copy(&objs, &r.args, &u->args);
        MP_TARRAY_APPEND(m, m->items, m->num_items, r);
        i = m->num_items - 1;
    }
    talloc_free(m->items[i].arg);
    m->items[i].arg = talloc_strdup(m, cmd->arg);
}

/* MAK_AF_COMMAND_ARGS_PATCH_V2 ─── at the end of a filter list update: the
 * commands of a filter the list dropped go, and the filters it built (add)
 * get theirs, before their graph starts. */
static void mak_memory_update(struct chain *p, struct mp_user_filter **add,
                              int num_add)
{
    struct mak_chain_memory *m = p->mak_memory;
    if (!m)
        return;
    for (int n = m->num_items - 1; n >= 0; n--) {
        bool used = false;
        for (int i = 0; i < p->num_user_filters; i++)
            used |= mak_memory_belongs(&m->items[n], p->user_filters[i]);
        if (!used)
            mak_memory_remove(m, n);
    }
    for (int i = 0; i < num_add; i++) {
        struct mp_user_filter *u = add[i];
        for (int n = 0; n < m->num_items; n++) {
            struct mak_remembered *r = &m->items[n];
            if (!mak_memory_belongs(r, u))
                continue;
            struct mp_filter_command cmd = {
                .type = MP_FILTER_COMMAND_TEXT,
                .target = r->target,
                .cmd = r->cmd,
                .arg = r->arg,
                .mak_replay = true,
            };
            if (mp_filter_command(u->f, &cmd)) {
                MP_VERBOSE(p, "%s: %s=%s set again\n", u->label, r->cmd, r->arg);
                continue;
            }
            MP_WARN(p, "%s: %s=%s is refused by the new filter: dropped\n",
                    u->label, r->cmd, r->arg);
            mak_memory_remove(m, n--);
        }
    }
}

