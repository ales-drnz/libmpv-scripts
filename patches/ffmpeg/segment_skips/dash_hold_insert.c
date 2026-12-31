/* MAK_SEGMENT_SKIPS_V5: the rule of mak_segments.h for a representation. The
 * only fragment of a representation is no rounded count. */
static int mak_last(struct representation *v)
{
    return v->last_seq_no > v->first_seq_no && v->cur_seq_no >= v->last_seq_no;
}

static int mak_hold(struct representation *v, DASHContext *c, int *err, int open)
{
    return c->mak_network_hold &&
           mak_segment_hold(&v->mak, !c->is_live && !mak_last(v), v->cur_seq_no, err, open);
}

static int mak_refused(struct representation *v, DASHContext *c, int *err)
{
    if (!c->mak_network_hold || c->is_live)
        return 0;
    return mak_segment_refused(v->parent, &v->mak, mak_last(v), &c->mak_may_skip,
                               &v->cur_seq_no, &c->skipped_segments, err,
                               c->interrupt_callback);
}

/* The same for its init section. */
static int mak_init_refused(struct representation *v, DASHContext *c, int *err)
{
    if (!c->mak_network_hold || !c->is_live)
        return mak_refused(v, c, err);
    return mak_needed_failed(v->parent, "init section", &v->mak, &v->mak.asked, err,
                             c->interrupt_callback);
}

/* Loads the manifest of v again. Returns less than 0 when that stops the
 * reading; without the hold no failure does, as upstream. */
static int mak_refresh(struct representation *v, DASHContext *c)
{
    int ret, asked = 0;

    do {
        ret = refresh_manifest(v->parent);
    } while (ret < 0 && c->mak_network_hold &&
             mak_needed_failed(v->parent, "manifest", &v->mak, &asked, &ret, c->interrupt_callback));
    return v->mak.error;
}
