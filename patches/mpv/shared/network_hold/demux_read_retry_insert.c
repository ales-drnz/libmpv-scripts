
/* MAK_NETWORK_HOLD_PATCH_V1 ─── tries the read again after a read error,
 * from the end of the cache, while the playback goes on from the cache:
 * the low level demuxer seeks to the end of the cached range, as a seek of
 * the reader into that range does (execute_cache_seek), and execute_seek
 * arms the stream to open the protocol again (patch_read_error.py). The
 * reader does not move: no seek of the player, no gap. The packets read
 * again past the old end are skipped until new ones come (refreshing).
 * Returns false, and does nothing, when the reading did not stop on a read
 * error, a seek is already queued, or the cached range has no known end
 * (no seekable cache): the client seeks the player there instead. */
bool mak_demux_read_retry(struct demuxer *demuxer)
{
    struct demux_internal *in = demuxer->in;
    mp_assert(demuxer == in->d_user);

    mp_mutex_lock(&in->lock);
    struct demux_cached_range *range = in->current_range;
    bool ok = in->mak_read_error && !in->seeking && range &&
              range->mak_read_error && range->seek_end != MP_NOPTS_VALUE;
    if (ok) {
        in->seeking = true;
        in->seek_flags = SEEK_HR;
        in->seek_pts = range->seek_end - 1.0;
        for (int n = 0; n < in->num_streams; n++) {
            struct demux_stream *ds = in->streams[n]->ds;
            ds->refreshing = ds->selected;
        }
        in->reading = true;
        MP_VERBOSE(in, "trying the read again from the end of the cache\n");
        mp_cond_signal(&in->wakeup);
    }
    mp_mutex_unlock(&in->lock);
    return ok;
}
