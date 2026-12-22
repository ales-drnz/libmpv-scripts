/* MAK_SEGMENT_SKIPS_V3: with mak_network_hold, keeps the error of what the
 * network lost for dash_read_packet() to hand on. */
static int mak_hold(struct representation *v, DASHContext *c, int *err, int open)
{
    if (!c->mak_network_hold || !mak_segment_held(*err, open))
        return 0;
    if (*err == AVERROR_EOF)
        *err = AVERROR(ECONNRESET);
    v->mak_network_error = *err;
    v->mak_error_told    = 0;
    return 1;
}

