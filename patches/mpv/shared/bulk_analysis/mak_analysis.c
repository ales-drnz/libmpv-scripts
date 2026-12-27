/* MAK_WAVEFORM_PATCH_V5 ─── the life of one analysis. See mak_analysis.h. */
#include <stdlib.h>

#include "mpv_talloc.h"

#include "audio/mak_analysis.h"
#include "audio/mak_core.h"
#include "audio/mak_waveform_internal.h"

atomic_bool mak_analysis_exiting;

/* No talloc parent: the last reference can go on any thread. */
static struct mak_analysis *analysis_new(struct mak_core *core)
{
    struct mak_analysis *an = talloc_zero(NULL, struct mak_analysis);
    atomic_store(&an->refs, 1);
    atomic_store(&an->loud_on, core->loudness_on);
    mp_mutex_init(&an->wave_lock);
    mp_mutex_init(&an->loud_lock);
    return an;
}

struct mak_analysis *mak_analysis_ref(struct mak_analysis *an)
{
    atomic_fetch_add(&an->refs, 1);
    return an;
}

void mak_analysis_unref(struct mak_analysis *an)
{
    if (!an || atomic_fetch_sub(&an->refs, 1) != 1)
        return;
    mak_wave_reset_locked(an);
    free(an->key.url);
    mp_mutex_destroy(&an->wave_lock);
    mp_mutex_destroy(&an->loud_lock);
    talloc_free(an);
}

struct mak_analysis *mak_analysis_current(struct mak_core *core)
{
    if (!core->analysis)
        core->analysis = analysis_new(core);
    return core->analysis;
}

void mak_analysis_drop(struct mak_core *core)
{
    if (core->analysis)
        atomic_store(&core->analysis->cancelled, true);
    mak_analysis_unref(core->analysis);
    core->analysis = NULL;
}

struct mak_analysis *mak_analysis_begin(struct mak_core *core)
{
    mak_analysis_drop(core);
    struct mak_analysis *an = mak_analysis_current(core);
    /* Before any strategy arms: a client that polls meanwhile reads
     * "decoding", not "idle". */
    an->wave.state = MAK_WAVE_DECODING;
    return an;
}
