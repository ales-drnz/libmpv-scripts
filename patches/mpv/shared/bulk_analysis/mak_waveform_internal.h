/* MAK_WAVEFORM_PATCH_V5 ─── what the parts of the waveform share.
 *
 * The state is in struct mak_analysis (mak_analysis.h). mak_waveform.c holds
 * its gate and the bulk scan's results, mak_waveform_grow.c the envelope that grows from playback,
 * mak_waveform_fed.c the one a sequential decode fills, mak_waveform_read.c
 * the reader. Not an API: only these include it. */
#ifndef MP_AUDIO_MAK_WAVEFORM_INTERNAL_H_
#define MP_AUDIO_MAK_WAVEFORM_INTERNAL_H_

#include <stdatomic.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#include <libavutil/mem.h>

#include "mpv_talloc.h"
#include "osdep/threads.h"
#include <mpv/client.h>

#include "audio/mak_analysis.h"
#include "audio/mak_waveform.h"
#include "audio/mak_wave_fold.h"
#include "audio/mak_scan.h"

/* Fixed bin width for the ROLLING (live) window — 40 ms, matching the
 * progressive cadence. MAK_WAVE_ROLL_BIN_US is that same width as an exact
 * integer so the surfaced axis carries no float drift.
 *
 * Cache-driven eviction (mak_waveform_update_cache_range) is the normal way
 * bins leave the window; MAK_WAVE_ROLL_BINS is only a memory backstop against
 * a pathologically large demuxer back-buffer. 131072 bins × 40 ms ≈ 87 min
 * (~2.8 MB across the five arrays) — comfortably past mpv's default 125 MiB
 * back-buffer at typical audio bitrates, so eviction fires first and never
 * drops a still-seekable bin. If the back-buffer is enlarged far beyond that
 * AND the user scrolls past the cap, the oldest bins are dropped silently
 * (graceful: the absolute axis stays consistent). Raise this to cover a
 * deliberately huge back-buffer. */
#define MAK_WAVE_ROLL_BIN_SECS 0.04
#define MAK_WAVE_ROLL_BIN_US   40000   /* 0.04 s, exact — no float rounding */
#define MAK_WAVE_ROLL_BINS     131072

/* Frees the arrays and clears the axis. Under wave_lock. */
void mak_wave_reset_locked(struct mak_analysis *an);

#endif
