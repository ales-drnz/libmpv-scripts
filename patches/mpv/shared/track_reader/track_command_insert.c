/* MAK_TRACK_READER_PATCH_V1 ─── the commands that read the samples of the
 * track that plays, for player/command.c:
 *
 *   mak-track-open [exact]           -> { status, id, rate, channels, offset,
 *                                         seeks }
 *   mak-track-read id first count    -> { status, first, count, silent, end,
 *                                         data }
 *   mak-track-close id
 *
 * Asynchronous: the decode runs on a thread of the core's pool, with the core
 * unlocked, and mpv_abort_async_command stops it. mpv drops the result of a
 * command that fails, so these succeed and [status] says how it went:
 *
 *   ok
 *   cancelled   the client aborted the command
 *   closed      no reader has that id: closed, or its file went
 *   busy        the reader is in use, or the player has two open already
 *   too_large   more than MAK_TRACK_MAX_BYTES in one read
 *   no_track    no file is loaded, or it plays no audio
 *   external    the audio comes from a file of its own (audio-files)
 *   unseekable  a live or adaptive source, which is never opened twice
 *   failed      the source does not open, or stopped being readable
 *
 * [data] is Float32, interleaved, [count] samples long. */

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

/* What the analysis of the file that plays would open again (mak_scan.c),
 * by the same rules. NULL and [src] filled, or the status that says why not. */
static const char *track_source(struct MPContext *mpctx, bool exact,
                                struct mak_reader_source *src)
{
    struct track *track = mpctx->current_track[0][STREAM_AUDIO];
    struct demuxer *demuxer = mpctx->demuxer;
    if (!mpctx->playback_initialized || !demuxer || !track || !track->stream ||
        !mpctx->stream_open_filename)
        return "no_track";
    *src = (struct mak_reader_source){.fd = -1, .exact = exact};
    if (!mak_scan_track_of(demuxer, track->stream, &src->track))
        return "external";
    const char *type = demuxer->filetype ? demuxer->filetype : "";
    if (bstr_startswith0(bstr0(mpctx->stream_open_filename), "mak-pcm://") ||
        (demuxer->is_network &&
         (!demuxer->seekable || demuxer->partially_seekable ||
          strstr(type, "dash") || strstr(type, "hls"))))
        return "unseekable";
    char *local = mp_file_url_to_filename(NULL,
                                          bstr0(mpctx->stream_open_filename));
    const char *url = local ? local : mpctx->stream_open_filename;
    const char *status = NULL;
    if (mak_scan_fd_num(url)) {
#if MAK_SCAN_FD_IO
        src->fd = mak_scan_file_fd(url, demuxer, NULL);
#endif
        if (src->fd < 0)
            status = "unseekable";
    }
    if (!status) {
        src->url = strdup(url);
        if (!src->url)
            status = "failed";
    }
    if (!status && src->fd < 0 && strstr(url, "://"))
        mp_setup_av_network_options(&src->net_opts, NULL, mpctx->global,
                                    mpctx->log);
    if (status)
        mak_scan_close_fd(src->fd);
    src->ac3drc = mak_scan_ac3drc(mpctx->global);
    talloc_free(local);
    return status;
}

static const char *track_status(enum mak_read_result res, struct mak_reader *r)
{
    switch (res) {
    case MAK_READ_OK:         return "ok";
    case MAK_READ_CANCELLED:  return mak_reader_closed(r) ? "closed"
                                                          : "cancelled";
    case MAK_READ_UNSEEKABLE: return "unseekable";
    default:                  return "failed";
    }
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
    const char *status = slot ? track_source(mpctx, cmd->args[0].v.b, &src)
                              : "busy";
    if (status) {
        node_map_add_string(out, "status", status);
        return;
    }
    struct mak_reader *r = mak_reader_new(src);
    if (!r) {
        node_map_add_string(out, "status", "failed");
        return;
    }
    /* In the table from here, so that the end of the file closes it. */
    int64_t id = ++core->reader_id;
    *slot = (struct mak_reader_slot){
        .reader = mak_reader_ref(r), .id = id, .busy = true,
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
        node_map_add_int64(out, "rate", info.rate);
        node_map_add_int64(out, "channels", info.channels);
        node_map_add_int64(out, "offset", info.offset);
        node_map_add_flag(out, "seeks", info.seeks);
    }
    mak_reader_unref(r);
}

static void cmd_mak_track_read(void *p)
{
    struct mp_cmd_ctx *cmd = p;
    struct MPContext *mpctx = cmd->mpctx;
    struct mak_core *core = mpctx->global->mak_core;
    int64_t id = cmd->args[0].v.i64;
    int64_t first = cmd->args[1].v.i64, count = cmd->args[2].v.i64;
    struct mpv_node *out = &cmd->result;
    node_init(out, MPV_FORMAT_NODE_MAP, NULL);

    struct mak_reader_slot *slot = track_slot(core, id);
    int channels = slot && !slot->busy
                 ? mak_reader_info(slot->reader).channels : 0;
    const char *status = !slot ? "closed" : slot->busy ? "busy" : NULL;
    size_t sample = channels * sizeof(float);
    if (!status && count > MAK_TRACK_MAX_BYTES / (int64_t)sample)
        status = "too_large";
    if (status) {
        node_map_add_string(out, "status", status);
        return;
    }
    struct mak_reader *r = mak_reader_ref(slot->reader);
    slot->busy = true;

    mp_core_unlock(mpctx);
    mak_scan_thread_enter();
    int64_t got, silent;
    bool end;
    void *data = talloc_size(NULL, count * sample);
    enum mak_read_result res = mak_reader_read(r, first, count,
                                               cmd->abort->cancel, data,
                                               &got, &silent, &end);
    mak_scan_thread_leave();
    mp_core_lock(mpctx);

    slot = track_slot(core, id);
    if (slot)
        slot->busy = false;
    if (res == MAK_READ_OK && mak_reader_closed(r))
        res = MAK_READ_CANCELLED;
    node_map_add_string(out, "status", track_status(res, r));
    if (res == MAK_READ_OK) {
        node_map_add_int64(out, "first", first);
        node_map_add_int64(out, "count", got);
        node_map_add_int64(out, "silent", silent);
        node_map_add_flag(out, "end", end);
        struct mpv_byte_array *ba =
            node_map_add(out, "data", MPV_FORMAT_BYTE_ARRAY)->u.ba;
        ba->data = talloc_steal(ba, data);
        ba->size = got * sample;
        data = NULL;
    }
    talloc_free(data);
    mak_reader_unref(r);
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

