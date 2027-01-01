/* MAK_WAVEFORM_PATCH_V5 ─── read-only property: bulk waveform analyser
 * snapshot. Returns a MAP_NODE { state, duration_us, min, max, filled,
 * range_start_us, range_end_us, coverage_bins, total_bins, progress, rms }.
 * "min"/"max"/"rms" are Float32 byte arrays, one entry per bin
 * (empty until data is present). The wrapper polls this on its own
 * cadence — we deliberately do NOT call mp_notify_property because the
 * coordinator writes the result asynchronously and we do not want to
 * fire change events for every transient state transition. */
static int mp_property_waveform_data(void *ctx, struct m_property *prop,
                                     int action, void *arg)
{
    switch (action) {
        case M_PROPERTY_GET_TYPE:
            *(struct m_option *)arg = (struct m_option){.type = CONF_TYPE_NODE};
            return M_PROPERTY_OK;
        case M_PROPERTY_GET:
        case M_PROPERTY_GET_NODE: {
            /* The envelope is grown live — BULK by the scan engine's
             * coordinator/workers, PROGRESSIVE by the af-tap folding pre-DSP
             * frames per-bin. The getter snapshots the current state; for a
             * ROLLING (live) window it first evicts in lockstep with
             * the demuxer seekable cache so only still-seekable bins
             * are kept. */
            struct MPContext *mpctx = ctx;
            struct mak_analysis *an =
                mak_analysis_current(mpctx->global->mak_core);
            double cb = -1.0, ce = -1.0;
            if (mpctx->demuxer) {
                struct demux_reader_state rs;
                demux_get_reader_state(mpctx->demuxer, &rs);
                for (int i = 0; i < rs.num_seek_ranges; i++) {
                    if (cb < 0 || rs.seek_ranges[i].start < cb)
                        cb = rs.seek_ranges[i].start;
                    if (ce < 0 || rs.seek_ranges[i].end > ce)
                        ce = rs.seek_ranges[i].end;
                }
            }
            mak_waveform_update_cache_range(an, cb, ce);
            struct mpv_node n = {0};
            if (mak_waveform_read(an, &n) < 0)
                return M_PROPERTY_UNAVAILABLE;
            *(struct mpv_node *)arg = n;
            return M_PROPERTY_OK;
        }
    }
    return M_PROPERTY_NOT_IMPLEMENTED;
}

#if __has_include("audio/mak_loudness.h")
#include "audio/mak_loudness.h"
#define MAK_WAVEFORM_SETTER_LOUDNESS 1
#else
#define MAK_WAVEFORM_SETTER_LOUDNESS 0
#endif

/* MAK_WAVEFORM_PATCH_V5 ─── read-write FLAG: gates the bulk waveform
 * analyser. OFF by default. Setting it true also kicks the scan
 * engine for the already-loaded file so enabling mid-track works;
 * mak_scan_start null-checks the url. While a file is still opening
 * (before playback_initialized, which mpv sets right before FILE_LOADED)
 * it only sets the flag: there is no demuxer yet to classify the source,
 * so a start here would re-open the URL beside the player's own open (a
 * second GET, and for an HLS transcode a restart that fails the open).
 * The FILE_LOADED kick in loadfile.c starts the scan instead. Setting it
 * false cancels any in-flight analysis. The loudness scan rides the same
 * decode pass, so when it is still scanning the pass restarts for the
 * loudness alone; otherwise it would stay on "scanning" until the next
 * file. */
static int mp_property_waveform_enabled(void *ctx, struct m_property *prop,
                                        int action, void *arg)
{
    struct MPContext *mpctx = ctx;
    struct mak_core *core = mpctx->global->mak_core;
    switch (action) {
        case M_PROPERTY_GET_TYPE:
            *(struct m_option *)arg = (struct m_option){.type = CONF_TYPE_FLAG};
            return M_PROPERTY_OK;
        case M_PROPERTY_GET:
            *(int *)arg = mak_waveform_is_enabled(core) ? 1 : 0;
            return M_PROPERTY_OK;
        case M_PROPERTY_SET: {
            bool on = *(int *)arg != 0;
            bool was_on = mak_waveform_set_enabled(core, on);
            bool start = on;
#if MAK_WAVEFORM_SETTER_LOUDNESS
            if (!on && was_on && mak_loudness_is_enabled(core) &&
                mak_loudness_is_scanning(mak_analysis_current(core)))
                start = true;
#else
            (void)was_on;
#endif
            if (start && mpctx->playback_initialized)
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
            return M_PROPERTY_OK;
        }
    }
    return M_PROPERTY_NOT_IMPLEMENTED;
}

/* MAK_WAVEFORM_PATCH_V5 ─── read-only property: yes when lavf estimated the
 * duration from the bitrate (an MP3 without a Xing header, ADTS AAC, a
 * length a server guessed), so a client holding the real length can prefer
 * it. Unavailable without a duration, as duration is. Notified with
 * duration (MP_EVENT_DURATION_UPDATE) and on every file event. Set when
 * the file opens: it stays yes after mpv grows the duration from packet
 * timestamps, and reads no for a timeline (EDL, cue sheet, ordered
 * chapters), whose demuxer is not lavf's. */
static int mp_property_duration_estimated(void *ctx, struct m_property *prop,
                                          int action, void *arg)
{
    struct MPContext *mpctx = ctx;
    if (!mpctx->demuxer || get_time_length(mpctx) < 0)
        return M_PROPERTY_UNAVAILABLE;
    return m_property_bool_ro(action, arg,
                              mpctx->demuxer->mak_duration_estimated);
}

/* Whether [d] tells no length, and may have no end. */
static bool mak_demuxer_live(struct demuxer *d)
{
    const char *type = d->filetype ? d->filetype : "";
    bool adaptive = strstr(type, "hls") || strstr(type, "dash");
    return d->is_network && d->mak_duration_unknown &&
           (adaptive || (!d->seekable && d->filesize < 0));
}

/* Whether what plays has neither a length nor a start to count from. */
static bool mak_plays_live(struct MPContext *mpctx)
{
    if (bstr_startswith0(bstr0(mpctx->stream_open_filename), "mak-pcm://"))
        return true;
    return !(mpctx->opts->mak_waveform_duration_hint > 0) &&
           mak_demuxer_live(mpctx->demuxer);
}

/* MAK_WAVEFORM_PATCH_V5 ─── read-only property: whether what plays has no
 * end known, decided once, when it opened: a radio, an HLS or DASH stream on
 * the air, a mak-pcm:// source. So is an HLS EVENT playlist still on the air,
 * which keeps its past: the analysis reads it from its start all the same.
 * mpv shows a duration for those too, the last timestamp its cache reached.
 * One with a length (a body with a size, the hint of a client that knows a
 * transcode) is not live, nor is a file.
 * Unavailable without a file. Notified on every file event. */
static int mp_property_source_live(void *ctx, struct m_property *prop,
                                   int action, void *arg)
{
    struct MPContext *mpctx = ctx;
    struct demuxer *d = mpctx->demuxer;
    if (!d || !mpctx->stream_open_filename)
        return M_PROPERTY_UNAVAILABLE;
    bool live = mak_plays_live(mpctx);
#ifdef MAK_DEMUX_NETWORK_HOLD
    live |= d->mak_growing && !(mpctx->opts->mak_waveform_duration_hint > 0);
#endif
    return m_property_bool_ro(action, arg, live);
}
