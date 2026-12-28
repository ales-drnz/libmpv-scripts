/* MAK_QUICK_SEEK_V1: keeps the points of the seek table, none when they are
 * out of order. */
static int read_points(FLACDecContext *flac, const uint8_t *p, int count)
{
    if (flac->points || !count)
        return 0;
    flac->points = av_malloc_array(count, sizeof(*flac->points));
    if (!flac->points)
        return AVERROR(ENOMEM);
    FLACPoint last = {.ts = -1, .pos = -1};
    for (int i = 0; i < count; i++, p += SEEKPOINT_SIZE) {
        FLACPoint point = {.ts = AV_RB64(p), .pos = AV_RB64(p + 8)};
        if (point.ts == -1)   /* a placeholder */
            continue;
        if (point.ts <= last.ts || point.pos <= last.pos || point.pos > INT64_MAX / 2) {
            flac->nb_points = 0;
            break;
        }
        flac->points[flac->nb_points++] = last = point;
    }
    return 0;
}

/* Whether the frame at the place read next starts with sample ts. */
static int frame_starts(AVFormatContext *s, int64_t ts)
{
    const AVCodecParameters *par = s->streams[0]->codecpar;
    int sync = avio_rb16(s->pb);
    int64_t number;

    avio_skip(s->pb, 2);
    GET_UTF8(number, avio_r8(s->pb), return 0;)
    if (sync == 0xFFF9)
        return number == ts;
    /* Frames of one size have a number of their own: STREAMINFO says it. */
    return sync == 0xFFF8 && par->extradata_size >= FLAC_STREAMINFO_SIZE &&
           AV_RB16(par->extradata) == AV_RB16(par->extradata + 2) &&
           number * AV_RB16(par->extradata) == ts;
}

/* Seeks to the last point of the seek table before timestamp. An error when
 * the frame it tells of is not there, or when the table leaves this part of
 * the file out: a search is quicker then. */
static int table_seek(AVFormatContext *s, int64_t timestamp)
{
    AVStream *const st = s->streams[0];
    FLACDecContext *flac = s->priv_data;
    int i = flac->nb_points - 1;
    int64_t ret;

    while (i >= 0 && flac->points[i].ts > timestamp)
        i--;
    if (i < 0 || timestamp - flac->points[i].ts > MAX_POINT_GAP * st->time_base.den)
        return AVERROR(EINVAL);
    int64_t pos = ffformatcontext(s)->data_offset + flac->points[i].pos;
    if ((ret = avio_seek(s->pb, pos, SEEK_SET)) < 0)
        return ret;
    if (!frame_starts(s, flac->points[i].ts))
        return AVERROR_INVALIDDATA;
    if ((ret = avio_seek(s->pb, pos, SEEK_SET)) < 0)
        return ret;
    avpriv_update_cur_dts(s, st, flac->points[i].ts);
    return 0;
}

