/* MAK_WAVEFORM_PATCH_V5 ─── the reader of the waveform: the
 * waveform-data node and the progress of a decode. */
#include "audio/mak_waveform_internal.h"

static const char *state_string(enum mak_wave_state s)
{
    switch (s) {
        case MAK_WAVE_DECODING:    return "decoding";
        case MAK_WAVE_READY:       return "ready";
        case MAK_WAVE_FAILED:      return "failed";
        case MAK_WAVE_PROGRESSIVE: return "progressive";
        case MAK_WAVE_ROLLING:     return "rolling";
        case MAK_WAVE_IDLE:
        default:                   return "idle";
    }
}

/* Decode progress [0,1] of an in-flight BULK scan, for the loudness reader to
 * surface as its "scanning" fraction (both ride the same decode pass). The
 * sealed-bin fraction while DECODING, 1.0 once the envelope is READY (so the
 * brief window between the waveform commit and the loudness merge still reads
 * ~done), 0 otherwise. References no loudness symbol. */
double mak_waveform_decode_fraction(struct mak_analysis *an)
{
    double f = 0.0;
    mp_mutex_lock(&an->wave_lock);
    if (an->wave.state == MAK_WAVE_DECODING && an->wave.bins > 0)
        f = (double)an->wave.coverage_bins / (double)an->wave.bins;
    else if (an->wave.fed && an->wave.state == MAK_WAVE_PROGRESSIVE &&
             an->wave.bins > 0)
        f = (double)an->wave.valid_bins / (double)an->wave.bins;
    else if (an->wave.state == MAK_WAVE_READY)
        f = 1.0;
    mp_mutex_unlock(&an->wave_lock);
    if (f < 0.0) f = 0.0;
    if (f > 1.0) f = 1.0;
    return f;
}

