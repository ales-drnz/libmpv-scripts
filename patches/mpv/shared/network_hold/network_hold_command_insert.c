/* MAK_NETWORK_HOLD_PATCH_V1 ─── read-write flag, no by default: a network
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

/* MAK_NETWORK_HOLD_PATCH_V1 ─── read-only flag, observable: the reading
 * of the current file waits on a read error (network-hold) and the
 * playback reached the end of what was read. A retry or a seek that reads
 * again, a new file or a stop sets it to no. */
static int mp_property_network_held(void *ctx, struct m_property *prop,
                                    int action, void *arg)
{
    MPContext *mpctx = ctx;
    return m_property_bool_ro(action, arg, mpctx->mak_network_held);
}

/* MAK_NETWORK_HOLD_PATCH_V1 ─── write-only flag: setting it to yes tries
 * the read of the current file again from the end of its cache, with no
 * seek of the player, while the cache still plays or once network-held:
 * the decoder goes on with the next packet. It fails (error) when the
 * reading did not stop on a read error, a retry is already under way, or
 * nothing was read to resume from (seek the player instead). Without
 * network-hold it fails too once the audio decoder reached the end of what
 * was read: the new packets would not wake it. Reads no. Unavailable
 * without a file. */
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
    case M_PROPERTY_GET:
        *(int *)arg = 0;
        return M_PROPERTY_OK;
    case M_PROPERTY_SET:
        if (!*(int *)arg)
            return M_PROPERTY_OK;
        if (mpctx->audio_status >= STATUS_DRAINING)
            return M_PROPERTY_ERROR;
        if (!mak_demux_read_retry(mpctx->demuxer))
            return M_PROPERTY_ERROR;
        mp_wakeup_core(mpctx);
        return M_PROPERTY_OK;
    }
    return M_PROPERTY_NOT_IMPLEMENTED;
}

