/* MAK_TAP_PATCH_V7 ─── per-filter tap: the audio-tap-frames node. See
 * mak_tap.c. */
#include "audio/mak_tap_internal.h"

/* Build a {sample_rate, channels, pts_ns, samples} map for `ring`,
 * returning the slice of samples that ENDS at `target_pts_secs`.
 * When `target_pts_secs` is NaN we fall back to the latest
 * window.
 *
 * The caller holds write_lock: the snapshot of the ring
 * fields and the memcpy of the slice see no writer. */
static void build_ring_node(struct mpv_node *out, void *parent_list,
                            struct tap_ring *ring,
                            double target_pts_secs)
{
    struct mpv_node_list *map =
        talloc_zero(parent_list, struct mpv_node_list);
    map->num    = 5;
    map->keys   = talloc_array(map, char *, 5);
    map->values = talloc_array(map, struct mpv_node, 5);

    /* Allocate the byte_array up-front at the maximum window
     * size; we shrink ba->size below if the ring has less. */
    struct mpv_byte_array *ba =
        talloc_zero(map, struct mpv_byte_array);
    size_t max_bytes =
        (size_t)MAK_TAP_MAX_SAMPLES * TAP_MAX_CHANNELS * sizeof(float);
    ba->data = talloc_size(ba, max_bytes);

    int     rate      = 0;
    int     channels  = 0;
    int64_t pts_ns    = 0;
    size_t  bytes     = 0;
    bool    have_data = false;
    /* Write generation = the validated even seq of the snapshot. The
     * writer bumps seq by 2 per completed write and never resets it,
     * so an unchanged seq across polls means identical ring contents.
     * Exposed so the Dart poll loop can skip redundant dispatches
     * during pause / EOF. Read inside the seqlock validation, so it
     * is inherently consistent with the data — no extra tearing. */
    uint_fast32_t gen = 0;

    /* Snapshot loop: runs once, the caller holding write_lock
     * (see TAP_SEQLOCK_MAX_RETRIES). */
    int retries = 0;
    while (retries++ < TAP_SEQLOCK_MAX_RETRIES) {
        uint_fast32_t s1 = atomic_load_explicit(&ring->seq,
                                                memory_order_acquire);
        if (s1 & 1u) continue;            /* writer in progress */

        /* Snapshot all metadata + compute slice geometry. The
         * caller holds write_lock, so no writer and no
         * set_active runs here: the seq check below now only
         * returns the even write generation. */
        rate     = ring->sample_rate;
        channels = ring->channels;
        size_t write_pos   = ring->write_pos;
        size_t valid_bytes = ring->valid_bytes;
        size_t capacity    = ring->capacity;
        uint8_t *buf       = ring->buf;
        double end_pts     = ring->end_pts_secs;
        double speed       = ring->speed;

        if (rate <= 0 || channels <= 0 || valid_bytes == 0 ||
            capacity == 0 || buf == NULL)
        {
            /* Empty ring → still need to confirm the read was
             * not interrupted before declaring "no data". */
            uint_fast32_t s2 = atomic_load_explicit(
                &ring->seq, memory_order_acquire);
            if (s1 == s2) { have_data = false; gen = s1; break; }
            continue;
        }

        size_t frame_bytes  = (size_t)channels * sizeof(float);
        size_t window_bytes =
            (size_t)MAK_TAP_MAX_SAMPLES * frame_bytes;
        if (window_bytes > valid_bytes) window_bytes = valid_bytes;

        double delta_secs = 0.0;
        if (!isnan(target_pts_secs) && !isnan(end_pts))
            delta_secs = end_pts - target_pts_secs;
        if (delta_secs < 0) delta_secs = 0;

        /* Clamped before the cast: a ring nothing writes any more keeps
         * an old end, and its distance in bytes from the playhead can
         * pass what a size_t holds (three hours at 48 kHz stereo where
         * it has 32 bits). Past the ring it is the fallback below. */
        double delta_bytes_f = delta_secs / speed * rate * (double)frame_bytes;
        size_t delta_bytes_unaligned = delta_bytes_f < (double)valid_bytes
            ? (size_t)delta_bytes_f : valid_bytes;
        size_t delta_bytes =
            (delta_bytes_unaligned / frame_bytes) * frame_bytes;
        /* Soft fallback: if the requested PTS-aligned slice falls
         * outside the ring's coverage (only possible at the
         * TAP_MAX_RING_BYTES cap, on extreme hi-res), degrade to
         * "latest available window" rather than freezing on stale
         * data or returning empty. The visual effect is a brief
         * constant lead during the chain pre-buffer phase, fully
         * resolved within one paint as the AO catches up to the
         * chain. */
        if (delta_bytes + window_bytes > valid_bytes) {
            delta_bytes = 0;
        }

        size_t end_byte =
            (write_pos + capacity - delta_bytes) % capacity;
        size_t start =
            (end_byte + capacity - window_bytes) % capacity;

        /* Copy the slice. */
        if (start + window_bytes <= capacity) {
            memcpy(ba->data, &buf[start], window_bytes);
        } else {
            size_t first = capacity - start;
            memcpy(ba->data, &buf[start], first);
            memcpy((char *)ba->data + first, &buf[0],
                   window_bytes - first);
        }

        /* The generation of the snapshot. */
        uint_fast32_t s2 = atomic_load_explicit(&ring->seq,
                                                memory_order_acquire);
        if (s1 == s2) {
            bytes = window_bytes;
            if (!isnan(end_pts)) {
                double slice_end_secs = end_pts -
                    ((double)delta_bytes / (double)frame_bytes /
                     (double)rate) * speed;
                /* A timestamp no int64 of nanoseconds holds reads 0. */
                if (fabs(slice_end_secs) < 9e9)
                    pts_ns = (int64_t)(slice_end_secs * 1e9);
            }
            have_data = true;
            gen = s1;
            break;
        }
    }

    map->keys[0] = talloc_strdup(map, "sample_rate");
    map->values[0] = (struct mpv_node){
        .format = MPV_FORMAT_INT64, .u.int64 = rate};
    map->keys[1] = talloc_strdup(map, "channels");
    map->values[1] = (struct mpv_node){
        .format = MPV_FORMAT_INT64, .u.int64 = channels};
    map->keys[2] = talloc_strdup(map, "pts_ns");
    map->values[2] = (struct mpv_node){
        .format = MPV_FORMAT_INT64, .u.int64 = pts_ns};

    ba->size = have_data ? bytes : 0;
    map->keys[3] = talloc_strdup(map, "samples");
    map->values[3] = (struct mpv_node){
        .format = MPV_FORMAT_BYTE_ARRAY, .u.ba = ba};

    map->keys[4] = talloc_strdup(map, "seq");
    map->values[4] = (struct mpv_node){
        .format = MPV_FORMAT_INT64, .u.int64 = (int64_t)gen};

    *out = (struct mpv_node){
        .format = MPV_FORMAT_NODE_MAP, .u.list = map};
}

