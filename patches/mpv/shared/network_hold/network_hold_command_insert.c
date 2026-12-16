/* MAK_NETWORK_HOLD_PATCH_V1 ─── read-write flag, no by default: a network
 * error holds the entry instead of moving to the next one.
 *   - A file whose reading stopped on a read error (demuxer-read-error)
 *     short of its end parks as keep-open does at the end of the last
 *     entry, whatever the playlist after it, the keep-open and loop-file
 *     options: the pause untouched, network-held yes, no END_FILE, no
 *     prefetch of the next entry. A seek tries the read again (patch_read_error.py),
 *     and demuxer-read-retry does while the cache still plays.
 *   - A file that failed to open for the network, a block or the server
 *     (mak_open_cause 1, 3 or 4 of END_FILE) ends with its END_FILE as
 *     before, and the player goes idle with the playlist kept and no
 *     current entry, as after stop keep-playlist, instead of opening the
 *     next one. playlist-play-index opens it again.
 * The content (a missing file, a 404, an unknown format) moves on as
 * before. */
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
        mp_wakeup_core(mpctx);
        return M_PROPERTY_OK;
    }
    return M_PROPERTY_NOT_IMPLEMENTED;
}

/* MAK_NETWORK_HOLD_PATCH_V1 ─── read-only flag, observable: the current
 * file stopped reading on a read error and waits at the end of what it
 * read (network-hold). A seek, a new file or a stop sets it to no. */
static int mp_property_network_held(void *ctx, struct m_property *prop,
                                    int action, void *arg)
{
    MPContext *mpctx = ctx;
    return m_property_bool_ro(action, arg, mpctx->mak_network_held);
}

/* MAK_NETWORK_HOLD_PATCH_V1 ─── write-only flag: setting it to yes tries
 * the read of the current file again from the end of its cache, while
 * the playback goes on from the cache, with no seek. It fails (error)
 * when the reading did not stop on a read error, a retry is already
 * under way, or the cache has no seekable range to resume from: seek the
 * player instead. It fails too once the audio decoder reached the end of
 * what was read (held, or draining into it): the new packets would not
 * wake it, and the read error the retry clears would end the file where
 * it stopped. Reads no. Unavailable without a file. */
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
        if (mpctx->mak_network_held || mpctx->audio_status >= STATUS_DRAINING)
            return M_PROPERTY_ERROR;
        if (!mak_demux_read_retry(mpctx->demuxer))
            return M_PROPERTY_ERROR;
        mp_wakeup_core(mpctx);
        return M_PROPERTY_OK;
    }
    return M_PROPERTY_NOT_IMPLEMENTED;
}

