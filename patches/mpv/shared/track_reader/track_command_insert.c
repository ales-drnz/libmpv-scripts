/* MAK_TRACK_READER_PATCH_V5 ─── the commands that read and measure a track,
 * for player/command.c:
 *
 *   mak-track-open [exact] [entry] [url] [live]
 *                                 -> { status, id, entry, stream, rate,
 *                                      channels, offset, duration, seeks,
 *                                      stream_only, live, samples, growing }
 *   mak-track-read id first count -> { status, first, count, silent, end,
 *                                      data }
 *   mak-track-bins id first per_bin bins
 *                                 -> { status, first, per_bin, bins, min,
 *                                      max, rms }
 *   mak-track-measure id [until] [loudness]
 *                                 -> { status, samples, base, end, silences,
 *                                      energy, and with the loudness
 *                                      integrated_lufs, lra_lu, sample_peak,
 *                                      true_peak, gated_block_count }
 *   mak-track-growth id          -> { status, samples, growing }
 *   mak-track-close id
 *
 * [entry] is the id of a playlist entry, the one that plays for 0. One that
 * does not play yet is opened with its own options, on top of the player's
 * without those of the file that plays: headers never reach another server.
 * [url] is the address to open for it, when the client resolves its own.
 *
 * mak-track-measure decodes on for a quarter of a second at most, or to the
 * sample [until], and answers with how far it is. The client calls it again
 * until [end]; the silences, the energy and the loudness come with that last
 * answer. A track whose loudness cannot be measured has [loudness]
 * "unavailable" or "failed" in place of its values. mak-track-bins reads
 * what a measure kept, or decodes the samples on a reader that does not
 * measure.
 *
 * What the player downloads is read from its cache. No command waits for the
 * download: one that is short of it answers "pending" with what there is, and
 * the client asks for the rest later, from the first sample it does not have.
 * [stream_only] is a source that is never opened again.
 *
 * A radio or a stream on the air has no end to measure it to, and opens with
 * [live]=yes alone. It has no start to count from either: sample 0 is the
 * first one the cache has when the reader opens, a second later in a lossy
 * format whose decoder lacks what went before. A reader reads one stretch of
 * it, up to where something is missing, the clock of the stream jumps or the
 * format changes: it does not grow then, and the next one that opens begins
 * after that. What the cache drops meanwhile answers "not_kept".
 *
 * mak-track-growth tells how many samples are there, and whether more come;
 * it answers at once, also while the reader is busy.
 *
 * Asynchronous: the decode runs on a thread of the core's pool, with the core
 * unlocked, and mpv_abort_async_command stops it. mpv drops the result of a
 * command that fails, so these succeed and [status] says how it went:
 *
 *   ok
 *   pending      the download has not got there: with the samples, the bins
 *                or the count of the measure so far
 *   not_kept     the cache of a stream does not have the rest, and never
 *                will: with what there is before it
 *   cancelled    the client aborted the command
 *   closed       no reader has that id: closed, or its file went; no such
 *                entry
 *   loading      the entry has no track yet: its file loads, or the one
 *                before it still goes. A FILE_LOADED or an END_FILE follows
 *   busy         the reader is in use, or MAK_READERS are open already
 *   too_large    more than MAK_TRACK_MAX_BYTES in one answer
 *   no_track     no file is loaded, or it plays no audio
 *   external     the audio comes from a file of its own (audio-files)
 *   unseekable   a stream with no cache to read, or a live one that does not
 *                play yet or was not asked for: never opened twice
 *   not_measured bins past what is measured, or finer than what it kept
 *   misused      a read of a reader that measures
 *   failed       the source does not open, or stopped being readable
 *
 * [data] is Float32, interleaved, [count] samples long. [min], [max] and
 * [rms] are Float32, [bins] times the channels. [silences] is Int64, the
 * start and the end of each in samples; [energy] is Float32, 10 a second. */

/* 21.8 s of stereo at 48 kHz. The answer is copied once by the client. On the
 * web a copy of this size holds the page up. */
#ifdef __EMSCRIPTEN__
#define MAK_TRACK_MAX_BYTES (2 << 20)
#else
#define MAK_TRACK_MAX_BYTES (8 << 20)
#endif

