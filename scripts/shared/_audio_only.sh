# Copyright © 2026 & onwards, Alessandro Di Ronza <ales.drnz@gmail.com>.
# All rights reserved.
# Use of this source code is governed by BSD 3-Clause license that can be found in the LICENSE file.

# Audio-only ffmpeg flags + shared patch application across the 9
# build_libmpv_<platform>.sh scripts. Sourced by every one of them (the tvOS
# one runs the iOS one), by verify_binaries.sh and by write_manifest.sh. It
# sources the rest at its end: _record.sh, _config.sh, _patches.sh, _elf.sh.
#
# Strategy: keep all demuxers (so the consumer can open any container,
# including mixed audio+video files like .mkv/.mp4 — mpv ignores video
# tracks and decodes only audio); protocols are a whitelist (see
# --enable-protocol in ffmpeg_common_args); strip out video
# decoders/encoders and swscale; keep only the spdif muxer, which
# audio-spdif passthrough wraps AC3/DTS in; drop avdevice (no
# capture/output devices needed for a playback-only library).
#
# A curated audio-filter whitelist is enabled (AUDIO_FILTERS, ~100 entries) via
# --disable-filters + --enable-filter. Video filters are stripped — and a blanket
# `--enable-filters` would link the full ~400-filter
# libavfilter (~5 MB), which is wasted for audio. The typed-DSP API +
# `setCustomAudioFilters` get full coverage; the few entries that need
# external deps (flite, ladspa, lv2) are omitted because we don't link
# those libraries.
#
# Add a new codec/parser/bsf here and the next rebuild on every
# platform picks it up — the per-platform scripts reference these
# variables directly.

# ── Audio decoders mpv recognises on the audio path ──────────────────────────
# One variable, built up category-by-category — the SAME grouping (and order)
# as the build TUI's Settings catalog in `tui/catalog.go`, so the shell list
# and the UI stay symmetric. ffmpeg ignores ordering, so the split is purely
# for readability. The final string is what gets passed to `--enable-decoder=`
# on every platform; ffmpeg's configure silently skips entries it can't link
# (e.g. the Apple `*_at` decoders on non-Apple hosts, because
# `AudioToolbox.framework` isn't in the cross sysroot), and
# `verify_ffmpeg_config` then asserts each per-OS subset compiled exactly as
# expected.
#
# Every entry is testable: either via a fixture in test/fixtures/codec/
# (end-to-end decode) or via the registry-presence test in the Dart
# suite (`registry_coverage_test.dart`).
#
# Coverage:
#   Lossy:    aac (+latm), ac3, eac3, mp1/2/3 (+ float/adu/on4 variants),
#             opus, vorbis, wma v1/v2/voice/pro, atrac3/3p/9, cook, sipr,
#             speex, nellymoser, gsm, gsm_ms, musepack v7/v8,
#             adpcm_ima_qt, adpcm_ms, ralf
#   Lossless: alac, flac, mlp, truehd, tta, wavpack, wmalossless, ape, shorten
#   Surround: dca (DTS/DTS-HD), mlp, truehd
#   Pro/broadcast: s302m
#   DSD/SACD: dsd_lsbf(_planar), dsd_msbf(_planar)
#   PCM:      every bit-depth × endianness × float/int combo + alaw / mulaw /
#             bluray / dvd / lxf / vidc / s24daud
#   Apple HW: aac_at, alac_at, mp3_at — backed by AudioToolbox.framework.
#             On Apple Silicon (M-series, iPhone/iPad) these offload to
#             the dedicated audio decode block / AMX matrix unit —
#             ~3-5× lower CPU per decoded file, noticeably better battery
#             on iOS. NOT auto-selected by ffmpeg (the software variant
#             registers first); enable with `setRawProperty('ad',
#             'mp3_at,aac_at,alac_at')`.
AUDIO_DECODERS=""
# ── Lossy ───────────────────────────────────────────────────────────────────
AUDIO_DECODERS+="aac,aac_latm,ac3,eac3,dca,opus,vorbis,mp1,mp1float,mp2,mp2float,mp3,mp3float,mp3adu,mp3adufloat,mp3on4,mp3on4float,cook,sipr,ralf,speex,nellymoser,gsm,gsm_ms,atrac3,atrac3p,atrac9,mpc7,mpc8,wmav1,wmav2,wmapro,wmavoice"
# ── Lossless ────────────────────────────────────────────────────────────────
AUDIO_DECODERS+=",alac,flac,ape,tta,wavpack,wmalossless,mlp,truehd,shorten,s302m"
# ── DSD ─────────────────────────────────────────────────────────────────────
AUDIO_DECODERS+=",dsd_lsbf,dsd_lsbf_planar,dsd_msbf,dsd_msbf_planar"
# ── ADPCM ───────────────────────────────────────────────────────────────────
AUDIO_DECODERS+=",adpcm_ima_qt,adpcm_ima_wav,adpcm_ms"
# ── PCM ─────────────────────────────────────────────────────────────────────
AUDIO_DECODERS+=",pcm_alaw,pcm_mulaw,pcm_vidc,pcm_bluray,pcm_dvd,pcm_lxf,pcm_s24daud,pcm_f16le,pcm_f24le,pcm_f32be,pcm_f32le,pcm_f64be,pcm_f64le,pcm_s8,pcm_s8_planar,pcm_s16be,pcm_s16be_planar,pcm_s16le,pcm_s16le_planar,pcm_s24be,pcm_s24le,pcm_s24le_planar,pcm_s32be,pcm_s32le,pcm_s32le_planar,pcm_s64be,pcm_s64le,pcm_u8,pcm_u16be,pcm_u16le,pcm_u24be,pcm_u24le,pcm_u32be,pcm_u32le"
# ── Apple HW ────────────────────────────────────────────────────────────────
AUDIO_DECODERS+=",aac_at,alac_at,mp3_at"
export AUDIO_DECODERS

