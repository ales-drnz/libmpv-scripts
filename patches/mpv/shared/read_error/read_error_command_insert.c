/* MAK_READ_ERROR_PATCH_V5 ─── read-only flag: the reading of the current
 * file stopped on a read error (a connection that dropped, a server that
 * closed before the length it announced) and not at the file's real end.
 * It turns yes when the demuxer stops reading, ahead of eof-reached. A
 * seek after it tries the read again: back to no when the reading resumes,
 * yes again when it fails again. Unavailable without a file.
 * MPV_EVENT_END_FILE carries the same value in mak_read_error. */
static int mp_property_demuxer_read_error(void *ctx, struct m_property *prop,
                                          int action, void *arg)
{
    MPContext *mpctx = ctx;
    if (!mpctx->demuxer)
        return M_PROPERTY_UNAVAILABLE;

    struct demux_reader_state s;
    demux_get_reader_state(mpctx->demuxer, &s);

    return m_property_bool_ro(action, arg, s.mak_read_error);
}

/* MAK_READ_ERROR_PATCH_V5 ─── read-only int64: the segments of an HLS or
 * DASH stream that were lost to an error since the file was opened, in
 * whole (the segment did not open and was skipped) or in part (its reading
 * ended on a read error). 0 for every other format, and always 0 with an
 * FFmpeg without patch_ffmpeg_segment_skips.py. Unavailable without a file.
 * MPV_EVENT_END_FILE carries the same value in mak_skipped_segments. */
static int mp_property_demuxer_skipped_segments(void *ctx,
                                                struct m_property *prop,
                                                int action, void *arg)
{
    MPContext *mpctx = ctx;
    if (!mpctx->demuxer)
        return M_PROPERTY_UNAVAILABLE;

    struct demux_reader_state s;
    demux_get_reader_state(mpctx->demuxer, &s);

    return m_property_int64_ro(action, arg, s.mak_skipped_segments);
}


/* MAK_READ_ERROR_PATCH_V5 ─── read-only int64: how many mak_ fields
 * MPV_EVENT_END_FILE carries, 7 (mak_read_error, mak_skipped_segments,
 * mak_duration, mak_position, mak_open_cause, mak_open_error,
 * mak_open_retry_after; 4 up to libmpv-r29). A client reads a field only when its
 * number is within this one; a libmpv without the property has 2 (r20:
 * the first two, with demuxer-read-error) or none. Available without a
 * file. */
static int mp_property_mak_end_file_fields(void *ctx, struct m_property *prop,
                                           int action, void *arg)
{
    return m_property_int64_ro(action, arg, 7);
}
