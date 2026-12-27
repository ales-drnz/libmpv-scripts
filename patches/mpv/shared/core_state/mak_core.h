/* MAK_CORE_STATE_PATCH_V1 ─── what the mak patches keep for one core.
 *
 * mp_create makes one per core, a child of mpv_global, which the audio
 * output (ao->global) and the filters (f->global) have too: so the samples,
 * the taps and the analysis of a player are never those of another one in
 * the process. It is freed with mpctx, the last thing mp_destroy does, when
 * the audio output, the filters and the clients are gone.
 *
 * Each patch owns one member and its type. A member is made on first use, by
 * a property on the core thread, as a talloc child of this struct, and stays
 * until the core goes: a player that uses none pays a few pointers. The
 * audio output reads its pointer from its own thread, so it is published
 * with an atomic store, and nothing is ever allocated there. */
#ifndef MP_AUDIO_MAK_CORE_H_
#define MP_AUDIO_MAK_CORE_H_

#include <stdatomic.h>
#include <stdbool.h>
#include <stdint.h>

#include "common/global.h"

struct mak_pcm_tap;
struct mak_tap_table;
struct mak_analysis;
struct mak_reader;

/* The tracks a player holds open to read their samples (audio/mak_reader.c):
 * two of the app, each with one that measures it, the one that plays and one
 * of the queue under analysis, and room for those about to close. */
#define MAK_READERS 8
struct mak_reader_slot {
    struct mak_reader *reader;   /* one reference, or NULL: free */
    int64_t            id;
    uint64_t           entry;    /* of the playlist */
    bool               busy;     /* a command reads it */
};

struct mak_core {
    _Atomic(struct mak_pcm_tap *) pcm_tap;   /* audio/out/mak_pcm_tap.c */
    _Atomic(struct mak_tap_table *) taps;    /* audio/mak_tap.c */

    /* The core thread alone reads and writes these. The analysis is counted
     * by reference, not a talloc child: its threads can outlive the core,
     * which lets go of it in mak_scan_core_release (audio/mak_scan.c). */
    struct mak_analysis *analysis;           /* audio/mak_analysis.c */
    bool waveform_on, loudness_on;           /* the two -enabled properties */

    /* With the core locked, by the core thread or by a command of its pool;
     * [reader_id] is the last one given. */
    struct mak_reader_slot readers[MAK_READERS];
    int64_t reader_id;
};

#endif
