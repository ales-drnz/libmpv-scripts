/* MAK_WAVEFORM_PATCH_V5 ─── bulk-analysis scan engine: the coordinator.
 *
 * The detached thread of one scan: it probes and classifies the source, then
 * decodes a complete seekable file with up to MAK_WAVEFORM_WORKERS workers
 * (mak_scan_worker.c) and commits the envelope, or hands a source that only
 * plays to the waveform that grows from playback. The offline loudness
 * accumulator is woven in here by patch_loudness_scan.py. See mak_scan.c. */
#include "audio/mak_scan_internal.h"

/* Abort a coordinator's blocking probe (avformat_open_input /
 * avformat_find_stream_info) as soon as a newer mak_scan_start()
 * supersedes it: libav polls this callback during in-flight I/O, so a
 * superseded probe drops its (possibly stalled) connection immediately
 * instead of holding the socket open until the network call returns on its
 * own. Without it, rapid track changes against a session-capped server (a
 * Jellyfin/Plex HLS transcode keyed by PlaySessionId) pile up blocked
 * probes that exhaust the server's connection budget, leaving every later
 * track stuck in DECODING with no envelope. Returns nonzero to abort. */
int mak_scan_interrupt_cb(void *opaque)
{
    int my_gen = *(int *)opaque;
    return mak_waveform_current_gen() != my_gen;
}

/* The audio stream of [fmt] the player plays ([t], see scan_track_of): the
 * same stream index when mpv opened the source with lavf, the same track
 * number with mpv's own Matroska demuxer (lavf numbers Matroska streams by
 * it), else the same position among the audio streams. The first audio
 * stream when none matches, or when the player plays none. -1 without
 * audio. */
static int pick_audio_stream(const AVFormatContext *fmt,
                             const struct mak_scan_track *t)
{
    int first = -1, nth = -1, ordinal = 0;
    for (unsigned i = 0; i < fmt->nb_streams; i++) {
        const AVStream *st = fmt->streams[i];
        if (st->codecpar->codec_type != AVMEDIA_TYPE_AUDIO)
            continue;
        if (t->lavf_index == (int)i)
            return (int)i;
        if (t->mkv_id >= 0 && st->id == t->mkv_id)
            return (int)i;
        if (first < 0)
            first = (int)i;
        if (nth < 0 && ordinal++ == t->ordinal)
            nth = (int)i;
    }
    return nth >= 0 ? nth : first;
}

/* Whether lavf's demuxer [name] (a comma list such as "mov,mp4,m4a,...")
 * seeks to a sample-exact position with sample-exact timestamps. */
static bool mak_exact_seek_format(const char *name)
{
    static const char *const exact[] = {
        "flac", "wav", "w64", "aiff", "mov", "mp4", "ogg", "wv", "tta",
        "ape", "caf",
    };
    while (name && *name) {
        size_t n = strcspn(name, ",");
        for (size_t i = 0; i < sizeof(exact) / sizeof(exact[0]); i++) {
            if (strlen(exact[i]) == n && !strncmp(name, exact[i], n))
                return true;
        }
        name += n + (name[n] == ',');
    }
    return false;
}

/* Whether a later worker decodes [id] like a sequential decode once its
 * pre-roll is behind it, with frames the container indexes one by one. */
static bool mak_exact_seek_codec(enum AVCodecID id)
{
    if (id >= AV_CODEC_ID_PCM_S16LE && id < AV_CODEC_ID_ADPCM_IMA_QT)
        return true;   /* PCM */
    switch (id) {
    case AV_CODEC_ID_FLAC:
    case AV_CODEC_ID_ALAC:
    case AV_CODEC_ID_WAVPACK:
    case AV_CODEC_ID_TTA:
    case AV_CODEC_ID_APE:
    case AV_CODEC_ID_AAC:
    case AV_CODEC_ID_VORBIS:
    case AV_CODEC_ID_OPUS:
        return true;
    default:
        return false;
    }
}

