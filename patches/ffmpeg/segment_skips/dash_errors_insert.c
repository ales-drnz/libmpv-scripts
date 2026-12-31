/* MAK_SEGMENT_SKIPS_V5: closes what a representation read of its fragment,
 * which is read again from its start by the reopen that follows. */
static void mak_forget_error(struct representation *pls)
{
    DASHContext *c = pls->parent->priv_data;

    ff_format_io_close(pls->parent, &pls->input);
    pls->MAK_READ_DONE
    pls->is_restart_needed = 0;
    pls->cur_seg_offset = 0;
    pls->init_sec_buf_read_offset = 0;
    mak_segment_reset(&pls->mak, c->mak_read_on, &c->mak_may_skip, &c->skipped_segments);
}

/* MAK_SEGMENT_SKIPS_V5: hands on the error of a representation in use, or, in
 * a live manifest, which cannot seek, reads its fragment again after that. */
static int mak_check_errors(AVFormatContext *s, struct representation **p, int n)
{
    DASHContext *c = s->priv_data;

    for (int i = 0; i < n; i++) {
        int needed = !p[i]->nb_assoc_stream;

        if (!p[i]->mak.error)
            continue;
        for (int j = 0; j < p[i]->nb_assoc_stream; j++)
            needed |= p[i]->assoc_stream[j]->discard < AVDISCARD_ALL;
        if (!needed) {
            mak_forget_error(p[i]);
            continue;
        }
        if (c->is_live && p[i]->mak.told) {
            mak_forget_error(p[i]);
            reopen_demux_for_component(s, p[i]);
        }
        if (p[i]->mak.error) {
            p[i]->mak.told = 1;
            return p[i]->mak.error;
        }
    }
    return 0;
}

