/* MAK_NETWORK_HOLD_PATCH_V4 ─── the packet of the queue that dp, read again,
 * is another copy of, the last one if there are more, or NULL. Of one in the
 * disk cache only the time is at hand. */
static const struct demux_packet *mak_find_packet(const struct demux_queue *queue,
                                                  const struct demux_packet *dp)
{
    const struct demux_packet *found = NULL;
    for (const struct demux_packet *q = queue->head; q; q = q->next) {
        if (q->dts == dp->dts &&
            (q->is_cached ? q->dts != MP_NOPTS_VALUE
                          : q->len == dp->len && !memcmp(q->buffer, dp->buffer, dp->len)))
            found = q;
    }
    return found;
}