int mak_waveform_read(struct mak_analysis *an, struct mpv_node *out)
{
    if (!out) return -1;

    mp_mutex_lock(&an->wave_lock);
    enum mak_wave_state state = an->wave.state;
    /* The process is ending: the threads stopped where they were, and
     * nothing will finish what they left. */
    if (atomic_load(&mak_analysis_exiting))
        state = MAK_WAVE_IDLE;
    int64_t duration_us = an->wave.duration_us;
    int64_t range_start_us = 0;
    int64_t range_end_us   = 0;
    int     roll_lead      = 0;  /* ROLLING: leading not-yet-filled bins to skip */
    bool    has_data    = (state == MAK_WAVE_READY ||
                           state == MAK_WAVE_PROGRESSIVE ||
                           state == MAK_WAVE_ROLLING ||
                           /* BULK mid-decode: the live publish loop has
                            * attached a partial buffer. valid_bins
                            * is 0, so the snapshot below emits the full axis and
                            * the per-bin "filled" mask marks the sealed bins. */
                           (state == MAK_WAVE_DECODING && an->wave.bins_min));
    /* Live decode progress for the new property keys (snapshot under the lock). */
    int     snap_coverage   = an->wave.coverage_bins;
    int     snap_total_bins = an->wave.bins;
    /* A cache-fed pass decodes the whole file and turns READY at its end,
     * like the bulk decode: it reads as a decode, with the bins it reached
     * as its coverage (as in mak_waveform_decode_fraction), so a reader
     * tells its partial envelopes from the final one, and from an envelope
     * that grows from playback and never ends. */
    if (an->wave.fed && state == MAK_WAVE_PROGRESSIVE) {
        state = MAK_WAVE_DECODING;
        snap_coverage = an->wave.valid_bins;
    }

    /* ROLLING has no total. The axis is derived straight from the bin grid so
     * it is bin-quantized and stable across polls: the surfaced window starts
     * at the first FILLED bin (roll_base_bin + roll_lead) and spans the held
     * bins, each MAK_WAVE_ROLL_BIN_US wide. Integer math (no float * 1e6)
     * guarantees duration_us == held*BIN_US exactly and duration/bins == 0.04
     * in the wrapper — no rounding drift.
     *
     * No start-time rebase is needed: mpv applies its ts_offset
     * (= -demuxer->start_time under the default --rebase-start-time) on the
     * demuxer OUTPUT — to both the packets fed to the decoder (demux.c
     * dequeue_packet) and the seek ranges from demux_get_reader_state — so
     * the af-tap frame PTS that build these bins, the cache begin/end that
     * evict them, and the wrapper playhead (time-pos) are ALL already on the
     * same rebased timeline. The bin grid therefore matches time-pos directly.
     * The demuxer's cache begin/end are used only to evict, never the axis. */
    if (state == MAK_WAVE_ROLLING) {
        /* Skip leading not-yet-filled bins. The demuxer's seekable-range begin
         * can sit a bin or two before the first audio we have actually folded
         * (e.g. AAC decoder delay ≈ 0.05 s), which would otherwise render as an
         * empty gap at the window's left edge. Anchor the surfaced window at
         * the first filled bin; interior gaps (filled==0) are kept as-is. */
        if (an->wave.bins_filled) {
            while (roll_lead < an->wave.valid_bins &&
                   !an->wave.bins_filled[roll_lead])
                roll_lead++;
        }
        int held = an->wave.valid_bins - roll_lead;
        if (held < 0) held = 0;
        range_start_us =
            (an->wave.roll_base_bin + roll_lead) * MAK_WAVE_ROLL_BIN_US;
        range_end_us =
            (an->wave.roll_base_bin + an->wave.valid_bins) * MAK_WAVE_ROLL_BIN_US;
        duration_us = (int64_t)held * MAK_WAVE_ROLL_BIN_US;
    }

    /* Snapshot the bin data so the lock can be released before we
     * touch talloc (which can call into the allocator). */
    int      snap_bins = 0;
    float   *snap_min  = NULL;
    float   *snap_max  = NULL;
    float   *snap_rms  = NULL;
    uint8_t *snap_fill = NULL;

    if (has_data) {
        /* ROLLING emits exactly the held window [0, valid_bins) — that IS the
         * cached span, placed in absolute time via range_*_us. BULK trims to
         * valid_bins — drops the flat dead tail left by a duration overshoot.
         * PROGRESSIVE and BULK-while-DECODING must emit the FULL bin axis: the
         * not-yet-filled bins (filled == 0) are what lets the renderer map the
         * covered region and draw the rest as a baseline. So trim for ROLLING
         * and BULK-READY (valid_bins set), full axis otherwise.
         *
         * ROLLING anchors the surfaced window at the first FILLED bin: roll_lead
         * leading empties were counted above, so emit exactly the held span
         * [roll_lead, valid_bins) and shift the copy by off == roll_lead so the
         * emitted bins line up with range_start_us (held * BIN == duration_us,
         * one bin == 0.04 s exactly). Interior gaps (filled==0 past roll_lead)
         * are preserved. BULK/PROGRESSIVE start at bin 0 (off == 0). */
        int off = an->wave.rolling ? roll_lead : 0;
        int b = an->wave.rolling
                ? (an->wave.valid_bins - roll_lead)
                : ((!an->wave.progressive &&
                    an->wave.valid_bins > 0 && an->wave.valid_bins <= an->wave.bins)
                   ? an->wave.valid_bins : an->wave.bins);
        if (b > 0 && an->wave.bins_min && an->wave.bins_max) {
            snap_min  = av_malloc((size_t)b * sizeof(float));
            snap_max  = av_malloc((size_t)b * sizeof(float));
            snap_rms  = av_malloc((size_t)b * sizeof(float));
            snap_fill = av_malloc((size_t)b);   /* one byte per bin */
            if (snap_min && snap_max && snap_rms && snap_fill) {
                memcpy(snap_min, an->wave.bins_min + off, (size_t)b * sizeof(float));
                memcpy(snap_max, an->wave.bins_max + off, (size_t)b * sizeof(float));
                /* Energy cells → RMS here, so only the mean square leaves
                 * the lock. A bin with no samples reads 0. */
                for (int k = 0; k < b; k++)
                    snap_rms[k] = (an->wave.bins_sq && an->wave.bins_n)
                        ? mak_bin_rms(an->wave.bins_sq[off + k],
                                      an->wave.bins_n[off + k])
                        : 0.0f;
                /* "filled" lets the UI tell "not yet covered" (0) from
                 * "covered + silent" (1). All paths track it per bin now
                 * (BULK fills it as each region seals), so copy it through;
                 * fall back to all-1 only if somehow absent. */
                if (an->wave.bins_filled)
                    memcpy(snap_fill, an->wave.bins_filled + off, (size_t)b);
                else
                    memset(snap_fill, 1, (size_t)b);
                snap_bins = b;
            }
        }
    }
    mp_mutex_unlock(&an->wave_lock);

    /* Decode progress [0,1]: the sealed-bin fraction while DECODING, 1.0 once
     * READY, 0 otherwise. Mirrors mak_waveform_decode_fraction(). */
    double progress = 0.0;
    if (state == MAK_WAVE_DECODING && snap_total_bins > 0)
        progress = (double)snap_coverage / (double)snap_total_bins;
    else if (state == MAK_WAVE_READY)
        progress = 1.0;
    if (progress < 0.0) progress = 0.0;
    if (progress > 1.0) progress = 1.0;

    bool emit_data = has_data && snap_min && snap_max && snap_rms &&
                     snap_fill && snap_bins > 0;

    /* Top-level map:
     * { state, duration_us, min, max, filled, range_start_us, range_end_us,
     *   coverage_bins, total_bins, progress, rms }.
     * The range_* keys carry the absolute media placement of a ROLLING
     * window; they are 0 for the other states. "rms" is last so a reader
     * indexing the older keys by position keeps working. */
    struct mpv_node_list *list = talloc_zero(NULL, struct mpv_node_list);
    list->num    = 11;
    list->keys   = talloc_array(list, char *, 11);
    list->values = talloc_array(list, struct mpv_node, 11);

    list->keys[0] = talloc_strdup(list, "state");
    list->values[0] = (struct mpv_node){
        .format = MPV_FORMAT_STRING,
        .u.string = talloc_strdup(list, state_string(state))};
    list->keys[1] = talloc_strdup(list, "duration_us");
    list->values[1] = (struct mpv_node){
        .format = MPV_FORMAT_INT64, .u.int64 = duration_us};

    struct mpv_byte_array *ba_min = talloc_zero(list, struct mpv_byte_array);
    struct mpv_byte_array *ba_max = talloc_zero(list, struct mpv_byte_array);
    if (emit_data) {
        size_t bytes = (size_t)snap_bins * sizeof(float);
        ba_min->data = talloc_size(ba_min, bytes);
        ba_min->size = bytes;
        memcpy(ba_min->data, snap_min, bytes);
        ba_max->data = talloc_size(ba_max, bytes);
        ba_max->size = bytes;
        memcpy(ba_max->data, snap_max, bytes);
    }
    list->keys[2] = talloc_strdup(list, "min");
    list->values[2] = (struct mpv_node){
        .format = MPV_FORMAT_BYTE_ARRAY, .u.ba = ba_min};
    list->keys[3] = talloc_strdup(list, "max");
    list->values[3] = (struct mpv_node){
        .format = MPV_FORMAT_BYTE_ARRAY, .u.ba = ba_max};

    struct mpv_byte_array *ba_fill = talloc_zero(list, struct mpv_byte_array);
    if (emit_data) {
        ba_fill->data = talloc_size(ba_fill, (size_t)snap_bins);
        ba_fill->size = (size_t)snap_bins;
        memcpy(ba_fill->data, snap_fill, (size_t)snap_bins);
    }
    list->keys[4] = talloc_strdup(list, "filled");
    list->values[4] = (struct mpv_node){
        .format = MPV_FORMAT_BYTE_ARRAY, .u.ba = ba_fill};

    list->keys[5] = talloc_strdup(list, "range_start_us");
    list->values[5] = (struct mpv_node){
        .format = MPV_FORMAT_INT64, .u.int64 = range_start_us};
    list->keys[6] = talloc_strdup(list, "range_end_us");
    list->values[6] = (struct mpv_node){
        .format = MPV_FORMAT_INT64, .u.int64 = range_end_us};

    /* Live decode progress. coverage_bins / total_bins is the sealed-bin
     * fraction of a BULK decode (4 worker regions fill in parallel), or the
     * bins a cache-fed pass reached; progress mirrors it as a convenience
     * double (1.0 at ready). All 0 / 1.0 outside DECODING. */
    list->keys[7] = talloc_strdup(list, "coverage_bins");
    list->values[7] = (struct mpv_node){
        .format = MPV_FORMAT_INT64, .u.int64 = snap_coverage};
    list->keys[8] = talloc_strdup(list, "total_bins");
    list->values[8] = (struct mpv_node){
        .format = MPV_FORMAT_INT64, .u.int64 = snap_total_bins};
    list->keys[9] = talloc_strdup(list, "progress");
    list->values[9] = (struct mpv_node){
        .format = MPV_FORMAT_DOUBLE, .u.double_ = progress};

    /* Per-bin RMS of the mono signal, same length and indexing as min/max. */
    struct mpv_byte_array *ba_rms = talloc_zero(list, struct mpv_byte_array);
    if (emit_data) {
        size_t bytes = (size_t)snap_bins * sizeof(float);
        ba_rms->data = talloc_size(ba_rms, bytes);
        ba_rms->size = bytes;
        memcpy(ba_rms->data, snap_rms, bytes);
    }
    list->keys[10] = talloc_strdup(list, "rms");
    list->values[10] = (struct mpv_node){
        .format = MPV_FORMAT_BYTE_ARRAY, .u.ba = ba_rms};

    if (snap_min)  av_free(snap_min);
    if (snap_max)  av_free(snap_max);
    if (snap_rms)  av_free(snap_rms);
    if (snap_fill) av_free(snap_fill);

    *out = (struct mpv_node){
        .format = MPV_FORMAT_NODE_MAP, .u.list = list};
    return 0;
}