MP_THREAD_VOID mak_scan_coordinator_thread(void *p)
{
    /* Named, as mpv's own threads are: a profiler, and the exit test, tell
     * the threads of the scan from the player's. */
    mp_thread_set_name("mak/scan");
    struct coord_args *args = p;
    int    my_gen   = args->my_gen;
    char  *url      = args->url;
    double dur_secs = args->duration_secs;
    /* Shared read-only with the workers, freed in cleanup after they join. */
    AVDictionary *net_opts = args->net_opts;
    struct mak_scan_track track = args->track;
    /* Shared with the workers like [url], closed in cleanup. */
    int fd = args->fd;
    bool measured = args->measured;
    free(args);
    /* The length found past the declared one, to scan again on: see
     * MAK_SCAN_OVER_SLACK_SECS. 0 for none. */
    double             rescan_secs = 0;

    AVFormatContext   *probe_fmt = NULL;
    AVCodecParameters *codecpar_copies[MAK_WAVEFORM_WORKERS] = {0};
    mp_thread          threads[MAK_WAVEFORM_WORKERS];
    struct worker_chunk chunks[MAK_WAVEFORM_WORKERS] = {0};
    /* Per-worker high-waters for the live publish loop; one cache line each. */
    struct mak_wave_hw hw[MAK_WAVEFORM_WORKERS] = {0};
    int                spawned = 0;
    /* Workers [0, joined) are already joined. The fail path joins only the
     * rest: a second join of a finished thread reads its freed descriptor
     * and crashes, which a single cancelled worker used to trigger. */
    int                joined = 0;
    /* Set by the fail path so the spawned workers stop within one check
     * budget instead of decoding their whole region before the join. */
    atomic_bool        abort_workers = false;
    int                bins = 0;
    float             *bins_min = NULL;
    float             *bins_max = NULL;
    double            *bins_sq = NULL;
    uint32_t          *bins_n = NULL;
    uint8_t           *bins_filled = NULL;
    int                audio_idx = -1;

    mak_waveform_mark_decoding(my_gen);
    if (mak_waveform_current_gen() != my_gen) goto cleanup;

    /* Pre-allocate the probe context so we can install the interrupt
     * callback + an I/O timeout BEFORE the (blocking) open. The callback
     * aborts this probe if a newer start() bumps the generation; the
     * timeout bounds a single stalled connection. Together they stop blocked
     * probes from piling up on a session-capped transcode server (the cause
     * of the "no waveform + no artwork until restart" stall). */
    probe_fmt = avformat_alloc_context();
    if (!probe_fmt) goto fail;
    probe_fmt->interrupt_callback.callback = mak_scan_interrupt_cb;
    probe_fmt->interrupt_callback.opaque   = &my_gen;
    int open_ret = mak_scan_open_source(&probe_fmt, url, fd, net_opts);
    if (open_ret < 0) {
        /* Logged through FFmpeg's log, which mpv routes from any thread:
         * this detached thread may outlive the core and its log. Not for a
         * probe a newer generation interrupted. */
        if (mak_waveform_current_gen() == my_gen)
            av_log(NULL, AV_LOG_WARNING, "analysis: cannot open the source "
                   "(%s), the waveform and loudness scan fail\n",
                   av_err2str(open_ret));
        goto fail;
    }
    if (avformat_find_stream_info(probe_fmt, NULL) < 0)       goto fail;

    audio_idx = pick_audio_stream(probe_fmt, &track);
    if (audio_idx < 0) goto fail;

    AVStream *st = probe_fmt->streams[audio_idx];
    int sample_rate = st->codecpar->sample_rate;
    /* The bounds of the cache-fed engine (mak_feed_start) hold here too:
     * the rate and the duration are the file's word, and their product,
     * the axis in samples, must stay inside an int64. A rate past
     * MAK_WAVEFORM_FED_MAX_RATE is no audio this decodes. */
    if (sample_rate <= 0 || sample_rate > MAK_WAVEFORM_FED_MAX_RATE)
        goto fail;
    /* Checked in double, before any conversion to an integer. */
    bool too_long = dur_secs > MAK_WAVEFORM_FED_MAX_SECS;
    const int64_t max_us = (int64_t)MAK_WAVEFORM_FED_MAX_SECS * 1000000;

    /* Track duration in microseconds. Prefer the caller's (mpv's), the one
     * the cache-fed engine builds its axis from (mak_feed.c), so both paths
     * lay the same bins; mpv takes a stream's duration over the format's,
     * which can differ. Fall back to the format-level duration, then to the
     * audio stream's own. */
    int64_t duration_us = 0;
    if (dur_secs > 0 && !too_long) duration_us = llround(dur_secs * 1e6);
    if (duration_us <= 0 && !too_long && probe_fmt->duration > 0)
        duration_us = probe_fmt->duration;
    if (duration_us <= 0 && !too_long && st->duration > 0) {
        duration_us = av_rescale_q(st->duration,
                                   st->time_base, AV_TIME_BASE_Q);
    }
    /* av_rescale_q answers INT64_MIN for what does not fit. */
    if (duration_us < 0) duration_us = 0;
    if (duration_us > max_us) too_long = true;

    /* ── Classify the source (fully automatic, no caller hint) ──────────
     * Bulk parallel decode needs a complete, randomly seekable file. An
     * adaptive/segmented stream (DASH/HLS — a Plex/Jellyfin transcode), a
     * live source, or a non-seekable input cannot be bulk-decoded. mpv's
     * libav probe gives us everything:
     *   - the demuxer NAME is the reliable DASH/HLS discriminator (those
     *     report "seekable" within segments, so seekability alone is not
     *     enough; a live DASH doesn't even set AVFMTCTX_UNSEEKABLE);
     *   - AVFMTCTX_UNSEEKABLE / a non-seekable AVIO catches live / pipe.
     * Those go PROGRESSIVE — grown from playback by the af-tap — using
     * mpv's duration as the axis (no duration ⇒ FAILED, no axis). */
    const char *fmt_name = (probe_fmt->iformat && probe_fmt->iformat->name)
                           ? probe_fmt->iformat->name : "";
    bool is_adaptive = strstr(fmt_name, "dash") ||
                       strstr(fmt_name, "hls")  ||
                       strstr(fmt_name, "applehttp");
    bool unseekable  = (probe_fmt->ctx_flags & AVFMTCTX_UNSEEKABLE) ||
                       (probe_fmt->pb &&
                        !(probe_fmt->pb->seekable & AVIO_SEEKABLE_NORMAL));
    const char *scheme_sep = strstr(url, "://");
    /* A descriptor source reads a local file, like a path. */
    bool is_network  = scheme_sep != NULL && fd < 0;
    /* A complete seekable file fans out to all workers unless re-opening it N
     * times is unsafe. SMB shares (smb:// and libsmb2's smb2://) and file://
     * URIs are plain files that serve concurrent reads at disjoint offsets just
     * like a local path, so they fan out. Other remote schemes (http(s)) stay
     * single-worker: one may be a signed / connection-capped direct-play
     * (Plex/Jellyfin) that throttles or desyncs when re-opened. Adaptive /
     * non-seekable transcodes never reach here — diverted to PROGRESSIVE above. */
    bool fanout_ok   = !is_network ||
                       mak_scan_scheme_is(url, scheme_sep, "smb")  ||
                       mak_scan_scheme_is(url, scheme_sep, "smb2") ||
                       mak_scan_scheme_is(url, scheme_sep, "file");

    if (is_adaptive || unseekable) {
        /* A length past the bound has no axis: arm_progressive fails it. */
        double eff_dur = dur_secs > 0 ? dur_secs
                       : too_long ? 2.0 * MAK_WAVEFORM_FED_MAX_SECS
                       : duration_us / 1e6;
        if (eff_dur > 0)
            mak_waveform_arm_progressive(my_gen, eff_dur);
        else
            mak_waveform_arm_rolling(my_gen);   /* true live: cache-aligned roll */
        goto cleanup;
    }
    if (duration_us <= 0 || too_long) goto fail;
    /* The start time becomes samples as well. */
    if (!(fabs(track.start_secs) <= MAK_WAVEFORM_FED_MAX_SECS)) goto fail;

    /* At most 5e12 us times 1e6 Hz, inside an int64. */
    int64_t total_samples = (int64_t)duration_us * sample_rate / 1000000;
    if (total_samples <= 0) goto fail;
    /* A source whose timestamps start later (an MPEG-TS at 1.4 s or hours
     * in, an Ogg cut from a stream) plays from time 0: the bins follow
     * playback time, not the raw timestamps, or the envelope would sit
     * late by the start time and lose its end past the axis. */
    int64_t start_samples = llround(track.start_secs * sample_rate);

    /* Seekable complete file. Local paths, SMB shares and file:// URIs fan out
     * to all workers (disjoint regions decoded in parallel); a remote http(s)
     * file uses ONE worker — re-opening a signed / connection-capped URL
     * (Plex/Jellyfin direct-play) N times may throttle or desync, so a single
     * sequential reader is the safe choice. The partition below and both the
     * envelope and loudness merges are worker-count-agnostic (disjoint slices),
     * so the count only trades parallelism for connections. */
    /* Workers past the first place their frames by timestamp after a seek,
     * which only lands sample by sample where a seek and its timestamps are
     * exact: formats indexed by sample (FLAC, WAV, AIFF, MP4, Ogg, WavPack,
     * TTA, APE, CAF) whose time base resolves a sample. MP3, raw AAC, AC-3
     * and DTS seek by an estimated byte position, Matroska and ASF round
     * their timestamps to 1 ms: one sequential worker decodes them, so a
     * local file gives the same result as one decode of it. The codec
     * counts too: those containers can carry MP3, AC-3 or DTS (a DTS WAV
     * seeks by byte), and ADPCM keeps a predictor from the blocks before
     * (IMA in QuickTime only resets it on a large jump), so no pre-roll
     * makes a later worker decode the same samples. */
    bool exact_seek = mak_exact_seek_format(fmt_name) &&
                      mak_exact_seek_codec(st->codecpar->codec_id) &&
                      st->time_base.num > 0 &&
                      (int64_t)st->time_base.num * sample_rate <=
                          (int64_t)st->time_base.den;
    /* A file whose header is wrong about its length is read in one go: its
     * demuxer seeks by that length. */
    int nworkers = fanout_ok && exact_seek && !measured ? MAK_WAVEFORM_WORKERS
                                                        : 1;
    /* One worker reads the file from its start to its end, as the pass from
     * the cache does (mak_feed.c), and folds into the same envelope, whose
     * axis grows when the file is longer than it declares: the lengths
     * estimated from a bitrate (MP3, raw AAC) are all read this way. */
    bool sequential = nworkers == 1;
    int64_t slack = (int64_t)(MAK_SCAN_OVER_SLACK_SECS * sample_rate);

    /* Fixed bin count, clamped down for tracks shorter than the
     * target resolution. Allocate the global min/max/energy arrays. */
    bins = MAK_WAVEFORM_BINS;
    if ((int64_t)bins > total_samples) bins = (int)total_samples;
    if (bins < 1) goto fail;
    if (sequential) {
        if (!mak_waveform_arm_fed(my_gen, duration_us / 1e6, sample_rate, true))
            goto fail;
    } else {
        bins_min = av_calloc(bins, sizeof(float));
        bins_max = av_calloc(bins, sizeof(float));
        bins_sq  = av_calloc(bins, sizeof(double));
        bins_n   = av_calloc(bins, sizeof(uint32_t));
        bins_filled = av_calloc(bins, sizeof(uint8_t));
        if (!bins_min || !bins_max || !bins_sq || !bins_n || !bins_filled)
            goto fail;
    }

    /* Spawn the workers (nworkers: all for local/SMB/file, 1 for remote
     * http(s)). Each worker covers a disjoint sample range and a disjoint bin
     * slice. */
    for (int w = 0; w < nworkers; w++) {
        int64_t ss = total_samples * w / nworkers;
        int64_t se = total_samples * (w + 1) / nworkers;

        codecpar_copies[w] = avcodec_parameters_alloc();
        if (!codecpar_copies[w]) goto fail;
        if (avcodec_parameters_copy(codecpar_copies[w],
                                    st->codecpar) < 0) goto fail;

        int bs = (int)((int64_t)bins * w / nworkers);
        int be = (int)((int64_t)bins * (w + 1) / nworkers);
        /* First sample of bin bs and of bin be (the bin of sample e is
         * e * bins / total_samples, rounded down). */
        int64_t bin_first = ((int64_t)bs * total_samples + bins - 1) / bins;
        int64_t bin_next  = ((int64_t)be * total_samples + bins - 1) / bins;

        chunks[w] = (struct worker_chunk){
            .my_gen        = my_gen,
            .abort         = &abort_workers,
            .hwslot        = &hw[w],
            .url           = url,
            .fd            = fd,
            .net_opts      = net_opts,
            .audio_idx     = audio_idx,
            .codec_id      = st->codecpar->codec_id,
            .codecpar      = codecpar_copies[w],
            .sample_rate   = sample_rate,
            .total_samples = total_samples,
            .sample_start  = ss,
            .sample_end    = se,
            .need_start    = ss < bin_first ? ss : bin_first,
            .wave_end      = sequential ? INT64_MAX
                           : w + 1 == nworkers ? total_samples + slack
                                               : bin_next,
            .time_base_num = st->time_base.num,
            .time_base_den = st->time_base.den,
            .start_samples = start_samples,
            .sequential    = sequential,
            .find_end      = !sequential && w + 1 == nworkers,
            .total_bins    = bins,
            .bin_start     = bs,
            .bin_end       = be,
            .status        = -1,
        };
        if (!sequential) {
            chunks[w].out_min = bins_min + bs;
            chunks[w].out_max = bins_max + bs;
            chunks[w].out_sq  = bins_sq + bs;
            chunks[w].out_n   = bins_n + bs;
            chunks[w].bins_filled = av_calloc(be - bs > 0 ? be - bs : 1, 1);
            if (!chunks[w].bins_filled) goto fail;
        }

        if (mp_thread_create(&threads[w],
                             mak_scan_worker_thread, &chunks[w]) != 0) goto fail;
        spawned++;
    }

    /* The workers have their own copies of what the probe found: close it
     * now instead of holding a connection (or an SMB handle) idle for the
     * whole decode, beside the player's and the worker's. st points into
     * it. */
    st = NULL;
    mak_scan_close_source(&probe_fmt);

    /* ── LIVE INCREMENTAL PUBLISH ──────────────────────────────────────────
     * Surface the envelope as the workers fill it, instead of one commit at
     * join. Each worker release-stores a monotone high-water of its SEALED
     * bins; here we ACQUIRE those high-waters (and the done flags) and hand the
     * sealed prefixes to the waveform product, which copies them into a
     * SEPARATE g_wave-owned buffer under its lock. We never alias the workers'
     * live arrays into g_wave, so a core-thread reset can free the published
     * buffer without racing a still-writing worker, and the post-join commit
     * stays the byte-for-byte authoritative final write. The ACQUIRE here
     * happens-before the product's copy (same thread), so [0,cnt) is visible. */
    for (;;) {
        if (mak_waveform_current_gen() != my_gen) break;  /* superseded */

        int  coverage = 0;
        bool all_done = true;
        int  bin_start[MAK_WAVEFORM_WORKERS];
        int  cnt[MAK_WAVEFORM_WORKERS];
        const uint8_t *filled_ptrs[MAK_WAVEFORM_WORKERS];
        for (int w = 0; w < spawned; w++) {
            int slice = chunks[w].bin_end - chunks[w].bin_start;
            if (slice < 0) slice = 0;
            /* A finished worker has sealed its WHOLE region (its done-release
             * makes every bin visible); an in-flight worker exposes [0, hw). */
            bool wdone = atomic_load_explicit(&hw[w].done,
                                              memory_order_acquire);
            /* A worker that ended in error fails the scan now: its region
             * is not sealed, so counting it would jump the progress ahead,
             * and the others would decode theirs for a result that is
             * dropped. fail stops them at their next check. The status was
             * written before the done release this acquire pairs with. */
            if (wdone && chunks[w].status != 0)
                goto fail;
            int h = wdone ? slice
                          : atomic_load_explicit(&hw[w].hw,
                                                 memory_order_acquire);
            if (h < 0)     h = 0;
            if (h > slice) h = slice;
            bin_start[w]   = chunks[w].bin_start;
            cnt[w]         = h;
            filled_ptrs[w] = chunks[w].bins_filled;
            coverage      += h;
            if (!wdone) all_done = false;
        }

        /* A sequential worker folds into the visible envelope itself. */
        if (!sequential)
            mak_waveform_publish_partial(my_gen, bins, duration_us, spawned,
                                         bin_start, cnt, bins_min, bins_max,
                                         bins_sq, bins_n, filled_ptrs,
                                         coverage);

        if (all_done) break;
        mp_sleep_ns(MAK_WAVE_PUBLISH_INTERVAL_NS);
    }

    /* Join all workers. */
    bool all_ok = true;
    for (int w = 0; w < spawned; w++) {
        mp_thread_join(threads[w]);
        if (chunks[w].status != 0) all_ok = false;
    }
    joined = spawned;
    if (!all_ok) goto fail;

    /* The audio goes on past the declared length: nothing of this pass is
     * published, the next one has the whole of it on its axis. */
    int64_t audio_end = chunks[spawned - 1].audio_end;
    if (audio_end > total_samples + slack) {
        rescan_secs = mak_scan_axis_secs(audio_end, sample_rate);
        if (rescan_secs <= MAK_WAVEFORM_FED_MAX_SECS) {
            mak_waveform_drop_partial(my_gen);
            goto cleanup;
        }
        rescan_secs = 0;
    }

    /* High-water mark of bins any worker actually filled. bins_filled is
     * still alive here (freed in cleanup); ranges are disjoint, so the
     * global max is the answer. valid_bins stays 0 if nothing filled, and
     * the reader then falls back to the full bin count. */
    int valid_bins = 0;
    for (int w = 0; w < spawned; w++) {
        struct worker_chunk *c = &chunks[w];
        if (!c->bins_filled)
            continue;
        for (int local = c->bin_end - c->bin_start - 1; local >= 0; local--) {
            if (c->bins_filled[local]) {
                int gb = c->bin_start + local + 1;
                if (gb > valid_bins) valid_bins = gb;
                break;
            }
        }
    }

    /* Merge the disjoint per-worker fill flags into one global mask. Without
     * it the bulk path leaves g_wave.bins_filled NULL and the reader
     * fabricates "all filled", so a bin no worker ever touched (a decode gap
     * or failed sub-range that still sits inside the valid_bins high-water)
     * would render as a real silent sample instead of an unloaded baseline.
     * The per-worker slices are disjoint by construction. */
    for (int w = 0; w < spawned; w++) {
        struct worker_chunk *c = &chunks[w];
        if (!c->bins_filled) continue;
        int slice = c->bin_end - c->bin_start;
        if (slice > 0)
            memcpy(bins_filled + c->bin_start, c->bins_filled, (size_t)slice);
    }

    /* Commit the final envelope through the product (installs under its lock,
     * only if we are still the current generation; takes ownership of the
     * arrays on success). */
    bool committed = sequential
        ? mak_waveform_fed_complete(my_gen)
        : mak_waveform_commit(my_gen, bins, duration_us,
                              bins_min, bins_max, bins_sq, bins_n,
                              bins_filled, valid_bins);
    if (committed) {
        bins_min    = NULL;  /* ownership moved into g_wave */
        bins_max    = NULL;
        bins_sq     = NULL;
        bins_n      = NULL;
        bins_filled = NULL;
    }
    goto cleanup;

fail:
    /* Tear down any workers already spawned before declaring failure
     * (otherwise we'd leak threads and their open AVFormatContexts). */
    atomic_store_explicit(&abort_workers, true, memory_order_relaxed);
    for (int w = joined; w < spawned; w++) mp_thread_join(threads[w]);
    spawned = 0;
    /* Drop any partial envelope the live publish loop attached, then mark
     * FAILED (the partial is g_wave-owned, so the product frees it). */
    mak_waveform_fed_abandon(my_gen);
    mak_waveform_drop_partial(my_gen);
    mak_waveform_mark_failed(my_gen);

cleanup:
    for (int w = 0; w < MAK_WAVEFORM_WORKERS; w++) {
        if (chunks[w].bins_filled)
            av_free(chunks[w].bins_filled);
        if (codecpar_copies[w]) avcodec_parameters_free(&codecpar_copies[w]);
    }
    if (bins_min) av_free(bins_min);
    if (bins_max) av_free(bins_max);
    if (bins_sq) av_free(bins_sq);
    if (bins_n) av_free(bins_n);
    if (bins_filled) av_free(bins_filled);
    if (probe_fmt) mak_scan_close_source(&probe_fmt);
    if (rescan_secs > 0 && mak_waveform_current_gen() == my_gen) {
        args = calloc(1, sizeof(*args));
        if (args) {
            /* It takes over what this pass owned, and its place in the
             * count of live coordinators. */
            *args = (struct coord_args){
                .url = url, .my_gen = my_gen, .duration_secs = rescan_secs,
                .net_opts = net_opts, .track = track, .fd = fd,
                .measured = true,
            };
            return mak_scan_coordinator_thread(args);
        }
        mak_scan_failed(my_gen);
    }
    mak_scan_close_fd(fd);
    av_dict_free(&net_opts);
    free(url);
    /* Last touch of shared state: a drain waiting on this count may let the
     * process tear libav down as soon as it reads zero. */
    mak_scan_thread_leave();
    MP_THREAD_RETURN();
}