# ── Audio parsers (pre-decoder bitstream parsers) ────────────────────────────
# Same sectioned shape as AUDIO_DECODERS for consistency. Parsers
# operate on raw bitstreams before any decoder is involved, so there
# are no Apple-only variants — the cross-platform set is the whole list.
# NOTE: this is only the EXPLICITLY-requested set. ffmpeg's configure also
# `select`s a parser automatically when a kept decoder/demuxer needs it — e.g.
# `mlp_decoder_select="mlp_parser"` + `truehd_decoder_select="mlp_parser"` mean
# CONFIG_MLP_PARSER=1 in every build (verified), so bare raw .mlp/.thd
# elementary streams parse even though `mlp` is not listed here. So a decoder
# can never end up without its required parser. verify_ffmpeg_config asserts
# every entry here actually compiled (a defence-in-depth coverage check).
AUDIO_PARSERS=""
# ── all OSes ─────────────────────────────────────────────────────────────────
AUDIO_PARSERS+="aac,aac_latm,ac3,cook,dca,flac,mpegaudio,opus,vorbis"
export AUDIO_PARSERS

# ── Audio filters (libavfilter) — explicit whitelist ─────────────────────────
# Every filter here MUST be usable in mpv's `--af` chain, which means
# strictly 1 audio input → 1 audio output. mpv's lavfi-bridge gate
# (`is_usable` in filters/f_lavfi.c) rejects anything else with
# "Option af: 'lavfi-X' isn't supported" or fails at init with
# "exactly 2 pads required". The one exception is the Graph group at the
# end: filters that only work inside a `lavfi=graph=...` entry, whose graph
# as a whole has one input and one output. Excluded categories (do not
# re-add):
#   - 2-input: acrossfade, sidechaincompress, sidechaingate, amultiply,
#     aap, anlmf, anlms, arls, apsnr, asdr, asisdr, axcorrelate
#   - multi-input dynamic (init fails on chain build): amerge,
#     ainterleave, join (amix and afir are in the Graph group)
#   - multi-output: acrossover, channelsplit (asplit is in the Graph group)
#   - source filters (0-input — would need libavdevice + lavfi indev,
#     not built in this audio-only flavour): aevalsrc, afdelaysrc,
#     afireqsrc, afirsrc, anoisesrc, anullsrc, hilbert, sinc, sine (amovie,
#     which reads a file through libavformat, is in the Graph group)
#   - sink filters: anullsink (the AO already terminates the chain)
# Skipped because of external pkg-config deps we don't bundle:
#   - bs2b      (libbs2b) — use `crossfeed` instead, native ffmpeg, same idea
#   - asr       (pocketsphinx) — speech recognition
#   - azmq      (libzmq) — ZeroMQ command bridge
#   - sofalizer (libmysofa) — binaural HRTF
#   - flite     (libflite) — TTS
#   - ladspa, lv2 — plugin hosts requiring system plugin dirs
# `rubberband` (librubberband, GPL-2.0+) is in the GPL build only (LIBMPV_GPL=1,
# see gpl_build below), which appends it to this list, passes
# `--enable-librubberband` and builds mpv's native `af_rubberband.c` with
# `-Drubberband=enabled`. The default LGPL build has neither.
# Filters dropped from the whitelist for the 0.1.0 cut (debug / utility
# only — they have no business in a music-player API):
#   abench, acopy, acue, alatency, aloop, ametadata, anull, aperms,
#   arealtime, areverse, asegment, aselect, asendcmd, asetnsamples, asetpts,
#   asettb, ashowinfo, asidedata, aspectralstats, astats, astreamselect,
#   atrim, silencedetect, volume, volumedetect.
# aintegral and asetrate came back later and are in the list below.
# The decoder-side `--replaygain` (typed `ReplayGainSettings`) and `volume`
# (typed `setVolume` / `setVolumeGain`) cover the corresponding user-facing
# concepts; the lavfi `replaygain` filter would shadow ours so it's
# dropped too.
# Built up by category — the SAME grouping as the build TUI's Settings
# catalog (tui/catalog.go), so the shell list and the UI stay symmetric.
# ffmpeg ignores ordering; the split is purely for readability.
AUDIO_FILTERS=""
# ── Dynamics ────────────────────────────────────────────────────────────────
AUDIO_FILTERS+="acompressor,alimiter,agate,adrc,compand,mcompand,dynaudnorm,speechnorm,deesser,adynamicequalizer,adynamicsmooth,apsyclip,asoftclip,acrusher,crystalizer,aexciter"
# ── EQ & Filtering ──────────────────────────────────────────────────────────
AUDIO_FILTERS+=",equalizer,anequalizer,superequalizer,firequalizer,bass,treble,highpass,lowpass,highshelf,lowshelf,tiltshelf,bandpass,bandreject,allpass,biquad,aiir,atilt,asubboost,asubcut,asupercut,asuperpass,asuperstop,aemphasis"
# ── Spatial / Stereo ────────────────────────────────────────────────────────
AUDIO_FILTERS+=",stereotools,stereowiden,extrastereo,crossfeed,haas,surround,earwax,pan,channelmap,virtualbass,dialoguenhance,adecorrelate"
# ── Time / Pitch ────────────────────────────────────────────────────────────
AUDIO_FILTERS+=",atempo,asetrate,aresample,aformat,adelay,apad,compensationdelay,afade,aphaseshift,afreqshift"
# ── Modulation / FX ─────────────────────────────────────────────────────────
AUDIO_FILTERS+=",aecho,chorus,flanger,aphaser,apulsator,tremolo,vibrato"
# ── Restoration / Noise ─────────────────────────────────────────────────────
AUDIO_FILTERS+=",afftdn,afwtdn,anlmdn,arnndn,adeclick,adeclip,adenorm,aderivative,aintegral,dcshift,hdcd,silenceremove"
# ── Loudness / Metering ─────────────────────────────────────────────────────
AUDIO_FILTERS+=",loudnorm,ebur128,drmeter"
# ── Misc / Analysis ─────────────────────────────────────────────────────────
AUDIO_FILTERS+=",aeval,afftfilt,acontrast"
# ── Graph ───────────────────────────────────────────────────────────────────
# Only inside a lavfi=graph entry: amovie reads an impulse response file
# (any format and protocol libavformat has) into the graph, afir convolves
# the audio with it, headphone renders channels to binaural stereo with
# HRIRs, asplit and amix make a dry and wet mix. The kit's ConvolutionEffect
# and HeadphoneEffect write these graphs.
AUDIO_FILTERS+=",amovie,afir,headphone,asplit,amix"
export AUDIO_FILTERS