static struct mak_reader_slot *track_slot(struct mak_core *core, int64_t id)
{
    for (int i = 0; i < MAK_READERS; i++) {
        if (core->readers[i].reader && core->readers[i].id == id)
            return &core->readers[i];
    }
    return NULL;
}

/* The options an entry will play with: those of the player as they are
 * outside of a file, and its own. In a config of its own, since those of the
 * player hold the options of the file that plays. */
static void entry_options(struct MPContext *mpctx, struct playlist_entry *e,
                          struct mak_reader_source *src)
{
    struct m_config *conf = m_config_new(NULL, mp_null_log, &mp_opt_root);
    mak_config_copy_base(conf, mpctx->mconfig);
    for (int n = 0; n < e->num_params; n++)
        m_config_set_option_cli(conf, e->params[n].name, e->params[n].value, 0);
    struct mpv_global global = *mpctx->global;
    global.config = conf->shadow;
    src->ac3drc = mak_scan_ac3drc(&global);
    if (src->from.fd < 0 && strstr(src->from.url, "://"))
        mp_setup_av_network_options(&src->from.net_opts, NULL, &global, mpctx->log);
    talloc_free(conf);
}

/* Reads [sh] from the cache of [demuxer], when that can give it. mpv takes
 * what came so far for the length of a stream that tells none: [hint] is. */
static void cache_source(struct demuxer *demuxer, struct sh_stream *sh,
                         double hint, bool live, struct mak_source_spec *from)
{
    from->par = mp_codec_params_to_av(sh->codec);
    from->format = strdup(demuxer->filetype ? demuxer->filetype : "");
    from->time_base = mp_get_codec_timebase(sh->codec);
    from->duration = MPMAX(demuxer->mak_duration_unknown ? hint
                                                         : demuxer->duration, 0);
    if (from->par && from->format)
        from->cursor = mak_cursor_new(demuxer, sh, live);
    from->live = live && from->cursor;
}

/* Whether [demuxer] has what is never opened twice: a second request would
 * start the transcode of an adaptive stream again. */
static bool opens_once(struct demuxer *demuxer)
{
    return demuxer->is_network &&
           (!demuxer->seekable || demuxer->partially_seekable ||
            mak_scan_adaptive(demuxer->filetype));
}

/* The one audio stream the prefetch of a file has. With several, which of
 * them will play is not known yet. */
static struct sh_stream *only_audio(struct demuxer *demuxer)
{
    struct sh_stream *found = NULL;
    for (int n = 0; n < demux_get_num_stream(demuxer); n++) {
        struct sh_stream *sh = demux_get_stream(demuxer, n);
        if (sh->type != STREAM_AUDIO)
            continue;
        if (found)
            return NULL;
        found = sh;
    }
    return found;
}

/* The source of an entry that does not play: what the prefetch downloads of
 * it, once that began. */
static const char *entry_source(struct MPContext *mpctx, uint64_t id,
                                const char *url, bool exact,
                                struct mak_reader_source *src)
{
    struct playlist_entry *e = NULL;
    for (int n = 0; n < mpctx->playlist->num_entries && !e; n++) {
        if (mpctx->playlist->entries[n]->id == id)
            e = mpctx->playlist->entries[n];
    }
    if (!e)
        return "closed";
    if (!url[0])
        url = e->filename;
    *src = (struct mak_reader_source){
        .from = {.fd = -1, .unknown = true,
                 .track = {.lavf_index = -1, .mkv_id = -1, .ordinal = -1,
                           .start_secs = NAN}},
        .exact = exact,
    };
    if (bstr_startswith0(bstr0(url), "mak-pcm://"))
        return "unseekable";
    if (mpctx->open_active && mpctx->open_for_prefetch &&
        mpctx->mak_prefetch_id == id && !mp_cancel_test(mpctx->open_cancel))
    {
        if (!atomic_load(&mpctx->open_done))
            return "loading";
        struct demuxer *ahead = mpctx->open_res_demuxer;
        double hint = 0;
        for (int n = 0; n < e->num_params; n++) {
            if (bstr_equals0(e->params[n].name, "waveform-duration-hint"))
                hint = bstrtod(e->params[n].value, NULL);
        }
        if (ahead && mak_demuxer_live(ahead) && !(hint > 0))
            return "unseekable";
        struct sh_stream *sh = ahead && ahead->is_network ? only_audio(ahead)
                                                          : NULL;
        if (sh && mak_scan_track_of(ahead, sh, &src->from.track) &&
            src->from.track.lavf_index >= 0)
        {
            cache_source(ahead, sh, hint, false, &src->from);
            src->from.unknown = false;
        }
        if (ahead && opens_once(ahead)) {
            if (src->from.cursor) {
                src->ac3drc = mak_scan_ac3drc(mpctx->global);
                return NULL;
            }
            mak_source_spec_free(&src->from);
            return "unseekable";
        }
        url = mpctx->open_url;
    }
    if (mak_scan_fd_num(url)) {
#if MAK_SCAN_FD_IO
        src->from.fd = mak_scan_file_fd(url, NULL, NULL);
#endif
        if (src->from.fd < 0)
            return "unseekable";
    }
    char *local = mp_file_url_to_filename(NULL, bstr0(url));
    src->from.url = strdup(local ? local : url);
    talloc_free(local);
    if (!src->from.url) {
        mak_source_spec_free(&src->from);
        return "failed";
    }
    entry_options(mpctx, e, src);
    return NULL;
}

