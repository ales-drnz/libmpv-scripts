/* MAK_SEGMENT_SKIPS_V5: the packet pls->pkt is the first one of the segment of
 * m: where that starts. The clock goes on from the segment before it, past the
 * ones in between: the list tells how long they are. After a seek it starts
 * where the segment did when it was read, or at mak_base. */
static void mak_start_segment(struct playlist *pls, const struct mak_mark *m)
{
    AVPacket *pkt = pls->pkt;
    AVStream *st = pls->main_streams[0];
    int64_t i = m->seq - pls->start_seq_no;
    struct segment *seg = i >= 0 && i < pls->n_segments ? pls->segments[i] : NULL;
    int64_t ts, now, passed = m->passed;

    if (pls->is_id3_timestamped)
        now = pls->id3_mpegts_timestamp == AV_NOPTS_VALUE || pls->id3_offset < 0 ? AV_NOPTS_VALUE :
              pls->id3_mpegts_timestamp + av_rescale_q(pls->id3_offset, pls->ctx->streams[0]->time_base,
                                                       MPEG_TIME_BASE_Q);
    else
        now = pkt->dts == AV_NOPTS_VALUE ? mak_get_clock(pls) : pkt->dts + pls->mak_shift;

    ts = now;
    if (pls->is_id3_timestamped && m->id3 != AV_NOPTS_VALUE) {
        ts = m->id3;
        passed = 0;
    } else if (pls->mak_base != AV_NOPTS_VALUE) {
        ts = pls->mak_base;
        if (seg && seg->mak_start != AV_NOPTS_VALUE) {
            ts = seg->mak_start;
            passed = 0;
        }
    } else if (m->cut && pls->mak_start != AV_NOPTS_VALUE) {
        ts = FFMAX(now, pls->mak_start + av_rescale_q(m->cut, AV_TIME_BASE_Q, st->time_base));
    }
    if (ts != AV_NOPTS_VALUE)
        ts += av_rescale_q(passed, AV_TIME_BASE_Q, st->time_base);

    if (ts != now) {
        if (pls->is_id3_timestamped) {
            pls->id3_mpegts_timestamp = ts;
            pls->id3_offset = 0;
        } else if (pkt->dts == AV_NOPTS_VALUE) {
            ffstream(st)->cur_dts = ts;
        } else {
            pls->mak_shift = ts - pkt->dts;
        }
    }
    pls->mak_base = AV_NOPTS_VALUE;
    pls->mak_start = ts;
    pls->mak_start_seq = m->seq;
    if (seg)
        seg->mak_start = ts;
}

/* MAK_SEGMENT_SKIPS_V5: gives raw audio the time of its segment. */
static void mak_place(struct playlist *pls)
{
    AVPacket *pkt = pls->pkt;
    struct mak_mark m;

    if (pkt->stream_index)
        return;
    while (pls->mak_marks && av_fifo_peek(pls->mak_marks, &m, 1, 0) >= 0 && m.pos <= pkt->pos) {
        av_fifo_drain2(pls->mak_marks, 1);
        if (pls->n_main_streams && mak_packed(pls))
            mak_start_segment(pls, &m);
    }
    if (pls->mak_shift && pkt->dts != AV_NOPTS_VALUE)
        pkt->pts = pkt->dts += pls->mak_shift;
}

/* MAK_SEGMENT_SKIPS_V5: the time of the first packet. Raw audio that only the
 * caller counts has none here. */
static int64_t mak_first_dts(struct playlist *pls)
{
    int64_t dts = pls->pkt->dts;
    return dts == AV_NOPTS_VALUE && pls->mak_before && mak_raw_audio(pls) ? mak_get_clock(pls) : dts;
}

/* MAK_SEGMENT_SKIPS_V5: the input starts over, and its first segment is at
 * base (in the time base of the stream). Counted from zero, its packets would
 * be taken for ones before the target of a seek. Returns the duration of what
 * was passed over before the segments whose packets did not come out. */
static int64_t mak_start_over(struct playlist *pls, int64_t base)
{
    struct mak_mark m;
    int64_t passed = pls->mak_passed;

    while (pls->mak_marks && av_fifo_read(pls->mak_marks, &m, 1) >= 0)
        passed += m.passed;
    pls->mak_passed = pls->mak_cut = 0;
    pls->mak_base = base;
    return passed;
}

/* MAK_SEGMENT_SKIPS_V5: after a seek to a segment that the playlist has at est
 * (AV_TIME_BASE). */
static void mak_seek_clock(struct playlist *pls, int64_t est)
{
    if (est != AV_NOPTS_VALUE && pls->n_main_streams)
        est = av_rescale_q(est, AV_TIME_BASE_Q, pls->main_streams[0]->time_base);
    mak_start_over(pls, est);
}

/* MAK_SEGMENT_SKIPS_V5: a live playlist cannot seek: after an error of the
 * network, reads the playlist and the segment that failed again, from its
 * start. The caller drops what it already has of it. A segment that left the
 * playlist in the meantime is skipped as for a client that fell behind. */
static void mak_read_again(struct playlist *pls)
{
    AVIOContext *const pb = &pls->pb.pub;

    ff_format_io_close(pls->parent, &pls->input);
    pls->input_read_done = 0;
    ff_format_io_close(pls->parent, &pls->input_next);
    pls->input_next_requested = 0;
    pb->eof_reached = 0;
    pb->error = 0;
    pls->mak.error = pls->mak.told = pls->mak.asked = 0;
    /* With an init section also a segment that never opened: the mov demuxer
     * that met the end looks for a fragment again only from position 0. */
    if (!pls->mak_seg_given && !pls->n_init_sections) {
        /* A seek refused in between flushed the streams of the caller. */
        pls->mak_base = pls->mak_clock;
        return;
    }
    pls->mak_seg_given = 0;
    pb->buf_end = pb->buf_ptr = pb->buffer;
    pb->pos = 0;
    pls->cur_init_section = NULL;
    pls->mak_passed = mak_start_over(pls, pls->mak_start_seq == pls->cur_seq_no ? pls->mak_start : pls->mak_clock);
    if (pls->ctx)
        ff_read_frame_flush(pls->ctx);
}

