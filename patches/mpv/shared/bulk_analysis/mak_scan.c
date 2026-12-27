/* MAK_WAVEFORM_PATCH_V5 ─── bulk-analysis scan engine.
 *
 * The decode engine: on mak_scan_start() it spawns a detached coordinator that
 * probes + classifies the source and either BULK-decodes a complete seekable
 * file across MAK_WAVEFORM_WORKERS worker threads (disjoint sample regions, no
 * lock on the decode hot path) or hands a playback-grown source to the waveform
 * product's PROGRESSIVE / ROLLING strategy. The waveform STATE lives in
 * mak_waveform.c; this file calls its scan-engine interface to surface the
 * envelope incrementally and commit the final result. The offline loudness
 * accumulator is woven into the worker/coordinator here by patch_loudness_scan.py
 * (optional — this file compiles and links standalone without it).
 *
 * The coordinator is in mak_scan_coord.c, the descriptors in mak_scan_fd.c;
 * this file holds the lifetime of the threads and the entry points.
 *
 * See patch_bulk_analysis.py for benchmark numbers and the design rationale. */
#include "audio/mak_scan_internal.h"
/* stat() of the file of a URL (scan_file_stamp); osdep/io.h makes it
 * mpv's mp_stat on Windows, with UTF-8 paths. */
#include <sys/stat.h>
#include "osdep/io.h"

/* ─── lifetime ───────────────────────────────────────────────────── */

/* Coordinators are detached so a track change never blocks mpv's core on a
 * still-decoding analysis. They must still not outlive the process's libav
 * and TLS state: exit handlers freeing those under a running decode crash
 * the process. Every coordinator is counted; teardown cancels the current
 * generation (the workers stop within one 4096-sample budget) and waits for
 * the count to drain, when the last core is destroyed and, for a process
 * that exits without destroying its cores, from an atexit handler.
 *
 * No atexit on Windows: the OS terminates the other threads before DLL
 * teardown, so a drain there could only time out. */
static atomic_int g_live_coordinators;
static atomic_int g_live_cores;

#define MAK_SCAN_DRAIN_TIMEOUT_NS MP_TIME_S_TO_NS(2)

static void drain_coordinators(void)
{
    if (atomic_load(&g_live_coordinators) == 0)
        return;
    mak_waveform_stop();
    int64_t deadline = mp_time_ns() + MAK_SCAN_DRAIN_TIMEOUT_NS;
    while (atomic_load(&g_live_coordinators) > 0 && mp_time_ns() < deadline)
        mp_sleep_ns(MP_TIME_MS_TO_NS(1));
}

#if !defined(_WIN32)
static void drain_at_exit(void)
{
    drain_coordinators();
}
#endif

void mak_scan_core_acquire(void)
{
    atomic_fetch_add(&g_live_cores, 1);
#if !defined(_WIN32)
    static atomic_bool registered;
    if (!atomic_exchange(&registered, true))
        atexit(drain_at_exit);
#endif
}

void mak_scan_core_release(void)
{
    if (atomic_fetch_sub(&g_live_cores, 1) == 1)
        drain_coordinators();
}

void mak_scan_thread_enter(void)
{
    atomic_fetch_add(&g_live_coordinators, 1);
}

void mak_scan_thread_leave(void)
{
    atomic_fetch_sub(&g_live_coordinators, 1);
}

void mak_scan_file_closed(struct demuxer *demuxer)
{
#if MAK_SCAN_FD_IO
    mak_scan_drop_fd(demuxer);
#else
    (void)demuxer;
#endif
    int gen = mak_waveform_cancel_running();
#if __has_include("audio/mak_loudness.h")
    /* Under the new generation, as the core marks a new file's scan. */
    if (gen)
        mak_loudness_mark_failed(gen);
#else
    (void)gen;
#endif
}

/* ─── public entry point ─────────────────────────────────────────── */

/* Fills [t] with what identifies [audio] among the streams of [demuxer]
 * (see struct mak_scan_track). Returns false when [audio] is not one of
 * them: a track of another source, an external audio file, that a re-open
 * of the main URL does not carry. Core thread. */
static bool scan_track_of(struct demuxer *demuxer, struct sh_stream *audio,
                          struct mak_scan_track *t)
{
    *t = (struct mak_scan_track){
        .lavf_index = -1, .mkv_id = -1, .ordinal = -1,
        .start_secs = demuxer && isfinite(demuxer->start_time)
                    ? demuxer->start_time : 0,
    };
    if (!demuxer || !audio)
        return true;   /* nothing selected: the first audio stream */
    int ordinal = 0;
    for (int i = 0; i < demux_get_num_stream(demuxer); i++) {
        struct sh_stream *sh = demux_get_stream(demuxer, i);
        if (sh == audio) {
            const char *name = demuxer->desc ? demuxer->desc->name : "";
            t->ordinal = ordinal;
            if (!strcmp(name, "lavf"))
                t->lavf_index = audio->ff_index;
            else if (!strcmp(name, "mkv"))
                t->mkv_id = audio->demuxer_id;
            return true;
        }
        if (sh->type == STREAM_AUDIO)
            ordinal++;
    }
    return false;
}

