    /**
     * MAK_READ_ERROR_PATCH_V5 ─── an mpv_audio_kit extension
     * (libmpv-scripts patch_read_error.py). A libmpv without it has a
     * shorter struct, which ends at playlist_insert_num_entries. Read
     * these fields as far as the int64 property mak-end-file-fields says:
     * 7 here (4 up to libmpv-r29). A libmpv without that property
     * (libmpv-r20) has only
     * mak_read_error and mak_skipped_segments when it has the
     * demuxer-read-error property, else none of them.
     *
     * 1 if the reading of the file stopped on a read error (a connection
     * that dropped, a server that closed before the length it announced)
     * and not at the file's real end, 0 otherwise: the demuxer-read-error
     * property when the file was closed. Set for every reason; with
     * MPV_END_FILE_REASON_EOF it tells a truncated file from a complete
     * one, which the error field cannot (it is 0 for every EOF).
     */
    int mak_read_error;
    /**
     * MAK_READ_ERROR_PATCH_V5 ─── the segments of an HLS or DASH stream
     * lost to an error, in whole or in part: the demuxer-skipped-segments
     * property when the file was closed. 0 for every other format. See
     * mak_read_error for when the field exists.
     */
    int64_t mak_skipped_segments;
    /**
     * MAK_READ_ERROR_PATCH_V5 ─── the duration of the entry when the file
     * was closed, in seconds (the duration property then), or -1 when mpv
     * knew none: a live stream, a file that never opened. See
     * mak_read_error for when the field exists.
     *
     * With the position below, it reaches a client even for an entry that
     * opened and ended within one burst of events, which gets no change of
     * the duration or time-pos property (mpv sends property changes only
     * once its event queue is empty).
     */
    double mak_duration;
    /**
     * MAK_READ_ERROR_PATCH_V5 ─── the playback position of the entry when
     * the file was closed, in seconds (the time-pos property then, never
     * negative), or -1 when mpv knew none (a file that never opened). With
     * MPV_END_FILE_REASON_EOF it is where playback stopped, the end for a
     * whole file. See mak_read_error for when the field exists.
     */
    double mak_position;
    /**
     * MAK_READ_ERROR_PATCH_V5 ─── why the file failed to open, with
     * MPV_END_FILE_REASON_ERROR, 0 with every other reason or when mpv
     * knew no cause (patch_open_error.py sets it, the field is here so
     * the layout does not depend on that patch):
     *   1  the network: the host refused, reset or did not answer, a name
     *      that did not resolve, HTTP 429. The file may open once the
     *      network is back.
     *   2  the content: a missing file, HTTP 404 and the other 4xx but
     *      401 and 403, a file no demuxer recognized. Opening it again
     *      gives the same.
     *   3  blocked: HTTP 401 or 403, a certificate refused, a page in
     *      place of the file (a captive portal). It needs the user or the
     *      app (a login, a network that lets it through).
     *   4  the server: HTTP 500 and every other 5xx (FFmpeg gives them
     *      one code), which may pass (503) or may be the file itself (a
     *      transcode that failed).
     * Read it as far as mak-end-file-fields says (5 and up).
     */
    int mak_open_cause;
    /**
     * MAK_READ_ERROR_PATCH_V5 ─── the error code the open failed with,
     * where mak_open_cause is not 0: an FFmpeg AVERROR (a negative errno
     * of the platform or an FFERRTAG), or a negative errno of a local
     * file. For a log or a message, not for a decision: errno values
     * differ from one platform to the next. Read it as far as
     * mak-end-file-fields says (6 and up).
     */
    int mak_open_error;
    /**
     * MAK_READ_ERROR_PATCH_V5 ─── the seconds the server asked to wait
     * before the next request (the Retry-After of the reply that refused
     * the open, a 503 or a 429), 0 when it asked for none. A client that
     * opens the file again waits at least as long. Read it as far as
     * mak-end-file-fields says (7).
     */
    int64_t mak_open_retry_after;