/* What the analysis of the file that plays would open again (mak_scan.c),
 * by the same rules, after what its cache has. NULL and [src] filled, or the status that says why not. */
static const char *track_source(struct MPContext *mpctx, bool exact,
                                bool want_live, struct mak_reader_source *src)
{
    struct track *track = mpctx->current_track[0][STREAM_AUDIO];
    struct demuxer *demuxer = mpctx->demuxer;
    if (!mpctx->playback_initialized || !demuxer || !track || !track->stream ||
        !mpctx->stream_open_filename)
        return "no_track";
    *src = (struct mak_reader_source){
        .from.fd = -1, .exact = exact, .ac3drc = mak_scan_ac3drc(mpctx->global),
    };
    if (!mak_scan_track_of(demuxer, track->stream, &src->from.track))
        return "external";
    int live = 0;
    mp_property_source_live(mpctx, NULL, M_PROPERTY_GET, &live);
    if (live && !want_live)
        return "unseekable";
    /* The cache gives the packets as lavf read them. */
    if (demuxer->is_network && src->from.track.lavf_index >= 0)
        cache_source(demuxer, track->stream,
                     mpctx->opts->mak_waveform_duration_hint, live, &src->from);
    if (live || opens_once(demuxer)) {
        if (src->from.cursor)
            return NULL;
        mak_source_spec_free(&src->from);
        return "unseekable";
    }
    char *local = mp_file_url_to_filename(NULL,
                                          bstr0(mpctx->stream_open_filename));
    const char *url = local ? local : mpctx->stream_open_filename;
    const char *status = NULL;
    if (mak_scan_fd_num(url)) {
#if MAK_SCAN_FD_IO
        src->from.fd = mak_scan_file_fd(url, demuxer, NULL);
#endif
        if (src->from.fd < 0)
            status = "unseekable";
    }
    if (!status) {
        src->from.url = strdup(url);
        if (!src->from.url)
            status = "failed";
    }
    if (!status && src->from.fd < 0 && strstr(url, "://"))
        mp_setup_av_network_options(&src->from.net_opts, NULL, mpctx->global,
                                    mpctx->log);
    if (status)
        mak_source_spec_free(&src->from);
    talloc_free(local);
    return status;
}

/* Whether [entry], the one that plays for 0, has no track yet but is about
 * to. mpv names a file as the one that plays long before it opened, and
 * still names it while it goes for the next. */
static bool entry_loads(struct MPContext *mpctx, uint64_t entry)
{
    if (mpctx->playing && (!entry || entry == mpctx->playing->id))
        return mpctx->stop_play || !mpctx->playback_initialized;
    return !entry && !mpctx->playing && mpctx->playlist->current &&
           mpctx->stop_play != PT_STOP;
}

static const char *track_status(enum mak_read_result res, struct mak_reader *r)
{
    switch (res) {
    case MAK_READ_OK:         return "ok";
    case MAK_READ_CANCELLED:  return mak_reader_closed(r) ? "closed"
                                                          : "cancelled";
    case MAK_READ_UNSEEKABLE: return "unseekable";
    case MAK_READ_MISUSED:    return "misused";
    case MAK_READ_PENDING:    return "pending";
    case MAK_READ_NOT_KEPT:   return "not_kept";
    default:                  return "failed";
    }
}

