
/* MAK_TRACK_READER_PATCH_V5 ─── the cursors over the cache (demux/mak_cursor.h).
 *
 * A queue has a serial, new each time it is emptied, and the pointer to a
 * packet is used only while its queue has the same serial and did not drop
 * it at its head. A packet that went is back in the pool, and can be another
 * one by now. */

/* The number of the stretch a packet read now belongs to. Both parts only
 * grow, so one that changes shows. On the thread that reads, with the lock. */
static int mak_run_now(struct demux_internal *in)
{
    in->mak_run_latest = in->mak_run;
#ifdef MAK_DEMUX_READ_ERROR
    in->mak_run_latest += (int)in->d_thread->mak_skipped_segments;
#endif
    return in->mak_run_latest;
}

/* A seek of the demuxer begins a stretch. Not the one that reads on after a
 * connection that dropped, when the packets go on from the last one: the
 * bytes of a file are the same ones. The segments of a stream can be those
 * of another encode. */
static void mak_run_seek(struct demux_internal *in)
{
#ifdef MAK_READ_CAUSE_CONTENT /* network_hold */
    bool goes_on = in->mak_retrying && in->mak_resume &&
                   !in->d_thread->mak_nested;
    for (int n = 0; n < in->num_streams; n++) {
        struct demux_stream *ds = in->streams[n]->ds;
        goes_on &= !ds->selected || ds->queue->correct_dts ||
                   ds->queue->correct_pos;
    }
    if (goes_on)
        return;
#endif
    in->mak_run++;
    in->mak_run_first = mak_run_now(in);
}

/* The samples the packet leaves out at its start [end] false, or at its end. */
static uint32_t mak_skipped_samples(struct demux_packet *dp, bool end)
{
    size_t size = 0;
    const uint8_t *skip = !dp->avpacket ? NULL
        : av_packet_get_side_data(dp->avpacket, AV_PKT_DATA_SKIP_SAMPLES, &size);
    return size >= 10 ? AV_RL32(skip + (end ? 4 : 0)) : 0;
}

/* FFmpeg opens an HLS stream of AAC before it knows how long a frame is: the
 * second packet has the time of the first, and those after it are a frame
 * early too, up to the next time the segment tells. mpv drops from its cache
 * what has no order in time. */
static void mak_first_times(struct demux_stream *ds, struct demux_packet *dp)
{
    struct mak_early *e = &ds->mak_early;
    double dts = dp->dts;
    if (e->packets < 0)
        return;
    if (e->packets == 1 && dts == e->dts && e->duration <= 0)
        e->by = dp->duration;
    bool early = e->packets ? e->by > 0 && dts <= e->dts + 1.5 * e->duration
                            : dp->duration <= 0;
    if (!early || ds->in->low_level_seeks || dts == MP_NOPTS_VALUE ||
        dp->segmented)
    {
        e->packets = -1;
        return;
    }
    e->packets++;
    e->dts = dts;
    e->duration = MPMAX(dp->duration, 0);
    dp->dts += e->by;
    dp->pts = MP_ADD_PTS(dp->pts, e->by);
}

/* A step in the timestamps of a stream longer than this is a segment that
 * did not come. */
#define LOST_SECS 1.0