int mak_tap_read_all(struct mak_core *core, struct mpv_node *out,
                     double target_pts_secs)
{
    if (!out) return -1;
    struct mak_tap_table *t = mak_tap_table(core);
    if (!t) {
        /* Never tapped: no label, and nothing made for asking. */
        *out = (struct mpv_node){.format = MPV_FORMAT_NODE_MAP,
            .u.list = talloc_zero(NULL, struct mpv_node_list)};
        return 0;
    }

    /* Brief activation_lock just to capture a stable snapshot of
     * which slots are active + their names. The rings are read below
     * under write_lock, which keeps their buffers in place
     * (F81). */
    mp_mutex_lock(&t->activation_lock);
    int      idx_buf[MAK_TAP_MAX];
    char    *name_buf[MAK_TAP_MAX];
    int      active_count = 0;
    for (int i = 0; i < MAK_TAP_MAX; i++) {
        if (!atomic_load_explicit(&t->slots[i].used,
                                   memory_order_acquire))
            continue;
        idx_buf[active_count]  = i;
        name_buf[active_count] = strdup(t->slots[i].name);
        active_count++;
    }
    mp_mutex_unlock(&t->activation_lock);

    struct mpv_node_list *root =
        talloc_zero(NULL, struct mpv_node_list);
    root->num    = active_count;
    root->keys   = talloc_array(root, char *, active_count);
    root->values = talloc_array(root, struct mpv_node, active_count);

    mp_mutex_lock(&t->write_lock);
    for (int j = 0; j < active_count; j++) {
        int i = idx_buf[j];
        root->keys[j] = talloc_strdup(root, name_buf[j]);
        free(name_buf[j]);

        struct mpv_node_list *sides =
            talloc_zero(root, struct mpv_node_list);
        sides->num    = 2;
        sides->keys   = talloc_array(sides, char *, 2);
        sides->values = talloc_array(sides, struct mpv_node, 2);
        sides->keys[0] = talloc_strdup(sides, "pre");
        build_ring_node(&sides->values[0], sides,
                        &t->slots[i].pre, target_pts_secs);
        sides->keys[1] = talloc_strdup(sides, "post");
        build_ring_node(&sides->values[1], sides,
                        &t->slots[i].post, target_pts_secs);
        root->values[j] = (struct mpv_node){
            .format = MPV_FORMAT_NODE_MAP, .u.list = sides};
    }
    mp_mutex_unlock(&t->write_lock);

    *out = (struct mpv_node){
        .format = MPV_FORMAT_NODE_MAP, .u.list = root};
    return 0;
}
