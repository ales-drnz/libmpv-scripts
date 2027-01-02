// MAK_EFFECT_TIME_PATCH_V1: the time of the track through a graph of one audio
// input and one audio output. What goes in and what comes out is counted in
// seconds of input, and what comes out at a count has the time and the speed
// that went in at it.
static bool mak_one_audio(struct lavfi *c)
{
    return c->num_in_pads == 1 && c->num_out_pads == 1 &&
           c->in_pads[0]->type == MP_FRAME_AUDIO &&
           c->out_pads[0]->type == MP_FRAME_AUDIO;
}

// Seconds of input in a second of output, as it is now: a command changes it.
// Followed from the output back to the input, as the branches of a graph play
// at once: where they meet, the first one tells.
// *changes: a filter on the way can change it. *drops: one of the graph leaves
// audio out or writes times of its own, so nothing can be counted.
static double mak_graph_speed(struct lavfi *c, bool *changes, bool *drops)
{
    double speed = 1;
    *changes = *drops = false;
    for (int n = 0; n < c->graph->nb_filters; n++) {
        const char *name = c->graph->filters[n]->filter->name;
        *drops |= !strcmp(name, "aselect") || !strcmp(name, "atrim") ||
                  !strcmp(name, "asetpts") || !strcmp(name, "aloop");
    }
    AVFilterContext *flt = c->out_pads[0]->buffer;
    for (; flt; flt = flt->nb_inputs ? flt->inputs[0]->src : NULL) {
        const char *name = flt->filter->name;
        double tempo = 1;
        if (!strcmp(name, "asetrate") && flt->nb_inputs && flt->nb_outputs &&
            flt->inputs[0]->sample_rate > 0) {
            speed *= flt->outputs[0]->sample_rate /
                     (double)flt->inputs[0]->sample_rate;
            *changes = true;
        } else if (!strcmp(name, "atempo") &&
                   av_opt_get_double(flt->priv, "tempo", 0, &tempo) >= 0) {
            speed *= tempo;
            *changes = true;
        }
    }
    return speed;
}

// Audio of another speed has times that do not go on with its samples. The
// filters that read them (afade, aeval, aresample with async) would make up for
// a hole or an overlap that is not there: they get times that do, from the
// first one on, and mak_time_out gives back the ones of the track.
static void mak_time_in(struct lavfi *c, struct mp_aframe *af, AVFrame *frame,
                        AVRational tb)
{
    if (!mak_one_audio(c))
        return;
    double pts = mp_aframe_get_pts(af), speed = mp_aframe_get_speed(af);
    struct mak_time *last = c->mak_num_times ? &c->mak_times[c->mak_num_times - 1] : NULL;
    bool goes_on = last && speed == last->speed &&
        (pts == MP_NOPTS_VALUE || (last->pts != MP_NOPTS_VALUE &&
         fabs(last->pts + (c->mak_in - last->at) * speed - pts) < 1e-6));
    if (!goes_on) {
        struct mak_time t = {.at = c->mak_in, .pts = pts, .speed = speed};
        MP_TARRAY_APPEND(c, c->mak_times, c->mak_num_times, t);
    }
    if (speed != 1 && !c->mak_timed) {
        c->mak_timed = true;
        c->mak_first = pts == MP_NOPTS_VALUE ? 0 : pts - c->mak_in;
    }
    if (c->mak_timed) {
        bool changes, drops;
        mak_graph_speed(c, &changes, &drops);
        if (!drops)
            frame->pts = llrint((c->mak_first + c->mak_in) / av_q2d(tb));
    }
    c->mak_in += mp_aframe_get_size(af) / (double)mp_aframe_get_rate(af);
}

static void mak_time_out(struct lavfi *c, struct mp_aframe *af)
{
    if (!mak_one_audio(c) || !c->mak_num_times)
        return;
    bool changes, drops;
    double speed = mak_graph_speed(c, &changes, &drops);
    double secs = mp_aframe_get_size(af) / (double)mp_aframe_get_rate(af) * speed;
    // The time of the middle of the frame: a count is a hair off a whole sample.
    while (c->mak_num_times > 1 && c->mak_times[1].at <= c->mak_out + secs / 2)
        MP_TARRAY_REMOVE_AT(c->mak_times, c->mak_num_times, 0);
    struct mak_time *t = &c->mak_times[0];
    double at = c->mak_out;
    c->mak_out += secs;
    if (changes && drops)
        return;
    // Another graph is left as it is, until audio of another speed comes in.
    if (!changes && !c->mak_timed)
        return;
    mp_aframe_set_speed(af, t->speed * speed);
    if (!drops) {
        mp_aframe_set_pts(af, t->pts == MP_NOPTS_VALUE ? MP_NOPTS_VALUE
                                  : t->pts + (at - t->at) * t->speed);
    }
}