# ── Audio bitstream filters (auto-inserted by demuxers) ──────────────────────
# `aac_adtstoasc` is auto-inserted by the MP4/MOV/FLV/LATM muxers when copying
# AAC ADTS streams — without it some .m4a/.mp4 files fail to open.
# `extract_extradata` is auto-inserted by many demuxers to materialise codec
# extradata before the decoder runs. `null` and `setts` are pass-through
# helpers used internally by ffmpeg.
export AUDIO_BSFS="aac_adtstoasc,extract_extradata,null,setts"

# ── User overrides (generated by the build TUI's Settings page) ──────────────
# The Go build TUI (`./build` ▸ Settings) writes _user_overrides.sh next to
# this file when the user trims the decoder / filter selection. It re-exports
# AUDIO_DECODERS / AUDIO_FILTERS with the customised set, overriding the
# curated defaults above. Absent by default → the whitelists above are used
# verbatim. Because ffmpeg_common_args() below expands $AUDIO_* at call time,
# sourcing the override here (before any build calls that function) is enough.
#
# Required decoders the config audit asserts (aac, flac, mp3, opus, vorbis,
# alac, + Apple *_at) are force-kept by the TUI, so a customised set never
# trips verify_ffmpeg_config. The Apple *_at decoders stay in the list on
# every platform; ffmpeg silently skips them where AudioToolbox is absent,
# exactly as with the default list.
_ao_overrides="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)/_user_overrides.sh"
if [[ -f "$_ao_overrides" ]]; then
  # shellcheck source=/dev/null
  source "$_ao_overrides"
