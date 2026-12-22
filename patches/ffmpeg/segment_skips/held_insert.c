/* MAK_SEGMENT_SKIPS_V3: whether a segment, an init section or a playlist
 * that failed with err was lost to the network, a block or the server, and
 * not to its content. At the open (open 1) the end of the file is a
 * connection closed before the reply (http.c), lost to the network too. */
static int mak_segment_held(int err, int open)
{
    switch (err) {
    case AVERROR_EOF:
        return open;
    /* The content, as mak_open_cause() of mpv (patch_open_error.py)
     * classes a file that failed to open with it. */
    case AVERROR_EXIT:
    case AVERROR_INVALIDDATA:
    case AVERROR_HTTP_BAD_REQUEST:
    case AVERROR_HTTP_NOT_FOUND:
    case AVERROR_HTTP_OTHER_4XX:
    case AVERROR_PROTOCOL_NOT_FOUND:
    case AVERROR_DEMUXER_NOT_FOUND:
    case AVERROR_DECODER_NOT_FOUND:
    case AVERROR_STREAM_NOT_FOUND:
    case AVERROR_PATCHWELCOME:
    case AVERROR_BUG:
    case AVERROR(ENOENT):
    case AVERROR(ENOTDIR):
    case AVERROR(EISDIR):
    case AVERROR(ENOMEM):
    case AVERROR(EINVAL):
    case AVERROR(ENOSYS):
        return 0;
    }
    return err < 0;
}

