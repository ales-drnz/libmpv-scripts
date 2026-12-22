/* MAK_SEGMENT_SKIPS_V3: after a seek, sets the clock of raw audio to the
 * start of the segment it reads next: where that started when it was read,
 * else est (AV_TIME_BASE), the durations of the playlist. Counted from zero,
 * its packets would be taken for ones before the target of the seek. */
static void mak_seek_clock(struct playlist *pls, int64_t est)
{
    struct segment *seg = pls->cur_seq_no >= pls->start_seq_no ? current_segment(pls) : NULL;

    pls->mak_rewind = 0;
    if (!mak_raw_audio(pls))
        return;
    if (seg && seg->mak_start != AV_NOPTS_VALUE)
        mak_set_clock(pls, seg->mak_start);
    else if (est != AV_NOPTS_VALUE)
        mak_set_clock(pls, av_rescale_q(est, AV_TIME_BASE_Q, pls->main_streams[0]->time_base));
}

/* MAK_SEGMENT_SKIPS_V3: a live playlist cannot seek: after an error of the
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
    pls->mak_network_error = 0;
    pls->mak_error_told = 0;
    /* With an init section also a segment that never opened: the mov demuxer
     * that met the end looks for a fragment again only from position 0. */
    if (!pls->mak_seg_given && !pls->n_init_sections) {
        /* A seek refused in between flushed the streams of the caller. */
        if (mak_raw_audio(pls) && pls->mak_clock != AV_NOPTS_VALUE)
            mak_set_clock(pls, pls->mak_clock);
        return;
    }
    pls->mak_seg_given = 0;
    pb->buf_end = pb->buf_ptr = pb->buffer;
    pb->pos = 0;
    pls->cur_init_section = NULL;
    pls->mak_rewind = 1;
    if (pls->ctx)
        ff_read_frame_flush(pls->ctx);
}

