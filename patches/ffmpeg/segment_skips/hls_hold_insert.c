/* MAK_SEGMENT_SKIPS_V3: with mak_network_hold, keeps the error of what the
 * network lost for hls_read_packet() to hand on. */
static int mak_hold(struct playlist *v, HLSContext *c, int *err, int open)
{
    if (!c->mak_network_hold || !mak_segment_held(*err, open))
        return 0;
    if (*err == AVERROR_EOF)
        *err = AVERROR(ECONNRESET);
    v->mak_network_error = *err;
    v->mak_error_told    = 0;
    return 1;
}

/* MAK_SEGMENT_SKIPS_V3: raw audio (ADTS, MP3, AC-3) with no ID3 timestamp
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

/* MAK_SEGMENT_SKIPS_V3: called at the first data of a segment, once every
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