/* [dp] enters [q], at its end. */
static void mak_run_packet(struct demux_internal *in, struct demux_queue *q,
                           struct demux_packet *dp)
{
    /* The first one is not the start of the track when a segment before it
     * was lost: it is of another stretch then. */
    if (q->mak_first < 0) {
        q->mak_first = in->mak_run_first;
        /* A seek to the start can land after it: that of an MP4 leaves out
         * the packet before time 0, which the decoder needs. */
        struct mak_first_packet *first = &q->ds->mak_start;
        struct mak_first_packet now = {
            .known = true, .pts = dp->pts, .dts = dp->dts, .pos = dp->pos,
            .skip = mak_skipped_samples(dp, false),
        };
        if (!in->low_level_seeks && q->is_bof)
            *first = now;
        q->mak_start = q->is_bof && first->known && now.pts == first->pts &&
                       now.dts == first->dts && now.pos == first->pos &&
                       now.skip == first->skip;
    }
    /* A segment that came as something else, such as the page of a proxy, is
     * lost without an error: the timestamps step over it. */
    if (in->d_thread->mak_nested && q->mak_last != MP_NOPTS_VALUE &&
        dp->pts != MP_NOPTS_VALUE && dp->pts - q->mak_last > LOST_SECS)
        in->mak_run++;
    dp->mak_jump = q->mak_last != MP_NOPTS_VALUE && dp->pts != MP_NOPTS_VALUE &&
                   fabs(dp->pts - q->mak_last) > LOST_SECS;
    q->mak_last = dp->pts == MP_NOPTS_VALUE ? dp->pts
                                            : dp->pts + MPMAX(dp->duration, 0);
    dp->mak_run = mak_run_now(in);
    dp->mak_nth = q->mak_count++;
    if (dp->mak_jump)
        q->mak_from = dp->mak_nth;
    q->mak_end = false;
}

static void mak_run_clear(struct demux_queue *q)
{
    q->mak_serial = ++q->ds->in->mak_serials;
    q->mak_first = -1;
    q->mak_count = q->mak_from = 0;
    q->mak_last = MP_NOPTS_VALUE;
    q->mak_start = q->mak_end = false;
}

/* The streams end where the download ended, without an error and without a
 * segment lost since the last packet. With the lock. */
static void mak_queues_end(struct demux_internal *in)
{
#ifdef MAK_DEMUX_READ_ERROR
    if (in->mak_read_error)
        return;
#endif
    if (demux_cancel_test(in->d_thread))
        return;
    int run = mak_run_now(in);
    for (int n = 0; n < in->num_streams; n++) {
        struct demux_stream *ds = in->streams[n]->ds;
        struct demux_queue *q = ds->queue;
        if (ds->selected && !ds->refreshing &&
            (q->tail ? q->tail->mak_run : in->mak_run_first) == run)
            q->mak_end = true;
    }
}

/* Where a cursor is in a queue: after the packet [dp], or with [on] at it. */
struct mak_place {
    uint64_t serial;               /* of the queue, 0: the start of the track */
    int run;                       /* the stretch it follows */
    struct demux_packet *dp;
    bool on;
    uint64_t cum, next_cum;        /* where [dp] starts and ends */
    int64_t nth;                   /* of [dp] in the queue */
};

struct mak_cursor {
    struct mak_feed_guard *guard;
    int index;                     /* of the stream */
    bool live, mid;                /* mak_cursor_new, mak_cursor_mid */
    struct mak_place start;        /* the first packet of a live cursor */
    struct mak_place at;           /* the reader's */
    /* mak_cursor_reach, under the lock of the guard. */
    struct mak_place reach;
    uint64_t reach_at;             /* the queue of [at] when last looked at */
    double reach_start, reach_end; /* of its last packet, without the jumps */
    double reach_length, reach_jumps;
    int64_t reach_out, reach_skip; /* samples left out: before it, at its end */
    enum mak_cursor_next reach_next;
};

struct mak_cursor *mak_cursor_new(struct demuxer *demuxer,
                                  struct sh_stream *sh, bool live)
{
    struct demux_internal *in = demuxer->in;
    if (!sh || !sh->ds || sh->ds->in != in)
        return NULL;
    struct mak_cursor *c = calloc(1, sizeof(*c));
    if (!c)
        return NULL;
    mp_mutex_lock(&in->lock);
    if (in->seekable_cache && sh->ds->selected &&
        !in->d_user->opts->disk_cache &&
        in->d_thread->desc != &demuxer_desc_timeline)
    {
        if (!in->mak_guard)
            in->mak_guard = mak_feed_guard_new(in);
        c->guard = in->mak_guard;
        if (c->guard)
            mak_feed_guard_ref(c->guard);
    }
    mp_mutex_unlock(&in->lock);
    if (!c->guard) {
        free(c);
        return NULL;
    }
    c->index = sh->index;
    c->live = live;
    c->reach_start = MP_NOPTS_VALUE;
    c->reach_next = MAK_CURSOR_PENDING;
    return c;
}

