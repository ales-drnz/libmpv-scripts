/* MAK_LOUDNESS_PATCH_V4 ─── read-only property: offline loudness scan
 * result. Returns a MAP_NODE { state, integrated_lufs, lra_lu,
 * sample_peak, true_peak, gated_block_count }. The wrapper polls this
 * on its own cadence while a scan is pending — no mp_notify_property,
 * same rationale as waveform-data. */
static int mp_property_loudness_scan_data(void *ctx, struct m_property *prop,
                                          int action, void *arg)
{
    switch (action) {
        case M_PROPERTY_GET_TYPE:
            *(struct m_option *)arg = (struct m_option){.type = CONF_TYPE_NODE};
            return M_PROPERTY_OK;
        case M_PROPERTY_GET:
        case M_PROPERTY_GET_NODE: {
            struct mpv_node n = {0};
            MPContext *mpctx = ctx;
            if (mak_loudness_read(mak_analysis_current(mpctx->global->mak_core),
                                  &n) < 0)
                return M_PROPERTY_UNAVAILABLE;
            *(struct mpv_node *)arg = n;
            return M_PROPERTY_OK;
        }
    }
    return M_PROPERTY_NOT_IMPLEMENTED;
}

/* MAK_LOUDNESS_PATCH_V4 ─── read-write FLAG: gates the offline loudness
 * scan. OFF by default. The scan rides the bulk-analysis decode pass, so
 * enabling it kicks mak_scan_start for the already-loaded file (the
 * start gate admits either flag) — UNLESS a playback-grown PROGRESSIVE/
 * ROLLING waveform is already accumulating, in which case the source
 * cannot be decoded up-front: the start is skipped so the envelope is not
 * wiped, and the scan is reported "unavailable". Setting it false clears
 * the published result but leaves a concurrent waveform-only scan running;
 * with the waveform off the pass ran for the loudness alone, so it stops.
 * While a file is still opening it only sets the flag, as waveform-enabled
 * does: the FILE_LOADED kick starts the scan with mpv's classification. */
static int mp_property_loudness_scan_enabled(void *ctx,
                                             struct m_property *prop,
                                             int action, void *arg)
{
    struct MPContext *mpctx = ctx;
    struct mak_core *core = mpctx->global->mak_core;
    switch (action) {
        case M_PROPERTY_GET_TYPE:
            *(struct m_option *)arg = (struct m_option){.type = CONF_TYPE_FLAG};
            return M_PROPERTY_OK;
        case M_PROPERTY_GET:
            *(int *)arg = mak_loudness_is_enabled(core) ? 1 : 0;
            return M_PROPERTY_OK;
        case M_PROPERTY_SET: {
            bool on = *(int *)arg != 0;
            bool was_on = mak_loudness_set_enabled(core, on);
            /* Turned off with the waveform off: nobody wants the pass, so
             * it stops instead of decoding (and downloading) the rest of
             * the file for a result that is dropped. Only on a real change,
             * as for the waveform flag. */
            if (!on && was_on && !mak_waveform_is_enabled(core))
                mak_waveform_stop(mak_analysis_current(core));
            if (on && mpctx->playback_initialized) {
                if (mak_waveform_is_progressive_live(mak_analysis_current(core))) {
                    /* A playback-grown PROGRESSIVE/ROLLING waveform is already
                     * accumulating for this source. It cannot be decoded
                     * up-front, so an integrated measurement is impossible and a
                     * restart would only WIPE that envelope. Leave it untouched
                     * and report the scan honestly — the enable gate makes
                     * this land "unavailable" directly (no transient
                     * "scanning"), since mak_loudness_set_enabled already turned
                     * the flag on and the analysis is the same. */
                    mak_loudness_mark_unavailable(mak_analysis_current(core));
                } else {
                    /* No growing envelope (idle / bulk decoding / bulk-ready /
                     * failed / not yet armed): a (re)start drives the bulk
                     * decode pass whose workers — spawned now that the scan flag
                     * is on — create loudness accumulators and reach "ready". A
                     * pass already DECODING was spawned with the scan off and
                     * carries no accumulators, so superseding it with a fresh
                     * analysis is the only way to obtain a measurement; for a
                     * local adaptive playlist the fresh coordinator re-probes
                     * and its own arm path settles the scan "unavailable" under
                     * a cancel check. */
                    mak_scan_start(mpctx->stream_open_filename,
                                   get_time_length(mpctx),
                                   mpctx->opts->mak_waveform_duration_hint,
                                   mpctx->demuxer ? mpctx->demuxer->filetype : NULL,
                                   mpctx->demuxer ? mpctx->demuxer->is_network : false,
                                   mpctx->demuxer ? mpctx->demuxer->seekable &&
                                       !mpctx->demuxer->partially_seekable : false,
                               mpctx->global, mpctx->log, mpctx->demuxer,
                               mpctx->current_track[0][STREAM_AUDIO]
                                   ? mpctx->current_track[0][STREAM_AUDIO]->stream : NULL);
                }
            }
            return M_PROPERTY_OK;
        }
    }
    return M_PROPERTY_NOT_IMPLEMENTED;
}

/* MAK_WAVEFORM_PATCH_V5 ─── read-only property: bulk waveform analyser