fi
unset _ao_overrides

# patch_on <id> — true unless <id> is listed (space-separated) in the
# DISABLED_PATCHES override the Settings ▸ Patches tab writes. Used by the
# apply_*_patches functions below to skip user-disabled feature patches.
patch_on() {
  case " ${DISABLED_PATCHES:-} " in
    *" $1 "*) return 1 ;;
    *) return 0 ;;
  esac
}

# ── License: LGPL by default, GPL on request ─────────────────────────────────
# The libmpv we publish is LGPL, version 3 or later: FFmpeg without
# --enable-gpl (LGPLv3 with --enable-version3, see ffmpeg_common_args) and mpv
# with -Dgpl=false (LGPLv2.1+), which lets an app link it under the LGPL's
# conditions whatever its own license. librubberband is GPL-2.0-or-later
# (Breakfast Quay also offers it under a commercial license), so it is not in
# that build.
#
# gpl_build — true only when LIBMPV_GPL=1, set in the environment or by the
# Settings ▸ License tab of the build TUI (it writes the override file). It
# turns on, together: FFmpeg --enable-gpl --enable-librubberband and its
# rubberband filter, mpv -Dgpl=true -Drubberband=enabled, the librubberband
# build of every platform, and the GPL-3.0-or-later license in the build
# record. Off by default; the release workflows never set it. A prefix built
# with the other setting is refused by write_build_record: clean the build
# directory after a change.
case "${LIBMPV_GPL:-0}" in
  0|1) ;;
  *) die "LIBMPV_GPL=${LIBMPV_GPL} (expected 0 or 1)" ;;
esac
gpl_build() { [[ "${LIBMPV_GPL:-0}" == "1" ]]; }

# The rubberband filter follows the license, also when an override lists the
# filters: FFmpeg would drop it without librubberband and the config audit
# would stop the build.
if gpl_build; then
  LIBMPV_LICENSE="GPL-3.0-or-later"
  case ",$AUDIO_FILTERS," in
    *",rubberband,"*) ;;
    *) AUDIO_FILTERS="${AUDIO_FILTERS:+$AUDIO_FILTERS,}rubberband" ;;
  esac
else
  LIBMPV_LICENSE="LGPL-3.0-or-later"
  AUDIO_FILTERS="$(printf ',%s,' "$AUDIO_FILTERS" | sed 's/,rubberband,/,/; s/^,//; s/,$//')"
fi
export AUDIO_FILTERS LIBMPV_LICENSE

# The rest of the shared build logic, in the order it always had:
source "$(dirname "${BASH_SOURCE[0]}")/_record.sh"
source "$(dirname "${BASH_SOURCE[0]}")/_config.sh"
source "$(dirname "${BASH_SOURCE[0]}")/_patches.sh"
source "$(dirname "${BASH_SOURCE[0]}")/_elf.sh"