/* The last scan started, to keep its result when the same file is loaded
 * again (F166): a playlist of one entry with loop-playlist wraps by
 * loading it again, and each FILE_LOADED decoded the whole file once
 * more (over SMB, a new download) for the result the client already
 * holds. Each player's core thread calls mak_scan_start, hence the lock. */
/* What tells the scanned source apart besides its URL: the track the
 * player plays, and for a local file its size and modification time. */
struct scan_key {
    char  *url;
    double duration, hint;
    int    lavf_index, mkv_id, ordinal;
    int64_t size, mtime_s, mtime_ns;
};

static struct scan_key g_last;
static int    g_last_gen;
static mp_mutex g_last_lock = MP_STATIC_MUTEX_INITIALIZER;

/* Size and modification time of [url] when it is a local file, -1
 * otherwise: a file written again under the same path is another file.
 * [url] is a path here, never a file:// URL (see mak_scan_start). Returns
 * false for a local file that has no stamp: nothing then tells a rewrite
 * of it apart, so its result is not kept. */
static bool scan_file_stamp(const char *url, struct scan_key *k)
{
    k->size = k->mtime_s = k->mtime_ns = -1;
    if (strstr(url, "://"))
        return true;
    struct stat st;
    if (stat(url, &st) != 0)
        return false;
    k->size = (int64_t)st.st_size;
    k->mtime_s = (int64_t)st.st_mtime;
#if defined(__APPLE__)
    k->mtime_ns = (int64_t)st.st_mtimespec.tv_nsec;
#elif defined(__linux__) || defined(__ANDROID__)
    k->mtime_ns = (int64_t)st.st_mtim.tv_nsec;
#else
    k->mtime_ns = 0;
#endif
    return true;
}

/* Whether [k] is the last scan's source, its analysis complete: the same
 * URL, duration, hint, track and file stamp, its envelope READY in the
 * generation it started (no scan or stop came since), and the loudness
 * READY when it is on (one turned on since then has no result yet). A
 * live, progressive or rolling source never turns READY in its own pass,
 * so it starts again. */
static bool scan_still_ready(const struct scan_key *k)
{
    mp_mutex_lock(&g_last_lock);
    bool same = g_last.url && !strcmp(g_last.url, k->url) &&
                fabs(g_last.duration - k->duration) < 0.5 &&
                fabs(g_last.hint - k->hint) < 0.5 &&
                g_last.lavf_index == k->lavf_index &&
                g_last.mkv_id == k->mkv_id &&
                g_last.ordinal == k->ordinal &&
                g_last.size == k->size &&
                g_last.mtime_s == k->mtime_s &&
                g_last.mtime_ns == k->mtime_ns &&
                g_last_gen != 0 && mak_waveform_ready_gen() == g_last_gen;
    mp_mutex_unlock(&g_last_lock);
#if __has_include("audio/mak_loudness.h")
    if (same && mak_loudness_is_enabled() && !mak_loudness_is_ready())
        same = false;
#endif
    return same;
}

/* Remembers [k] for generation [gen]; NULL forgets: the next start scans. */
static void scan_remember(const struct scan_key *k, int gen)
{
    mp_mutex_lock(&g_last_lock);
    free(g_last.url);
    g_last = k ? *k : (struct scan_key){0};
    g_last.url = k ? strdup(k->url) : NULL;
    g_last_gen = g_last.url ? gen : 0;
    mp_mutex_unlock(&g_last_lock);
}

static void scan_start(const char *url, double duration_secs,
                       double duration_hint,
                       const char *format_name, bool is_network,
                       bool seekable, struct mpv_global *global,
                       struct mp_log *log, struct demuxer *demuxer,
                       struct sh_stream *audio);

void mak_scan_start(const char *url, double duration_secs,
                    double duration_hint,
                    const char *format_name, bool is_network,
                    bool seekable, struct mpv_global *global,
                    struct mp_log *log, struct demuxer *demuxer,
                    struct sh_stream *audio)
{
    if (!url || !*url) return;
    /* A file:// URL becomes the path it names, as mpv's own stream reads
     * it (escapes decoded, the slash before a drive letter dropped). mpv
     * turns the ones of a playlist into paths itself, but one a hook
     * writes to stream-open-filename arrives as it is, and FFmpeg's file
     * protocol takes the text after the scheme for the path: with "%20"
     * in it the re-open found no file, and stat() no stamp. */
    char *local = mp_file_url_to_filename(NULL, bstr0(url));
    scan_start(local ? local : url, duration_secs, duration_hint, format_name,
               is_network, seekable, global, log, demuxer, audio);
    talloc_free(local);
}

