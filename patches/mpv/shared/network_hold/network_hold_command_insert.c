/* MAK_NETWORK_HOLD_PATCH_V4 ─── read-write flag, no by default: a network
 * error holds the entry instead of moving to the next one.
 *   - A read error short of the end of the file (demuxer-read-error) stops
 *     the reading, which waits, the streams not at their end: the cache
 *     plays out, the decoder keeps its state, and the player then waits
 *     for the cache (paused-for-cache, network-held yes), whatever the
 *     playlist after it, the keep-open, loop-file and gapless options: no
 *     END_FILE, no prefetch of the next entry. demuxer-read-retry reads on
 *     from the end of the cache, a seek reads from where it seeks.
 *   - A file that failed to open for the network, a block or the server
 *     (mak_open_cause 1, 3 or 4 of END_FILE) ends with its END_FILE as
 *     before, and the player goes idle with the playlist kept and no
 *     current entry, as after stop keep-playlist, instead of opening the
 *     next one. playlist-play-index opens it again.
 * The content (a missing file, a 404, an unknown format) moves on as
 * before. The demuxer of the current file learns a change at once, one
 * being opened when it opened. */
static int mp_property_network_hold(void *ctx, struct m_property *prop,
                                    int action, void *arg)
{
    MPContext *mpctx = ctx;
    switch (action) {
    case M_PROPERTY_GET_TYPE:
        *(struct m_option *)arg = (struct m_option){.type = CONF_TYPE_FLAG};
        return M_PROPERTY_OK;
    case M_PROPERTY_GET:
        *(int *)arg = mpctx->mak_network_hold;
        return M_PROPERTY_OK;
    case M_PROPERTY_SET:
        mpctx->mak_network_hold = *(int *)arg != 0;
        // An open in course (a prefetch) took the flag when it started: it
        // is not used with the old one, as after a change of the demuxer
        // options, and the next entry opens again.
        if (mpctx->open_active && mpctx->mak_open_hold != mpctx->mak_network_hold)
            mpctx->demuxer_changed = true;
        if (mpctx->demuxer)
            mak_demux_set_network_hold(mpctx->demuxer, mpctx->mak_network_hold);
        mp_wakeup_core(mpctx);
        return M_PROPERTY_OK;
    }
    return M_PROPERTY_NOT_IMPLEMENTED;
}

/* MAK_NETWORK_HOLD_PATCH_V4 ─── read-only flag, observable: the reading
 * of the current file waits on a read error (network-hold) and the
 * playback reached the end of what was read. A retry or a seek that reads
 * again, a new file or a stop sets it to no. */
static int mp_property_network_held(void *ctx, struct m_property *prop,
                                    int action, void *arg)
{
    MPContext *mpctx = ctx;
    return m_property_bool_ro(action, arg, mpctx->mak_network_held);
}

/* MAK_NETWORK_HOLD_PATCH_V4 ─── read-write flag, no when a file starts: a
 * client sets it in the on_load hook when it could not learn the URL to
 * open (its server did not answer). An open that then fails for the content
 * (mak_open_cause 2 of END_FILE) counts as the network (1), and
 * network-hold holds it. */
static int mp_property_network_unresolved(void *ctx, struct m_property *prop,
                                          int action, void *arg)
{
    MPContext *mpctx = ctx;
    switch (action) {
    case M_PROPERTY_GET_TYPE:
        *(struct m_option *)arg = (struct m_option){.type = CONF_TYPE_FLAG};
        return M_PROPERTY_OK;
    case M_PROPERTY_GET:
        *(int *)arg = mpctx->mak_unresolved;
        return M_PROPERTY_OK;
    case M_PROPERTY_SET:
        mpctx->mak_unresolved = *(int *)arg != 0;
        return M_PROPERTY_OK;
    }
    return M_PROPERTY_NOT_IMPLEMENTED;
}