static void add_growth(struct mpv_node *out, struct mak_reader *r)
{
    int64_t samples;
    bool growing = mak_reader_growth(r, &samples);
    node_map_add_int64(out, "samples", samples);
    node_map_add_flag(out, "growing", growing);
}

static void cmd_mak_track_open(void *p)
{
    struct mp_cmd_ctx *cmd = p;
    struct MPContext *mpctx = cmd->mpctx;
    struct mak_core *core = mpctx->global->mak_core;
    struct mpv_node *out = &cmd->result;
    node_init(out, MPV_FORMAT_NODE_MAP, NULL);

    struct mak_reader_slot *slot = NULL;
    for (int i = 0; i < MAK_READERS && !slot; i++) {
        if (!core->readers[i].reader)
            slot = &core->readers[i];
    }
    struct mak_reader_source src;
    bool exact = cmd->args[0].v.b;
    uint64_t playing = mpctx->playing ? mpctx->playing->id : 0;
    uint64_t entry = cmd->args[1].v.i64 ? cmd->args[1].v.i64 : playing;
    const char *status = !slot ? "busy"
        : entry_loads(mpctx, cmd->args[1].v.i64) ? "loading"
        : entry == playing ? track_source(mpctx, exact, cmd->args[3].v.b, &src)
        : entry_source(mpctx, entry, cmd->args[2].v.s, exact, &src);
    if (status) {
        node_map_add_string(out, "status", status);
        return;
    }
    bool stream_only = !src.from.url, live = src.from.live;
    struct mak_reader *r = mak_reader_new(src);
    if (!r) {
        node_map_add_string(out, "status", "failed");
        return;
    }
    /* In the table from here, so that the end of the file closes it. */
    int64_t id = ++core->reader_id;
    *slot = (struct mak_reader_slot){
        .reader = mak_reader_ref(r), .id = id, .entry = entry, .busy = true,
    };

    mp_core_unlock(mpctx);
    mak_scan_thread_enter();
    enum mak_read_result res = mak_reader_open(r, cmd->abort->cancel);
    mak_scan_thread_leave();
    mp_core_lock(mpctx);

    if (res == MAK_READ_OK && mak_reader_closed(r))
        res = MAK_READ_CANCELLED;
    node_map_add_string(out, "status", track_status(res, r));
    slot = track_slot(core, id);
    if (slot && res == MAK_READ_OK) {
        slot->busy = false;
    } else if (slot) {
        mak_reader_unref(slot->reader);
        *slot = (struct mak_reader_slot){0};
    }
    if (res == MAK_READ_OK) {
        struct mak_reader_info info = mak_reader_info(r);
        node_map_add_int64(out, "id", id);
        node_map_add_int64(out, "entry", entry);
        node_map_add_int64(out, "stream", info.stream);
        node_map_add_double(out, "duration", info.duration);
        node_map_add_int64(out, "rate", info.rate);
        node_map_add_int64(out, "channels", info.channels);
        node_map_add_int64(out, "offset", info.offset);
        node_map_add_flag(out, "seeks", info.seeks);
        node_map_add_flag(out, "stream_only", stream_only);
        node_map_add_flag(out, "live", live);
        add_growth(out, r);
    }
    mak_reader_unref(r);
}

/* The reader a command works with, busy until track_done, or NULL and [out]
 * filled with the status that says why not. */
static struct mak_reader *track_take(struct mak_core *core, int64_t id,
                                     struct mpv_node *out)
{
    node_init(out, MPV_FORMAT_NODE_MAP, NULL);
    struct mak_reader_slot *slot = track_slot(core, id);
    if (!slot || slot->busy) {
        node_map_add_string(out, "status", slot ? "busy" : "closed");
        return NULL;
    }
    slot->busy = true;
    return mak_reader_ref(slot->reader);
}

/* Ends what track_take began, with the core locked, and says how it went.
 * True when the answer goes on with the result, or a part of it. */