static void scan_start(const char *url, double duration_secs,
                       double duration_hint,
                       const char *format_name, bool is_network,
                       bool seekable, struct mpv_global *global,
                       struct mp_log *log, struct demuxer *demuxer,
                       struct sh_stream *audio)
{
#if MAK_SCAN_FD_IO
    /* Before the gate: the file keeps its descriptor for a later start. */
    mak_scan_hold_fd(url, demuxer);
#endif
    if (!mak_waveform_is_enabled()) return;

    /* The same file again, its analysis complete: the result stays. Never
     * for an external track (the result of another source) nor a
     * descriptor (its number names whatever file it holds now). */
    struct mak_scan_track key_track;
    bool reusable = scan_track_of(demuxer, audio, &key_track) &&
                    !mak_scan_fd_num(url);
    struct scan_key key = {
        .url = (char *)url, .duration = duration_secs, .hint = duration_hint,
        .lavf_index = key_track.lavf_index, .mkv_id = key_track.mkv_id,
        .ordinal = key_track.ordinal,
    };
    if (!scan_file_stamp(url, &key))
        reusable = false;
    if (reusable && scan_still_ready(&key)) {
        if (log)
            mp_verbose(log, "analysis: same file, the result stays\n");
        return;
    }

    /* Bump the generation up front so any in-flight coordinator/workers and
     * af-tap folds from the previous track self-cancel, and reset the visible
     * state to "decoding". */
    int new_gen = mak_waveform_begin_generation();
    scan_remember(reusable ? &key : NULL, new_gen);

    /* The length an axis grown from playback is laid on. A stream that opened
     * with none has none now either: what mpv says once it plays is the last
     * timestamp its cache reached (demux.c), a few seconds of a radio. The
     * analysis turned on by then lands where it does from the start. Once the
     * cache reached the end of the stream, that timestamp is its length. */
    double axis_secs = duration_secs;
    if (demuxer && demuxer->mak_duration_unknown) {
        struct demux_reader_state rs;
        demux_get_reader_state(demuxer, &rs);
        if (!rs.eof_cached)
            axis_secs = 0;
    }

    /* ── LIVE PCM (mak-pcm://<id>): roll, never re-open ─────────────────
     * The source is read once, by the player: a second open is refused and
     * would leave the analysis failed. It has no duration, so the waveform
     * rolls from the af-tap and the loudness scan reports unavailable.
     * Matched by scheme, whatever flags the stream sets. */
    const char *pcm_sep = strstr(url, "://");
    if (pcm_sep && mak_scan_scheme_is(url, pcm_sep, "mak-pcm")) {
        mak_waveform_arm_rolling(new_gen);
        return;
    }

    /* ── EXTERNAL audio track: grown from playback, never re-opened ───────
     * The player plays a track of another source (--audio-file): a re-open
     * of [url] would analyze the main file's audio, and the cache feed
     * refuses a stream of another demuxer. The waveform grows from playback
     * like a stream's, and the loudness scan reports unavailable. */
    struct mak_scan_track track;
    if (!scan_track_of(demuxer, audio, &track)) {
        if (log)
            mp_verbose(log, "analysis: external audio track, the waveform "
                       "grows from playback\n");
        if (axis_secs > 0)
            mak_waveform_arm_progressive(new_gen, axis_secs);
        else
            mak_waveform_arm_rolling(new_gen);
        return;
    }

    /* ── DESCRIPTOR (fd://N, fdclose://N: an Android content:// URI) ──────
     * FFmpeg cannot open these URLs. The coordinator and its workers read a
     * duplicate of the one the file keeps (g_held), with pread (see
     * mak_scan_open_source). A source that cannot be read ahead of time (a
     * pipe, or a platform without pread) grows from playback, and the
     * loudness scan reports unavailable. */
    int fd = -1;
    if (mak_scan_fd_num(url)) {
#if MAK_SCAN_FD_IO
        fd = mak_scan_file_fd(url, demuxer, log);
#else
        if (log)
            mp_warn(log, "analysis: a descriptor source is not decoded ahead "
                    "of time here, the waveform grows from playback\n");
#endif
        if (fd < 0) {
            if (axis_secs > 0)
                mak_waveform_arm_progressive(new_gen, axis_secs);
            else
                mak_waveform_arm_rolling(new_gen);
            return;
        }
    }

