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

static int mak_refused(struct representation *v, DASHContext *c, int init, int *err)
{
    int more = v->cur_seq_no < v->last_seq_no;

    if (!c->mak_network_hold || c->is_live)
        return 0;
    return mak_segment_refused(v->parent, &v->mak, mak_last(v), init ? -1 : more,
                               &c->mak_may_skip, &v->cur_seq_no, &c->skipped_segments,
                               err, c->interrupt_callback);
}

/* The same for its init section. */
static int mak_init_refused(struct representation *v, DASHContext *c, int *err)
{
    if (!c->mak_network_hold || !c->is_live)
        return mak_refused(v, c, 1, err);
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

/* MAK_SEGMENT_SKIPS_V5: a fragment opened. The time of the file starts where
 * the manifest does, before the first one that is read. */
static void mak_opened(struct representation *v, DASHContext *c)
{
    int64_t skipped = v->cur_seq_no - v->first_seq_no;

    mak_segment_found(v->parent, &v->mak, v->cur_seq_no, &c->mak_may_skip, &c->skipped_segments);
    if (!v->mak.begun && !c->is_live && skipped > 0 && v->fragment_timescale > 0)
        v->mak_before = av_rescale(v->n_timelines ?
                                   get_segment_start_time_based_on_timeline(v, v->cur_seq_no) -
                                   get_segment_start_time_based_on_timeline(v, v->first_seq_no) :
                                   skipped * v->fragment_duration,
                                   AV_TIME_BASE, v->fragment_timescale);
    v->mak.begun = 1;
    v->mak.asked = 0;
}

/* MAK_SEGMENT_SKIPS_V5: libavformat takes the first packet for the start. */
static void mak_start_time(AVFormatContext *s, struct representation *v, const AVPacket *pkt)
{
    AVStream *st = s->streams[pkt->stream_index];

    if (v->mak_before && st->start_time == AV_NOPTS_VALUE && pkt->pts != AV_NOPTS_VALUE)
        st->start_time = pkt->pts - av_rescale_q(v->mak_before, AV_TIME_BASE_Q, st->time_base);
}