static bool track_done(struct mak_core *core, int64_t id, struct mak_reader *r,
                       enum mak_read_result res, struct mpv_node *out)
{
    struct mak_reader_slot *slot = track_slot(core, id);
    if (slot)
        slot->busy = false;
    else if (res == MAK_READ_OK)
        res = MAK_READ_CANCELLED;   /* closed meanwhile */
    node_map_add_string(out, "status",
                        !slot ? "closed" : track_status(res, r));
    return res == MAK_READ_OK || (slot && (res == MAK_READ_PENDING ||
                                           res == MAK_READ_NOT_KEPT));
}

static void add_bytes(struct mpv_node *out, const char *key, void *data,
                      size_t size)
{
    struct mpv_byte_array *ba =
        node_map_add(out, key, MPV_FORMAT_BYTE_ARRAY)->u.ba;
    ba->data = talloc_steal(ba, data);
    ba->size = size;
}

static void cmd_mak_track_read(void *p)
{
    struct mp_cmd_ctx *cmd = p;
    struct MPContext *mpctx = cmd->mpctx;
    struct mak_core *core = mpctx->global->mak_core;
    int64_t id = cmd->args[0].v.i64;
    int64_t first = cmd->args[1].v.i64, count = cmd->args[2].v.i64;
    struct mpv_node *out = &cmd->result;
    struct mak_reader *r = track_take(core, id, out);
    if (!r)
        return;
    size_t sample = mak_reader_info(r).channels * sizeof(float);
    int64_t got, silent;
    bool end;
    void *data = NULL;
    enum mak_read_result res = MAK_READ_OK;
    bool fits = count <= MAK_TRACK_MAX_BYTES / (int64_t)sample;
    if (fits) {
        mp_core_unlock(mpctx);
        mak_scan_thread_enter();
        data = talloc_size(NULL, count * sample);
        res = mak_reader_read(r, first, count, cmd->abort->cancel, data, &got,
                              &silent, &end);
        mak_scan_thread_leave();
        mp_core_lock(mpctx);
    }
    if (!fits) {
        track_slot(core, id)->busy = false;
        node_map_add_string(out, "status", "too_large");
    } else if (track_done(core, id, r, res, out)) {
        node_map_add_int64(out, "first", first);
        node_map_add_int64(out, "count", got);
        node_map_add_int64(out, "silent", silent);
        node_map_add_flag(out, "end", end);
        add_bytes(out, "data", data, got * sample);
        data = NULL;
    }
    talloc_free(data);
    mak_reader_unref(r);
}

static void cmd_mak_track_bins(void *p)
{
    struct mp_cmd_ctx *cmd = p;
    struct MPContext *mpctx = cmd->mpctx;
    struct mak_core *core = mpctx->global->mak_core;
    int64_t id = cmd->args[0].v.i64, first = cmd->args[1].v.i64;
    int64_t per_bin = cmd->args[2].v.i64;
    int bins = cmd->args[3].v.i64;
    struct mpv_node *out = &cmd->result;
    struct mak_reader *r = track_take(core, id, out);
    if (!r)
        return;
    size_t bin = mak_reader_info(r).channels * sizeof(float);
    if (bins > MAK_TRACK_MAX_BYTES / 3 / (int64_t)bin) {
        track_slot(core, id)->busy = false;
        node_map_add_string(out, "status", "too_large");
        mak_reader_unref(r);
        return;
    }
    mp_core_unlock(mpctx);
    mak_scan_thread_enter();
    float *v[3];
    for (int i = 0; i < 3; i++)
        v[i] = talloc_size(NULL, bins * bin);
    int got = 0;
    enum mak_read_result res = MAK_READ_OK;
    const struct mak_levels *l = mak_reader_levels(r);
    if (l)
        got = mak_levels_bins(l, first, per_bin, bins, v[0], v[1], v[2]);
    else
        res = mak_reader_bins(r, first, per_bin, bins, cmd->abort->cancel,
                              v[0], v[1], v[2], &got);
    bool missing = l && (got < 0 || (got < bins && !l->ended));
    mak_scan_thread_leave();
    mp_core_lock(mpctx);

    if (missing) {
        struct mak_reader_slot *slot = track_slot(core, id);
        if (slot)
            slot->busy = false;
        node_map_add_string(out, "status", slot ? "not_measured" : "closed");
    } else if (track_done(core, id, r, res, out)) {
        node_map_add_int64(out, "first", first);
        node_map_add_int64(out, "per_bin", per_bin);
        node_map_add_int64(out, "bins", got);
        static const char *const keys[] = {"min", "max", "rms"};
        for (int i = 0; i < 3; i++) {
            add_bytes(out, keys[i], v[i], got * bin);
            v[i] = NULL;
        }
    }
    for (int i = 0; i < 3; i++)
        talloc_free(v[i]);
    mak_reader_unref(r);
}