/* Settles generation [gen] as failed, the loudness scan with it: for the
 * failure paths of the start and the re-open, which would otherwise leave
 * the waveform on decoding and the loudness on scanning until the next
 * file. The loudness patch weaves its include in after this point, so this
 * holds with or without it. */
void mak_scan_failed(int gen)
{
    mak_waveform_mark_failed(gen);
#if __has_include("audio/mak_loudness.h")
    mak_loudness_mark_failed(gen);
#endif
}

void mak_scan_reopen(int gen, const char *url, double duration_secs,
                     const AVDictionary *net_opts,
                     const struct mak_scan_track *track)
{
    if (mak_waveform_current_gen() != gen)
        return;
    struct coord_args *args = calloc(1, sizeof(*args));
    if (!args) {
        mak_scan_failed(gen);
        return;
    }
    args->url           = strdup(url);
    args->my_gen        = gen;
    args->duration_secs = duration_secs;
    args->track         = *track;
    args->fd            = -1;   /* the cache feed takes network files only */
    if (!args->url || (net_opts && av_dict_copy(&args->net_opts, net_opts, 0) < 0)) {
        av_dict_free(&args->net_opts);
        free(args->url);
        free(args);
        mak_scan_failed(gen);
        return;
    }
    mp_thread t;
    mak_scan_thread_enter();
    if (mp_thread_create(&t, mak_scan_coordinator_thread, args) != 0) {
        mak_scan_thread_leave();
        av_dict_free(&args->net_opts);
        free(args->url);
        free(args);
        mak_scan_failed(gen);
        return;
    }
    mp_thread_detach(t);
}
