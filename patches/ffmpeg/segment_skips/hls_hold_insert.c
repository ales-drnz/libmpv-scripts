/* MAK_SEGMENT_SKIPS_V5: the packets of raw audio (ADTS, MP3, AC-3) have no time
 * of their own. An ID3 tag can give that of their segment; without one
 * libavformat counts it from the first packet on, in the stream of the caller,
 * or in that of the sub-demuxer where that knows the duration of the packets,
 * and from zero again after a seek.
 * The time is that of a segment, and the sub-demuxer reads segments ahead of
 * the packets it hands out (to probe). So what is known of a segment when it
 * is read waits, with its place in the stream, for the first packet of it. */
struct mak_mark {
    int64_t pos;    /* where its data starts, in the input of the sub-demuxer */
    int64_t seq;
    int64_t passed; /* the duration of the segments passed over before it */
    int64_t cut;    /* that of the one before it, if its rest was lost, or 0 */
    int64_t id3;    /* the time that its tag gives (MPEG), or AV_NOPTS_VALUE */
};

static int mak_packed(struct playlist *pls)
{
    return av_match_name(pls->ctx->iformat->name, PACKED_AUDIO_FORMATS);
}

/* Raw audio whose time libavformat counts. */
static int mak_raw_audio(struct playlist *pls)
{
    return pls->ctx && pls->ctx->nb_streams && pls->n_main_streams &&
           !pls->is_id3_timestamped && mak_packed(pls);
}

/* The time of the packet after the last one the caller got. */
static int64_t mak_get_clock(struct playlist *pls)
{
    int64_t ts = ffstream(pls->main_streams[0])->cur_dts;
    return ts != AV_NOPTS_VALUE && is_relative(ts) ? ts - RELATIVE_TS_BASE : ts;
}

static void mak_pass(struct playlist *pls, int64_t from)
{
    for (; from < pls->cur_seq_no; from++)
        pls->mak_passed += pls->segments[from - pls->start_seq_no]->duration;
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

static int mak_refused(struct playlist *v, HLSContext *c, int init, int *err)
{
    int more = v->cur_seq_no < v->start_seq_no + v->n_segments - 1;
    int64_t seq = v->cur_seq_no;
    int ret;

    if (!c->mak_network_hold || mak_live(v))
        return 0;
    /* Another variant plays, or the one before this was waited for. */
    if (!v->mak.begun && (c->mak_plays || c->mak_left_out))
        v->mak.asked = MAK_ASKS;
    ret = mak_segment_refused(v->parent, &v->mak, mak_last(v), init ? -1 : more,
                              &c->mak_may_skip, &v->cur_seq_no, &c->skipped_segments,
                              err, c->interrupt_callback);
    mak_pass(v, seq);
    return ret;
}

/* The same for its init section. */
static int mak_init_refused(struct playlist *v, HLSContext *c, int *err)
{
    if (!c->mak_network_hold || !mak_live(v))
        return mak_refused(v, c, 1, err);
    return mak_needed_failed(v->parent, "init section", &v->mak, &v->mak.asked, err,
                             c->interrupt_callback);
}

/* A playlist failed to open with err. When the server answered so, the stream
 * opens without it, if another one has audio (mak_plays); when the network did
 * not work, the open fails and the client tries again. */
static int mak_leave_out(struct playlist *v, HLSContext *c, int err)
{
    if (!c->mak_network_hold || !mak_segment_answered(v->mak.error, c->mak_may_open))
        return 0;
    av_log(c->ctx, AV_LOG_WARNING, "Playlist %d does not open, left out: %s\n",
           v->index, av_err2str(v->mak.error));
    v->mak.error = 0;  /* or a seek would take the permission to skip for it */
    ff_format_io_close(c->ctx, &v->input);
    v->input_read_done = 0;
    ff_format_io_close(c->ctx, &v->input_next);
    v->input_next_requested = 0;
    v->broken = 1;
    v->needed = 0;
    if (!c->mak_left_out)
        c->mak_left_out = err;
    return 1;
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
static int mak_skip(struct playlist *v, HLSContext *c)
{
    int64_t seq = v->cur_seq_no;

    if (current_segment(v)->mak_gap) {
        v->cur_seq_no++;
        c->gap_segments++;
    } else if (!mak_segment_skip(v->parent, &v->mak, &v->cur_seq_no)) {
        return 0;
    }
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

/* MAK_SEGMENT_SKIPS_V5: a segment opened. The time of the file starts where
 * the list does, before the first one that is read. */
static void mak_opened(struct playlist *v, HLSContext *c)
{
    mak_segment_found(v->parent, &v->mak, v->cur_seq_no, &c->mak_may_skip, &c->skipped_segments);
    if (!v->mak.begun) {
        v->mak_passed = 0;
        if (!mak_live(v))
            mak_pass(v, v->start_seq_no);
        v->mak_before = v->mak_passed;
        v->mak_passed = 0;
    }
    v->mak.begun = 1;
    v->mak.asked = 0;
}

/* MAK_SEGMENT_SKIPS_V5: called with the first data of a segment. */
static void mak_mark_start(struct playlist *v)
{
    struct mak_mark m = { v->pb.pub.pos, v->cur_seq_no, v->mak_passed, v->mak_cut, v->mak_id3 };

    v->mak_passed = v->mak_cut = 0;
    v->mak_id3 = AV_NOPTS_VALUE;
    if (v->ctx->iformat && !mak_packed(v))
        return;
    if (!v->mak_marks)
        v->mak_marks = av_fifo_alloc2(4, sizeof(m), AV_FIFO_FLAG_AUTO_GROW);
    if (v->mak_marks)
        av_fifo_write(v->mak_marks, &m, 1);
}

