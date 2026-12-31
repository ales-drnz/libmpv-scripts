/* MAK_SEGMENT_SKIPS_V5: raw audio (ADTS, MP3, AC-3) with no ID3 timestamp
 * has no time of its own: libavformat counts it from the first packet on, in
 * the stream of the caller, or in that of the subdemuxer once that knows the
 * duration of the packets, and from zero again after a seek. */
static int mak_raw_audio(struct playlist *pls)
{
    return pls->ctx && pls->ctx->nb_streams && pls->n_main_streams &&
           !pls->is_id3_timestamped &&
           av_match_name(pls->ctx->iformat->name, PACKED_AUDIO_FORMATS);
}

static int64_t mak_get_clock(struct playlist *pls)
{
    int64_t ts = ffstream(pls->main_streams[0])->cur_dts;
    return ts != AV_NOPTS_VALUE && is_relative(ts) ? ts - RELATIVE_TS_BASE : ts;
}

static void mak_set_clock(struct playlist *pls, int64_t ts)
{
    ffstream(pls->main_streams[0])->cur_dts = ts;
    ffstream(pls->ctx->streams[0])->cur_dts = ts;
}

/* MAK_SEGMENT_SKIPS_V5: segments are passed over: the clock of raw audio goes
 * on after them. */
static void mak_pass(struct playlist *pls, int64_t from)
{
    int64_t ts = mak_raw_audio(pls) ? mak_get_clock(pls) : AV_NOPTS_VALUE;

    if (ts == AV_NOPTS_VALUE)
        return;
    for (; from < pls->cur_seq_no; from++)
        ts += av_rescale_q(pls->segments[from - pls->start_seq_no]->duration,
                           AV_TIME_BASE_Q, pls->main_streams[0]->time_base);
    mak_set_clock(pls, ts);
}

/* MAK_SEGMENT_SKIPS_V5: the rule of mak_segments.h for a playlist. The last
 * segment of an EVENT playlist under way may be one that is not ready yet, and
 * the only one of a playlist is no rounded count. */
static int mak_live(struct playlist *v)
{
    return !v->finished && v->type != PLS_TYPE_EVENT;
}

static int mak_last(struct playlist *v)
{
    return v->finished && v->n_segments > 1 &&
           v->cur_seq_no == v->start_seq_no + v->n_segments - 1;
}

static int mak_hold(struct playlist *v, HLSContext *c, int *err, int open)
{
    return c->mak_network_hold &&
           mak_segment_hold(&v->mak, !mak_live(v) && !mak_last(v), v->cur_seq_no, err, open);
}

static int mak_refused(struct playlist *v, HLSContext *c, int *err)
{
    int64_t seq = v->cur_seq_no;
    int ret;

    if (!c->mak_network_hold || mak_live(v))
        return 0;
    ret = mak_segment_refused(v->parent, &v->mak, mak_last(v), &c->mak_may_skip,
                              &v->cur_seq_no, &c->skipped_segments, err,
                              c->interrupt_callback);
    mak_pass(v, seq);
    return ret;
}

/* The same for its init section. */
static int mak_init_refused(struct playlist *v, HLSContext *c, int *err)
{
    if (!c->mak_network_hold || !mak_live(v))
        return mak_refused(v, c, err);
    return mak_needed_failed(v->parent, "init section", &v->mak, &v->mak.asked, err,
                             c->interrupt_callback);
}

/* Loads the playlist again. */
static int mak_reload(struct playlist *v, HLSContext *c)
{
    int ret, asked = 0;

    do {
        ret = parse_playlist(c, v->url, v, NULL);
    } while (ret < 0 && c->mak_network_hold &&
             mak_needed_failed(v->parent, "playlist", &v->mak, &asked, &ret, c->interrupt_callback));
    return ret;
}

/* Whether the segment to open is passed over, for the next one: the playlist
 * says that it is not there, or the client chose to skip it. */
static int mak_skip(struct playlist *v)
{
    int64_t seq = v->cur_seq_no;

    if (current_segment(v)->mak_gap)
        v->cur_seq_no++;
    else if (!mak_segment_skip(v->parent, &v->mak, &v->cur_seq_no))
        return 0;
    mak_pass(v, seq);
    return 1;
}

/* Whether to ask for the next segment while the one before it is read: not
 * again when the server answered with an error, nor when it is to be passed
 * over. */
static int mak_ahead(struct playlist *v, struct segment *next)
{
    return next && !next->mak_gap && v->mak.ahead != v->cur_seq_no + 1 &&
           !mak_segment_skips(&v->mak, v->cur_seq_no + 1);
}

/* It failed with err; a refusal is the first of its four requests. */
static void mak_ahead_failed(struct playlist *v, HLSContext *c, int err)
{
    if (!mak_segment_retry(c->mak_network_hold, err))
        v->mak.ahead = v->cur_seq_no + 1;
    v->mak.asked = c->mak_network_hold && !mak_live(v) &&
                   mak_segment_class(err, 1) == MAK_SEGMENT_REFUSED;
}

/* MAK_SEGMENT_SKIPS_V5: called at the first data of a segment, once every
 * packet before it was handed out: keeps where the segment starts, or puts
 * the clock back there when it is read again. */
static void mak_mark_start(struct playlist *v, struct segment *seg)
{
    if (!mak_raw_audio(v))
        return;
    if (v->mak_rewind && v->mak_start_seq == v->cur_seq_no && v->mak_start != AV_NOPTS_VALUE)
        mak_set_clock(v, v->mak_start);
    v->mak_rewind = 0;
    seg->mak_start = v->mak_start = mak_get_clock(v);
    v->mak_start_seq = v->cur_seq_no;
}

