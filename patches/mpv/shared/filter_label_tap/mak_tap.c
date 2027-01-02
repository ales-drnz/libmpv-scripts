/* MAK_TAP_PATCH_V7 ─── per-filter pre / post audio tap.
 *
 * Concurrency model
 * -----------------
 *
 * The slots, the rings and the scratch belong to one core (struct
 * mak_tap_table, in its mak_core): two players that tap the same
 * label never meet.
 *
 * Producer (writer): the core thread, which runs the audio filter
 *     chain (mp_filter_graph_run in the playloop) and calls
 *     mak_tap_write() from inside user_wrapper_process for every
 *     frame the active filters produce. It takes write_lock.
 *
 * Consumer (reader): the core thread as well, in the
 *     audio-tap-frames property getter, at the wrapper's polling
 *     cadence (typically 30 Hz). It takes write_lock too:
 *     nothing it does runs in real time, and it shares the
 *     writer's thread, so the lock is not contended. Holding it, the writer can size a ring for
 *     each new format and set_active can free the rings of the taps
 *     that end (F81), with no reader on a freed buffer.
 *
 * Coordinator: any thread setting / clearing the active-tap list
 *     via mak_tap_set_active(), guarded by a small mutex.
 *
 * Each tap_ring still counts its writes in an atomic sequence
 * (odd while a write runs, even after): the reader returns the even
 * value as the write generation, which the client compares across
 * polls to skip unchanged rings.
 *
 * The slot table itself uses an _Atomic bool per slot for the
 * "used" flag, so find_slot() on the writer's path is a lock-free
 * early exit when nothing is tapped; the writer checks its slot again
 * under write_lock. set_active still takes a tiny mutex to
 * serialise concurrent subscriber additions / removals. */
#include "audio/mak_tap_internal.h"

static void table_destroy(void *p)
{
    struct mak_tap_table *t = p;
    mp_mutex_destroy(&t->activation_lock);
    mp_mutex_destroy(&t->write_lock);
}

struct mak_tap_table *mak_tap_table_make(struct mak_core *core)
{
    struct mak_tap_table *t = mak_tap_table(core);
    if (!t) {
        t = talloc_zero(core, struct mak_tap_table);
        mp_mutex_init(&t->activation_lock);
        mp_mutex_init(&t->write_lock);
        talloc_set_destructor(t, table_destroy);
        atomic_store_explicit(&core->taps, t, memory_order_release);
    }
    return t;
}

/* FNV-1a of a label, never 0 (the hash of a slot without a name). */
static uint_fast32_t tap_name_hash(const char *name)
{
    uint_fast32_t h = 2166136261u;
    for (const unsigned char *p = (const unsigned char *)name; *p; p++)
        h = ((h ^ *p) * 16777619u) & 0xffffffffu;
    return h ? h : 1;
}

/* Lock-free probe: atomic loads of the slot's used flag and of its
 * name's hash, never the name itself, which set_active may be writing.
 * Returns the index of the slot armed for a label with the hash of
 * [name], or -1. A match is a candidate: the writer compares the name
 * under write_lock before it writes. Hot path of every writer. */
static int find_slot(struct mak_tap_table *t, const char *name)
{
    if (!t || !name) return -1;
    uint_fast32_t h = 0;
    for (int i = 0; i < MAK_TAP_MAX; i++) {
        if (!atomic_load_explicit(&t->slots[i].used,
                                  memory_order_acquire))
            continue;
        if (!h)
            h = tap_name_hash(name);
        if (atomic_load_explicit(&t->slots[i].name_hash,
                                 memory_order_acquire) == h)
            return i;
    }
    return -1;
}

/* Reset a ring and free its buffer: the activation path (set_active)
 * clears every slot, and the next write of a tapped label sizes a new
 * buffer for its format. Without this a ring stayed for the life of the
 * player, up to 8 slots x 2 sides x 16 MB = 256 MB (F81). The caller
 * holds write_lock, which the writer and the reader take as well,
 * so nobody is inside the buffer. */
static void reset_ring(struct tap_ring *r)
{
    uint_fast32_t s = atomic_load_explicit(&r->seq, memory_order_relaxed);
    atomic_store_explicit(&r->seq, s + 1, memory_order_release);
    talloc_free(r->buf);
    r->buf          = NULL;
    r->alloc_bytes  = 0;
    r->capacity     = 0;
    r->sample_rate  = 0;
    r->channels     = 0;
    r->end_pts_secs = NAN;
    r->speed        = 1;
    r->write_pos    = 0;
    r->valid_bytes  = 0;
    atomic_store_explicit(&r->seq, s + 2, memory_order_release);
}