void mak_cursor_free(struct mak_cursor *c)
{
    if (!c)
        return;
    mak_feed_guard_unref(c->guard);
    free(c);
}

void mak_cursor_restart(struct mak_cursor *c)
{
    struct demux_internal *in = mak_feed_guard_lock(c->guard);
    if (in)
        mp_mutex_lock(&in->lock);
    c->at = (struct mak_place){0};
    if (in)
        mp_mutex_unlock(&in->lock);
    mak_feed_guard_unlock(c->guard);
}

static struct demux_queue *mak_queue_in(struct demux_cached_range *range,
                                        int index)
{
    return index < range->num_streams ? range->streams[index] : NULL;
}

/* The queue that holds the first packet of the track, or is about to. */
static struct demux_queue *mak_first_queue(struct demux_internal *in, int index)
{
    for (int n = in->num_ranges - 1; n >= 0; n--) {
        struct demux_queue *q = mak_queue_in(in->ranges[n], index);
        if (q && q->is_bof && q->mak_start)
            return q;
    }
    struct demux_queue *q =
        in->current_range ? mak_queue_in(in->current_range, index) : NULL;
    return q && q->mak_first < 0 && !in->seeking &&
           (in->after_seek_to_start || q->is_bof) &&
           (!in->low_level_seeks || q->ds->mak_start.known) ? q : NULL;
}

static struct demux_queue *mak_find_queue(struct demux_internal *in, int index,
                                          uint64_t serial)
{
    for (int n = in->num_ranges - 1; n >= 0; n--) {
        struct demux_queue *q = mak_queue_in(in->ranges[n], index);
        if (q && q->mak_serial == serial)
            return q;
    }
    return NULL;
}

/* Where a live cursor begins, for good: the first packet the cache has of the
 * stretch the download is in, after the last jump of its timestamps. */
static bool mak_live_start(struct demux_internal *in, struct mak_cursor *c)
{
    struct demux_queue *q =
        in->current_range ? mak_queue_in(in->current_range, c->index) : NULL;
    struct demux_packet *dp = q ? q->head : NULL;
    while (dp && (dp->mak_run != in->mak_run_latest ||
                  dp->mak_nth < q->mak_from))
        dp = dp->next;
    if (!dp || dp->is_cached)
        return false;
    c->start = (struct mak_place){
        .serial = q->mak_serial, .run = dp->mak_run, .dp = dp, .on = true,
        .cum = dp->cum_pos, .nth = dp->mak_nth,
    };
    c->mid = dp->mak_nth > 0 || !q->mak_start;
    return true;
}

/* Whether the reading waits and, whatever ends the wait, goes on with another
 * stretch than [c] reads: it reads on in segments that can be those of another
 * encode (mak_run_seek), or the source no longer has what follows. A player
 * that is paused may never end it. A live cursor waits for the next stretch,
 * to begin again there. */
static bool mak_cut_off(const struct demux_internal *in,
                        const struct mak_cursor *c, const struct demux_queue *q)
{
#ifdef MAK_DEMUX_NETWORK_HOLD
    return in->mak_stalled && !c->live &&
           (mak_source_gone(in) || (in->d_thread->mak_nested && q->tail));
#else
    return false;
#endif
}

/* The packet after [p], which moves there, or NULL and what there is in its
 * place. */
