/* MAK_QUICK_SEEK_V1: the bit rate is part of what two frames must share. */
#define CBR_MASK (MP3_MASK | 0xF000)

/* Whether every frame is where the bit rate of the first one, at off, says:
 * the Info tag must give as many bytes as its frames take. */
static void find_cbr(AVFormatContext *s, int64_t off)
{
    MP3DecContext *mp3 = s->priv_data;
    MPADecodeHeader h;
    uint32_t header;

    if (!mp3->is_cbr || !mp3->frames || !mp3->header_filesize ||
        check(s->pb, off, &header) <= 0 ||
        avpriv_mpegaudio_decode_header(&h, header) || h.layer != 3)
        return;
    int64_t per_second = (h.lsf ? 72 : 144) * (int64_t)h.bit_rate;
    int64_t size = av_rescale(mp3->frames, per_second, h.sample_rate);
    /* The tag counts its own frame too. */
    if (mp3->header_filesize < size - 2 ||
        mp3->header_filesize > size + 2 * h.frame_size)
        return;
    mp3->cbr_header = header;
    mp3->cbr_bytes = per_second;
    mp3->cbr_rate = h.sample_rate;
}

/* Seeks to the frame of timestamp by its number. Its place can be a byte
 * off, by the padding. An error when that frame is not there. */
static int cbr_seek(AVFormatContext *s, int64_t timestamp, int flags)
{
    MP3DecContext *mp3 = s->priv_data;
    int64_t base = ffformatcontext(s)->data_offset;
    int64_t n = av_rescale_rnd(FFMAX(timestamp, 0), 1, mp3->frame_duration,
                               flags & AVSEEK_FLAG_BACKWARD ? AV_ROUND_DOWN : AV_ROUND_UP);
    if (n >= mp3->frames)
        return AVERROR(EINVAL);
    int64_t pos = base + av_rescale_rnd(n, mp3->cbr_bytes, mp3->cbr_rate, AV_ROUND_DOWN);
    for (int64_t at = FFMAX(pos - 1, base); at <= pos + 1; at++) {
        uint32_t header, next;
        int size = check(s->pb, at, &header);
        if (size == CHECK_SEEK_FAILED)
            return AVERROR(EIO);
        if (size < 0 || (header ^ mp3->cbr_header) & CBR_MASK)
            continue;
        /* The last frame has none after it. */
        if (n + 1 < mp3->frames &&
            (check(s->pb, at + size, &next) < 0 || (header ^ next) & CBR_MASK))
            continue;
        int64_t ret = avio_seek(s->pb, at, SEEK_SET);
        if (ret < 0)
            return ret;
        avpriv_update_cur_dts(s, s->streams[0], n * mp3->frame_duration);
        return 0;
    }
    return AVERROR_INVALIDDATA;
}