void mak_tap_set_active(struct mak_core *core, const char *csv)
{
    struct mak_tap_table *t = mak_tap_table(core);
    if (!t) {
        if (!csv || !*csv)
            return;
        t = mak_tap_table_make(core);
    }
    mp_mutex_lock(&t->activation_lock);

    /* Phase 1: tear down every active slot. Release-store on
     * `used = false` makes the deactivation visible to the
     * writers' acquire-load in find_slot. */
    for (int i = 0; i < MAK_TAP_MAX; i++) {
        atomic_store_explicit(&t->slots[i].used, false,
                              memory_order_release);
    }
    /* Phase 2: clear name and ring, its buffer freed. A writer that
     * already passed find_slot waits on write_lock and then finds
     * its slot no longer armed for its label: it writes nothing. */
    mp_mutex_lock(&t->write_lock);
    for (int i = 0; i < MAK_TAP_MAX; i++) {
        atomic_store_explicit(&t->slots[i].name_hash, 0,
                              memory_order_release);
        t->slots[i].name[0] = 0;
        reset_ring(&t->slots[i].pre);
        reset_ring(&t->slots[i].post);
    }

    if (!csv || !*csv) {
        mp_mutex_unlock(&t->write_lock);
        mp_mutex_unlock(&t->activation_lock);
        return;
    }

    /* Phase 3: parse CSV, populate slots, publish via release-
     * store on `used = true`. The name and its hash are written
     * before the publish, under write_lock, so a writer holding
     * it reads a stable name when it checks its slot again. */
    int slot = 0;
    const char *p = csv;
    while (*p && slot < MAK_TAP_MAX) {
        const char *end = strchr(p, ',');
        size_t len = end ? (size_t)(end - p) : strlen(p);
        while (len > 0 && (*p == ' ' || *p == '\t')) { p++; len--; }
        while (len > 0 && (p[len-1] == ' ' || p[len-1] == '\t')) len--;
        if (len > 0 && len < sizeof(t->slots[slot].name)) {
            memcpy(t->slots[slot].name, p, len);
            t->slots[slot].name[len] = 0;
            atomic_store_explicit(&t->slots[slot].name_hash,
                                  tap_name_hash(t->slots[slot].name),
                                  memory_order_release);
            atomic_store_explicit(&t->slots[slot].used, true,
                                  memory_order_release);
            slot++;
        }
        if (!end) break;
        p = end + 1;
    }
    mp_mutex_unlock(&t->write_lock);
    mp_mutex_unlock(&t->activation_lock);
}

char *mak_tap_get_active(struct mak_core *core, void *parent)
{
    struct mak_tap_table *t = mak_tap_table(core);
    if (!t)
        return talloc_strdup(parent, "");
    mp_mutex_lock(&t->activation_lock);
    /* Worst case: MAK_TAP_MAX × 64-char names + commas. */
    char *out = talloc_size(parent, MAK_TAP_MAX * 64);
    out[0] = 0;
    bool first = true;
    for (int i = 0; i < MAK_TAP_MAX; i++) {
        if (!atomic_load_explicit(&t->slots[i].used,
                                   memory_order_acquire))
            continue;
        if (!first) strcat(out, ",");
        strcat(out, t->slots[i].name);
        first = false;
    }
    mp_mutex_unlock(&t->activation_lock);
    return out;
}

bool mak_tap_label_active(struct mak_core *core, const char *name)
{
    /* Lock-free fast path on the chain, per frame. With no taps
     * active, every slot.used atomic_load reports false on the
     * first iteration and the function returns ~immediately
     * (no strcmp, no lock). */
    return find_slot(mak_tap_table(core), name) >= 0;
}

/* Append `bytes` from `src` to the ring with wrap. Caller holds the
 * seqlock open and write_lock. */
static void ring_append(struct tap_ring *ring, const uint8_t *src,
                        size_t bytes)
{
    if (bytes > ring->capacity) {
        /* Only the newest `capacity` bytes survive anyway. */
        src += bytes - ring->capacity;
        bytes = ring->capacity;
    }
    size_t remaining = bytes;
    while (remaining > 0) {
        size_t free_until_end = ring->capacity - ring->write_pos;
        size_t copy = remaining < free_until_end ? remaining
                                                 : free_until_end;
        memcpy(&ring->buf[ring->write_pos], src, copy);
        ring->write_pos = (ring->write_pos + copy) % ring->capacity;
        src += copy;
        remaining -= copy;
    }
    ring->valid_bytes += bytes;
    if (ring->valid_bytes > ring->capacity)
        ring->valid_bytes = ring->capacity;
}

void mak_tap_write(struct mak_core *core, const char *name, bool is_post,
                   struct mp_aframe *aframe)
{
    if (!name || !aframe) return;

    /* Lock-free probe — early-exit when the label is not in
     * the active set (zero atomic-load cost when nothing is
     * being tapped, which is the steady-state). */
    struct mak_tap_table *t = mak_tap_table(core);
    if (find_slot(t, name) < 0) return;

    mp_mutex_lock(&t->write_lock);

