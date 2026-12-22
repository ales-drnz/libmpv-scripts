/* MAK_SEGMENT_SKIPS_V3: closes what a representation read of its fragment,
 * which is read again from its start by the reopen that follows. */
static void mak_forget_error(struct representation *pls)
{
    ff_format_io_close(pls->parent, &pls->input);
    pls->MAK_READ_DONE
    pls->is_restart_needed = 0;
    pls->cur_seg_offset = 0;
    pls->init_sec_buf_read_offset = 0;
    pls->mak_network_error = 0;
    pls->mak_error_told = 0;
}

/* MAK_SEGMENT_SKIPS_V3: hands on the error of a representation in use, or, in
 * a live manifest, which cannot seek, reads its fragment again after that. */
static int mak_check_errors(AVFormatContext *s, struct representation **p, int n)
{
    DASHContext *c = s->priv_data;

    for (int i = 0; i < n; i++) {
        int needed = !p[i]->nb_assoc_stream;

        if (!p[i]->mak_network_error)
            continue;
        for (int j = 0; j < p[i]->nb_assoc_stream; j++)
            needed |= p[i]->assoc_stream[j]->discard < AVDISCARD_ALL;
        if (!needed) {
            mak_forget_error(p[i]);
            continue;
        }
        if (c->is_live && p[i]->mak_error_told) {
            mak_forget_error(p[i]);
            reopen_demux_for_component(s, p[i]);
        }
        if (p[i]->mak_network_error) {
            p[i]->mak_error_told = 1;
            return p[i]->mak_network_error;
        }
    }
    return 0;
}