static void cmd_mak_track_measure(void *p)
{
    struct mp_cmd_ctx *cmd = p;
    struct MPContext *mpctx = cmd->mpctx;
    struct mak_core *core = mpctx->global->mak_core;
    int64_t id = cmd->args[0].v.i64;
    struct mpv_node *out = &cmd->result;
    struct mak_reader *r = track_take(core, id, out);
    if (!r)
        return;

    mp_core_unlock(mpctx);
    mak_scan_thread_enter();
    enum mak_read_result res =
        mak_reader_measure(r, cmd->args[1].v.i64, 0.25, cmd->args[2].v.b,
                           cmd->abort->cancel);
    /* Only this command touches the levels while the reader is busy. */
    const struct mak_levels *l = mak_reader_levels(r);
    int64_t *silences = NULL;
    float *energy = NULL;
    if (res == MAK_READ_OK && l->ended) {
        silences = talloc_array(NULL, int64_t, l->silences * 2);
        for (int i = 0; i < l->silences; i++) {
            silences[i * 2] = l->silence[i].start;
            silences[i * 2 + 1] = l->silence[i].end;
        }
        energy = talloc_memdup(NULL, l->energy, l->energies * sizeof(float));
    }
    mak_scan_thread_leave();
    mp_core_lock(mpctx);

    /* The first call can come before the first packet. */
    if (track_done(core, id, r, res, out) && l) {
        node_map_add_int64(out, "samples", l->total);
        node_map_add_int64(out, "base", l->base);
        node_map_add_flag(out, "end", l->ended);
        if (l->ended) {
            add_bytes(out, "silences", silences,
                      l->silences * 2 * sizeof(int64_t));
            add_bytes(out, "energy", energy, l->energies * sizeof(float));
            silences = NULL;
            energy = NULL;
        }
        struct mak_loud loud = mak_reader_loudness(r);
        if (l->ended && cmd->args[2].v.b && loud.state != MAK_LOUD_READY) {
            node_map_add_string(out, "loudness",
                                loud.state == MAK_LOUD_UNAVAILABLE
                                    ? "unavailable" : "failed");
        }
        if (l->ended && loud.state == MAK_LOUD_READY) {
            node_map_add_double(out, "integrated_lufs", loud.integrated_lufs);
            node_map_add_double(out, "lra_lu", loud.lra_lu);
            node_map_add_double(out, "sample_peak", loud.sample_peak);
            node_map_add_double(out, "true_peak", loud.true_peak);
            node_map_add_int64(out, "gated_block_count",
                               loud.gated_block_count);
        }
    }
    talloc_free(silences);
    talloc_free(energy);
    mak_reader_unref(r);
}

static void cmd_mak_track_growth(void *p)
{
    struct mp_cmd_ctx *cmd = p;
    struct mpv_node *out = &cmd->result;
    node_init(out, MPV_FORMAT_NODE_MAP, NULL);
    struct mak_reader_slot *slot =
        track_slot(cmd->mpctx->global->mak_core, cmd->args[0].v.i64);
    /* One that opens has no length yet, and its id is not out. */
    if (!slot) {
        node_map_add_string(out, "status", "closed");
        return;
    }
    node_map_add_string(out, "status", "ok");
    add_growth(out, slot->reader);
}

static void cmd_mak_track_close(void *p)
{
    struct mp_cmd_ctx *cmd = p;
    struct mak_core *core = cmd->mpctx->global->mak_core;
    struct mak_reader_slot *slot = track_slot(core, cmd->args[0].v.i64);
    if (!slot)
        return;
    mak_reader_close(slot->reader);
    mak_reader_unref(slot->reader);
    *slot = (struct mak_reader_slot){0};
}