static struct demux_packet *mak_step(struct demux_internal *in,
                                     struct mak_cursor *c, struct mak_place *p,
                                     enum mak_cursor_next *next)
{
    int index = c->index;
    *next = MAK_CURSOR_LOST;
    if (c->live && !p->serial) {
        if (!c->start.serial && !mak_live_start(in, c)) {
            if (!in->eof)
                *next = MAK_CURSOR_PENDING;
            return NULL;
        }
        *p = c->start;
    }
    struct demux_queue *q = p->serial ? mak_find_queue(in, index, p->serial)
                                      : mak_first_queue(in, index);
    if (!q)
        return NULL;
    struct demux_packet *dp;
    int run = p->serial ? p->run : q->mak_first;
    if (!p->serial) {
        dp = q->head;
    } else if (q->head && q->head->cum_pos <= p->cum) {
        dp = p->on ? p->dp : p->dp->next;
    } else if (!p->on && p->next_cum ==
               (q->head ? q->head->cum_pos : q->tail_cum_pos)) {
        dp = q->head;
    } else {
        return NULL;   /* the cache dropped it */
    }
    /* Nor from the disk, with the lock held. */
    if (dp && (dp->mak_run != run || dp->is_cached))
        return NULL;
    /* The clock of a live stream says where its samples play: what comes
     * after a jump is another stretch. */
    if (dp && c->live && dp->mak_jump && !p->on)
        return NULL;
    if (dp) {
        *p = (struct mak_place){
            .serial = q->mak_serial, .run = run, .dp = dp, .cum = dp->cum_pos,
            .next_cum = dp->next ? dp->next->cum_pos : q->tail_cum_pos,
            .nth = dp->mak_nth,
        };
        *next = MAK_CURSOR_MORE;
        return dp;
    }
    if (q->mak_end) {
        *next = MAK_CURSOR_END;
    } else if (q->range != in->current_range || !q->ds->selected) {
        /* Nothing is added to it any more. */
    } else if (run >= 0 && run != in->mak_run_latest) {
        /* What comes belongs to another stretch. */
    } else if (mak_cut_off(in, c, q)) {
        /* So does what may come. */
#ifdef MAK_DEMUX_READ_ERROR
    } else if (in->eof && in->mak_read_error) {
        *next = MAK_CURSOR_FAILED;
#endif
    } else if (!in->eof) {
        *next = in->mak_idle ? MAK_CURSOR_IDLE : MAK_CURSOR_PENDING;
    }
    return NULL;
}

int mak_cursor_take(struct mak_cursor *c, struct demux_packet **out, int max,
                    enum mak_cursor_next *next)
{
    int n = 0;
    *next = MAK_CURSOR_LOST;
    struct demux_internal *in = mak_feed_guard_lock(c->guard);
    if (in) {
        mp_mutex_lock(&in->lock);
        *next = MAK_CURSOR_MORE;
        while (n < max) {
            struct mak_place before = c->at;
            struct demux_packet *dp = mak_step(in, c, &c->at, next);
            if (!dp)
                break;
            struct demux_packet *copy = read_packet_from_cache(in, dp);
            if (!copy) {
                c->at = before;
                *next = MAK_CURSOR_FAILED;
                break;
            }
            out[n++] = copy;
        }
        mp_mutex_unlock(&in->lock);
    }
    mak_feed_guard_unlock(c->guard);
    return n;
}

bool mak_cursor_mid(struct mak_cursor *c)
{
    return c->mid;
}

void mak_cursor_changed(struct mak_cursor *c, int after)
{
    struct demux_internal *in = mak_feed_guard_lock(c->guard);
    if (in) {
        mp_mutex_lock(&in->lock);
        struct demux_queue *q = mak_find_queue(in, c->index, c->at.serial);
        if (q)
            q->mak_from = MPMAX(q->mak_from, c->at.nth - after);
        mp_mutex_unlock(&in->lock);
    }
    mak_feed_guard_unlock(c->guard);
}