/* MAK_NETWORK_HOLD_PATCH_V4 ─── read-write flag: setting it to yes tries
 * the read of the current file again from the end of its cache, with no
 * seek of the player, while the cache still plays or once network-held:
 * the decoder goes on with the next packet. It fails (error) when the
 * reading did not stop on a read error, a retry is already under way, or
 * nothing was read to resume from (seek the player instead). Without
 * network-hold it fails too once the audio decoder reached the end of what
 * was read: the new packets would not wake it. Reads yes until the attempt
 * gave a packet or failed (another one is refused meanwhile), then no;
 * the change is not notified. Unavailable without a file.
 *
 * demuxer-read-skip (priv set) is the same for a segment of HLS or DASH that
 * the server refuses (demuxer-read-cause gone): the reading goes on after
 * it, and demuxer-skipped-segments counts it. It fails in any other state,
 * and for a file without segments. */
static int mp_property_demuxer_read_retry(void *ctx, struct m_property *prop,
                                          int action, void *arg)
{
    MPContext *mpctx = ctx;
    if (!mpctx->demuxer)
        return M_PROPERTY_UNAVAILABLE;
    switch (action) {
    case M_PROPERTY_GET_TYPE:
        *(struct m_option *)arg = (struct m_option){.type = CONF_TYPE_FLAG};
        return M_PROPERTY_OK;
    case M_PROPERTY_GET: {
        struct demux_reader_state s;
        demux_get_reader_state(mpctx->demuxer, &s);
        *(int *)arg = s.mak_retrying;
        return M_PROPERTY_OK;
    }
    case M_PROPERTY_SET:
        if (!*(int *)arg)
            return M_PROPERTY_OK;
        if (mpctx->audio_status >= STATUS_DRAINING)
            return M_PROPERTY_ERROR;
        if (!mak_demux_read_retry(mpctx->demuxer, prop->priv))
            return M_PROPERTY_ERROR;
        mp_wakeup_core(mpctx);
        return M_PROPERTY_OK;
    }
    return M_PROPERTY_NOT_IMPLEMENTED;
}


/* MAK_NETWORK_HOLD_PATCH_V4 ─── read-only string: why the reading of the
 * current file stopped on a read error (demuxer-read-error yes), with the
 * names of the open causes: "network" (no answer, a connection reset or
 * timed out), "server" (5xx), "blocked" (401, 403: a signed URL that
 * expired, a login refused), "content" (data the demuxer could not parse) or,
 * with network-hold, "gone": the server no longer has what it was serving (a
 * file whose resume gets 400, 404 or 410, a segment of HLS or DASH refused
 * again and again), which only another source, or demuxer-read-skip, gets
 * past. network-hold ends the file on the content, as before, and holds it on
 * the others; the change of the cause while it waits is notified. Unavailable
 * without a file or a read error. Read it when demuxer-read-error or
 * network-held turns yes. */
static int mp_property_demuxer_read_cause(void *ctx, struct m_property *prop,
                                          int action, void *arg)
{
    MPContext *mpctx = ctx;
    if (!mpctx->demuxer)
        return M_PROPERTY_UNAVAILABLE;
    struct demux_reader_state s;
    demux_get_reader_state(mpctx->demuxer, &s);
    static const char *const names[] = {
        [1] = "network", [2] = "content", [3] = "blocked", [4] = "server",
        [5] = "gone",
    };
    if (!s.mak_read_error || s.mak_read_cause < 1 || s.mak_read_cause > 5)
        return M_PROPERTY_UNAVAILABLE;
    return m_property_strdup_ro(action, arg, names[s.mak_read_cause]);
}

/* MAK_NETWORK_HOLD_PATCH_V4 ─── read-only double: the seconds the
 * Retry-After of the reply that failed the read asked for (a 503 or a 429
 * of a server that is busy), 0 when it asked for none or with an FFmpeg
 * without patch_ffmpeg_http_read_errors.py V4. A client waits that long
 * before it tries the read again. Unavailable without a file. */
static int mp_property_demuxer_retry_after(void *ctx, struct m_property *prop,
                                           int action, void *arg)
{
    MPContext *mpctx = ctx;
    if (!mpctx->demuxer)
        return M_PROPERTY_UNAVAILABLE;
    struct demux_reader_state s;
    demux_get_reader_state(mpctx->demuxer, &s);
    return m_property_double_ro(action, arg,
                                s.mak_read_error ? s.mak_retry_after : 0);
}