    /* The slot is looked up by name here, under the lock set_active
     * changes the names under: the one the probe found may have been
     * torn down, or armed for another label, while this writer waited
     * (and its hash is only a hint). Writing there would put this
     * label's audio in another label's ring, or a buffer nothing frees
     * in a slot nobody taps. */
    int idx = -1;
    for (int i = 0; i < MAK_TAP_MAX && idx < 0; i++) {
        if (atomic_load_explicit(&t->slots[i].used, memory_order_relaxed) &&
            strcmp(t->slots[i].name, name) == 0)
            idx = i;
    }
    if (idx < 0) {
        mp_mutex_unlock(&t->write_lock);
        return;
    }
    struct tap_ring *ring = is_post ? &t->slots[idx].post
                                    : &t->slots[idx].pre;

    int channels = 0, rate = 0;
    size_t produced = mak_tap_convert(aframe, 0, t->scratch,
                                     TAP_SCRATCH_FLOATS,
                                     &channels, &rate);
    if (produced == 0 || channels <= 0 || rate <= 0) {
        mp_mutex_unlock(&t->write_lock);
        return;
    }

    /* PTS extraction (pure read of frame metadata). */
    int frame_size   = mp_aframe_get_size(aframe);
    double frame_pts = mp_aframe_get_pts(aframe);

    /* Write count to odd: a write runs (see struct tap_ring). */
    uint_fast32_t s = atomic_load_explicit(&ring->seq,
                                            memory_order_relaxed);
    atomic_store_explicit(&ring->seq, s + 1, memory_order_release);

    /* Format change (or first frame): a buffer that covers
     * TAP_BUFFER_SECONDS of this format, capped at TAP_MAX_RING_BYTES,
     * and the frame-aligned wrap budget against it. The buffer was sized
     * once, on the first format, and kept: an 8 kHz mono file first left
     * 0.25 s for a 48 kHz stereo one, and build_ring_node fell back to
     * the latest window, the overlay ahead of the sound (F81). It only
     * grows: a smaller format keeps it, with more than TAP_BUFFER_SECONDS,
     * so tracks of two formats in turn do not allocate it again at each
     * change; set_active frees it. The reader holds
     * write_lock too, so a new buffer never pulls one from under
     * its memcpy. */
    if (ring->channels != channels || ring->sample_rate != rate ||
        ring->buf == NULL) {
        size_t frame_bytes = (size_t)channels * sizeof(float);
        size_t needed =
            (size_t)((double)TAP_BUFFER_SECONDS *
                     (double)rate *
                     (double)frame_bytes);
        if (needed > TAP_MAX_RING_BYTES) needed = TAP_MAX_RING_BYTES;
        if (needed < frame_bytes) needed = frame_bytes;
        if (needed > ring->alloc_bytes || ring->buf == NULL) {
            talloc_free(ring->buf);
            ring->buf = talloc_size(t, needed);
            ring->alloc_bytes = ring->buf ? needed : 0;
        }
        size_t cap = (ring->alloc_bytes / frame_bytes) * frame_bytes;
        if (cap == 0) cap = frame_bytes;
        ring->capacity     = cap;
        ring->valid_bytes  = 0;
        ring->write_pos    = 0;
        ring->channels     = channels;
        ring->sample_rate  = rate;
        ring->end_pts_secs = NAN;
    }

    if (ring->buf == NULL || ring->capacity == 0) {
        /* Allocation failed — close the seqlock cleanly and bail.
         * Reader will see valid_bytes==0 and report no data. */
        atomic_store_explicit(&ring->seq, s + 2, memory_order_release);
        mp_mutex_unlock(&t->write_lock);
        return;
    }

    /* Append the whole frame, converting it in scratch-sized chunks
     * so frames larger than the scratch (FLAC blocks of 4608 stereo
     * samples, AC3 5.1) keep every sample and the PTS stays aligned. */
    int offset = 0;
    while (produced > 0) {
        ring_append(ring, (const uint8_t *)t->scratch,
                    produced * sizeof(float));
        offset += (int)(produced / (size_t)channels);
        int ch2 = 0, rate2 = 0;
        produced = mak_tap_convert(aframe, offset, t->scratch,
                                  TAP_SCRATCH_FLOATS, &ch2, &rate2);
    }

    /* Advance the playback-PTS coordinate of the ring tail. */
    double secs = mp_aframe_duration(aframe);
    ring->speed = mp_aframe_get_speed(aframe);
    if (frame_pts > -1e18 && frame_size > 0 && rate > 0) {
        ring->end_pts_secs = frame_pts + secs;
    } else if (!isnan(ring->end_pts_secs) &&
               rate > 0 && frame_size > 0) {
        ring->end_pts_secs += secs;
    }

    /* SEQLOCK END — increment to even, ring is stable again. */
    atomic_store_explicit(&ring->seq, s + 2, memory_order_release);
    mp_mutex_unlock(&t->write_lock);
}