    /* ── NETWORK adaptive / non-seekable: arm DIRECTLY, never re-open ──────
     * mpv already classified the source (format name + is_network + seekable),
     * so do NOT spawn the coordinator probe for a network HLS/DASH transcode or
     * a non-seekable network stream. A probe would be a SECOND concurrent open
     * of the same live transcode: Jellyfin's DynamicHls kills+restarts the
     * transcode on each init-segment request, so the probe and the player's own
     * open kill each other → HTTP 500 → no waveform + playback desync.
     * arm_progressive/arm_rolling need nothing from a probe (the af-tap supplies
     * the sample rate per frame), only the duration axis mpv hands us. Keyed on
     * the lavf NAME, not is_network alone: a seekable network DIRECT-PLAY file
     * ("flac"/"mov"…) must still bulk-decode, so it falls through below. */
    const char *fn = format_name ? format_name : "";
    bool name_adaptive = strstr(fn, "dash") ||
                         strstr(fn, "hls")  ||
                         strstr(fn, "applehttp");
    const char *sep = strstr(url, "://");
    bool is_http = is_network && sep && (mak_scan_scheme_is(url, sep, "http") ||
                                         mak_scan_scheme_is(url, sep, "https"));

    /* ── HTTP stream with a length hint: decode it from the cache ─────────
     * A transcode a music server sends chunked, without byte ranges or a
     * length, cannot seek and has no duration at FILE_LOADED, although mpv
     * caches the whole of it in seconds (mpv_audio_kit #29). With the length
     * the client knows (the per-file option waveform-duration-hint), the
     * cache feed decodes it on that axis, as for a seekable HTTP file below,
     * instead of growing it from playback. Never re-opened: a second request
     * would start a second transcode. When the cache cannot be fed, the
     * waveform grows from playback on the same axis. mpv's own duration,
     * when it has one (a body with Content-Length from a server without
     * byte ranges), wins over the hint: the hint stands in for a length
     * mpv does not know, and the axis follows the stream. Not one lavf
     * estimated from the bitrate (an MP3 without a Xing header, a length
     * the server guessed, as Subsonic's estimateContentLength does): it
     * can be far off, and a short one cut the waveform. [seekable] is
     * the stream's own: a stream that only seeks with force-seekable
     * still takes this branch. */
    if (is_http && !name_adaptive && !seekable && duration_hint > 0) {
        bool estimated = demuxer && demuxer->mak_duration_estimated;
        double axis = axis_secs > 0 && !estimated ? axis_secs : duration_hint;
        if (!mak_feed_start(new_gen, demuxer, audio, axis, true, url,
                            &track, global, log))
            mak_waveform_arm_progressive(new_gen, axis);
        return;
    }

    if (is_network && (name_adaptive || !seekable)) {
        if (axis_secs > 0)
            mak_waveform_arm_progressive(new_gen, axis_secs);
        else
            mak_waveform_arm_rolling(new_gen);   /* unknown duration → roll */
        return;
    }

    /* Seekable HTTP file (a direct-play original): decode it from mpv's own
     * demuxer cache instead of downloading it a second time. Falls through
     * to the re-open when the cache cannot cover the whole file (see
     * mak_demux_feed_attach). SMB and other file-like schemes keep the
     * parallel decode, which is faster than their download. */
    if (is_http &&
        mak_feed_start(new_gen, demuxer, audio, duration_secs, false, url,
                       &track, global, log))
        return;

    /* Local file, or a seekable HTTP byte-range part (direct-play): hand to the
     * coordinator. It probes [url] with libav and BULK-decodes a complete
     * seekable file; a *local* adaptive source still routes to progressive via
     * the coordinator's own classification. Re-opening here is safe — a local
     * or static file has no transcode to kill. */
    struct coord_args *args = calloc(1, sizeof(*args));
    if (!args) {
        mak_scan_close_fd(fd);
        mak_scan_failed(new_gen);
        return;
    }
    args->url           = strdup(url);
    args->my_gen        = new_gen;
    args->duration_secs = duration_secs;
    args->track         = track;
    args->fd            = fd;
    if (!args->url) {
        mak_scan_close_fd(fd);
        free(args);
        mak_scan_failed(new_gen);
        return;
    }
    /* Snapshot mpv's network options now, on the core thread: the current
     * values include this file's file-local ones (Media headers), and the
     * detached coordinator must not read the core's config later. Keyed on
     * the URL scheme like the coordinator's own is_network, so a URL with no
     * demuxer yet still gets them; a local path and a descriptor need none. */
    if (global && fd < 0 && strstr(url, "://"))
        mp_setup_av_network_options(&args->net_opts, NULL, global, log);

    mp_thread t;
    mak_scan_thread_enter();
    if (mp_thread_create(&t, mak_scan_coordinator_thread, args) != 0) {
        mak_scan_thread_leave();
        mak_scan_close_fd(fd);
        av_dict_free(&args->net_opts);
        free(args->url);
        free(args);
        mak_waveform_mark_failed(new_gen);
        return;
    }
    mp_thread_detach(t);
}
