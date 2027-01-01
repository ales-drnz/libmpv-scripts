
/* MAK_NETWORK_HOLD_PATCH_V4 ─── tries the read again after a read error,
 * from the end of the cache, while the playback goes on from the cache or
 * waits for it: the low level demuxer seeks to the end of the cached
 * range, as a seek of the reader into that range does (execute_cache_seek),
 * and execute_seek arms the stream to open the protocol again
 * (patch_read_error.py) and ends the wait (mak_stalled). The reader does
 * not move: no seek of the player, no gap, the decoder untouched. The
 * packets read again up to the last one the reader has are skipped
 * (refreshing). Returns false, and does nothing, when the reading did not
 * stop on a read error, a seek is already queued, an attempt before it has
 * not given a packet or failed yet (mak_retrying), or the cached range has
 * no known end (nothing read yet, or no seekable cache): the client seeks
 * the player instead.
 *
 * With skip the reading goes on after the segment of HLS or DASH whose
 * refusal stopped it (AVERROR_MAK_SOURCE_GONE), and it is refused in any other
 * state. Then it works with nothing read yet too, going where the last seek
 * went: that is what a file opened at a place has whose segment is missing. */
bool mak_demux_read_retry(struct demuxer *demuxer, bool skip)
{
    struct demux_internal *in = demuxer->in;
    mp_assert(demuxer == in->d_user);

    mp_mutex_lock(&in->lock);
    struct demux_cached_range *range = in->current_range;
    bool has_end = range && range->seek_end != MP_NOPTS_VALUE;
    bool ok = in->mak_read_error && !in->seeking && !in->mak_retrying && range &&
              range->mak_read_error && (has_end || skip);
    if (skip)
        ok = ok && in->mak_hold && in->mak_read_err == AVERROR_MAK_SOURCE_GONE;
    if (ok) {
        in->seeking = in->mak_retrying = true;
        in->mak_resume = has_end;
        in->mak_skip = skip;
        if (has_end) {
            in->seek_flags = SEEK_HR;
            in->seek_pts = range->seek_end - 1.0;
        } else if (!in->low_level_seeks) {
            in->seek_flags = 0;
            in->seek_pts = in->d_thread->start_time;
        }
        for (int n = 0; n < in->num_streams; n++) {
            struct demux_stream *ds = in->streams[n]->ds;
            ds->refreshing = ds->selected && (has_end || ds->queue->tail);
        }
        in->reading = true;
        MP_VERBOSE(in, "trying the read again from the end of the cache%s\n",
                   skip ? ", without the segment refused" : "");
        mp_cond_signal(&in->wakeup);
    }
    mp_mutex_unlock(&in->lock);
    return ok;
}

/* MAK_NETWORK_HOLD_PATCH_V4 ─── network-hold for this demuxer: a read error
 * short of the end waits (read_packet) instead of ending the file. Turned
 * off while it waits, the next read fails with the error at once (the
 * stream fails every read until a seek) and ends the file as without. */
void mak_demux_set_network_hold(struct demuxer *demuxer, bool hold)
{
    struct demux_internal *in = demuxer->in;

    mp_mutex_lock(&in->lock);
    in->mak_hold = hold;
    if (!hold)
        in->mak_feed_whole = false;
    if (!hold && in->mak_stalled) {
        in->mak_stalled = false;
        in->reading = true;
        mp_cond_signal(&in->wakeup);
    }
    mp_mutex_unlock(&in->lock);
}

/* MAK_NETWORK_HOLD_PATCH_V4 ─── the seconds of sound that were read and that
 * the decoder has not taken, or -1 when that is not known: nobody reads yet (a
 * file opened ahead). None when nothing was read since a seek: who made it
 * hears nothing until then. For the thread that reads, which does not hold the
 * lock meanwhile. */
double mak_demux_left(struct demuxer *demuxer)
{
    struct demux_internal *in = demuxer->in;
    double left = -1;

    mp_mutex_lock(&in->lock);
    for (int n = 0; n < in->num_streams; n++) {
        struct demux_stream *ds = in->streams[n]->ds;
        double end = ds->queue->last_ts;
        if (ds->type != STREAM_AUDIO || !ds->selected)
            continue;
        if (end == MP_NOPTS_VALUE)
            left = MPMAX(left, 0);
        else if (ds->base_ts != MP_NOPTS_VALUE && ds->base_ts <= end)
            left = MPMAX(left, end - ds->base_ts);
    }
    mp_mutex_unlock(&in->lock);
    return left;
}

/* MAK_NETWORK_HOLD_PATCH_V4 ─── whether somebody will try again a reading that
 * stopped, for the analysis, which ends where nobody will (mak_no_more). */
void mak_demux_set_attended(struct demuxer *demuxer, bool attended)
{
    struct demux_internal *in = demuxer->in;

    mp_mutex_lock(&in->lock);
    in->mak_attended = attended;
    @FEED@
    mp_mutex_unlock(&in->lock);
}