bool mak_cursor_seek(struct mak_cursor *c, double pts, int64_t *nth)
{
    bool found = false;
    struct demux_internal *in = mak_feed_guard_lock(c->guard);
    if (in) {
        mp_mutex_lock(&in->lock);
        /* The packets of a live cursor are there after its first one went. */
        struct mak_place *p = c->live ? &c->start : &c->at;
        struct demux_queue *q = p->serial ? mak_find_queue(in, c->index, p->serial)
                              : c->live ? NULL : mak_first_queue(in, c->index);
        int run = !q ? 0 : p->serial ? p->run : q->mak_first;
        /* A time before a jump can be there again after it. */
        if (q && c->live && q->mak_from > c->start.nth)
            q = NULL;
        struct demux_packet *dp = q ? search_index(q, pts) : NULL;
        if (!dp && q)
            dp = q->head;
        while (dp && dp->next && dp->next->mak_run == run &&
               dp->next->pts != MP_NOPTS_VALUE && dp->next->pts <= pts)
            dp = dp->next;
        found = dp && dp->mak_run == run && dp->pts != MP_NOPTS_VALUE &&
                dp->pts <= pts && (!c->live || dp->mak_nth >= c->start.nth);
        if (found) {
            *nth = dp->mak_nth - c->start.nth;
            c->at = (struct mak_place){
                .serial = q->mak_serial, .run = run, .dp = dp, .on = true,
                .cum = dp->cum_pos, .nth = dp->mak_nth,
            };
        }
        mp_mutex_unlock(&in->lock);
    }
    mak_feed_guard_unlock(c->guard);
    return found;
}

/* The packets mak_cursor_reach goes through in one hold of the lock. */
#define REACH_STEPS 512

bool mak_cursor_reach(struct mak_cursor *c, double *start, double *end,
                      int64_t *skip, enum mak_cursor_next *next)
{
    struct demux_internal *in = mak_feed_guard_lock(c->guard);
    if (in) {
        mp_mutex_lock(&in->lock);
        struct mak_place *p = &c->reach;
        /* A start that was read again takes the place of one that went. */
        bool moved = c->at.serial && c->at.serial != c->reach_at;
        c->reach_at = c->at.serial;
        if (c->live) {
            /* Its start stays. */
        } else if ((moved && c->at.serial != p->serial) ||
            (p->serial && !mak_find_queue(in, c->index, p->serial) &&
             mak_first_queue(in, c->index)))
        {
            *p = (struct mak_place){0};
        }
        /* Its packet went, and those after it did not. */
        struct demux_queue *q =
            p->serial ? mak_find_queue(in, c->index, p->serial) : NULL;
        if (q && q->head && q->head->cum_pos > p->next_cum &&
            q->head->mak_run == p->run &&
            (!c->live || q->mak_from <= p->nth))
        {
            p->dp = q->head;
            p->cum = q->head->cum_pos;
            p->on = true;
            c->reach_length = 0;   /* the step to it is no jump */
        }
        struct demux_packet *dp;
        for (int steps = 1;; steps++) {
            /* Who plays needs the lock too. */
            if (steps % REACH_STEPS == 0) {
                mp_mutex_unlock(&in->lock);
                mp_mutex_lock(&in->lock);
            }
            bool first = !c->reach.serial;
            dp = mak_step(in, c, &c->reach, &c->reach_next);
            if (!dp)
                break;
            /* What the decoder leaves out on the way: FFmpeg asks for it
             * again at each segment of a DASH stream. */
            c->reach_out = first ? 0 : c->reach_out + c->reach_skip +
                                       mak_skipped_samples(dp, false);
            c->reach_skip = 0;
            if (dp->pts == MP_NOPTS_VALUE)
                continue;
            /* The decoder counts samples: a timestamp that jumps, at a
             * discontinuity, moves none of them. */
            double pts = dp->pts, length = MPMAX(dp->duration, 0);
            if (first)
                c->reach_jumps = 0;
            else if (c->reach_length > 0 &&
                     fabs(pts - c->reach_jumps - c->reach_end) >
                     1.5 * MPMAX(c->reach_length, length))
                c->reach_jumps = pts - c->reach_end;
            pts -= c->reach_jumps;
            c->reach_start = pts;
            c->reach_end = pts + length;
            c->reach_length = length;
            c->reach_skip = mak_skipped_samples(dp, true);
        }
        mp_mutex_unlock(&in->lock);
    } else if (c->reach_next != MAK_CURSOR_END) {
        c->reach_next = MAK_CURSOR_LOST;
    }
    *start = c->reach_start;
    *end = c->reach_end;
    *skip = c->reach_out + c->reach_skip;
    *next = c->reach_next;
    mak_feed_guard_unlock(c->guard);
    return *start != MP_NOPTS_VALUE;
}
