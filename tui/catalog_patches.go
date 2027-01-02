// Copyright © 2026 & onwards, Alessandro Di Ronza <ales.drnz@gmail.com>.
// All rights reserved.
// Use of this source code is governed by BSD 3-Clause license that can be found in the LICENSE file.

package main

// PatchItem is one source patch applied to mpv/ffmpeg during the build that the
// user can turn on or off from Settings ▸ Patches. The ID matches the token the
// build scripts check in DISABLED_PATCHES (see scripts/shared/_audio_only.sh).
//
// Only the "feature" and size-reduction patches are listed. Three of them act
// on one platform only and are no-ops elsewhere: strip_win_resources and
// timer_resolution on Windows, audiotrack on Android. The per-platform
// build-correctness patches (Apple/iOS/Windows/Android fixups, rubberband in
// the GPL build, libplacebo) and the structural patch_optional_deps are always applied and
// aren't user-toggleable, so they're not listed here. Everything listed is
// freely toggleable: the build's config audit adapts to the selection, so no
// entry needs to be locked.
type PatchItem struct {
	ID        string // token in DISABLED_PATCHES, e.g. "pcm_tap"
	Title     string
	Desc      string
	Category  string // "mpv runtime" or "FFmpeg"
	Required  bool   // locked — build/config audit depends on it
	DefaultOn bool
}

// patchesCatalog lists the toggleable source patches, in display order.
//
// Two flavours share the DefaultOn:true + DISABLED_PATCHES mechanism:
//   - feature patches (mpv runtime / FFmpeg): DefaultOn means the FEATURE is
//     added; unchecking removes it.
//   - "Size reduction" strip patches: DefaultOn means the STRIP is applied (the
//     subsystem is removed for a smaller audio-only binary); unchecking RESTORES
//     the feature. The build scripts gate every coupled step on the same
//     patch_on <id>, so a toggle is self-consistent across ffmpeg configure
//     and the config audit.
func patchesCatalog() []PatchItem {
	return []PatchItem{
		// ── Size reduction (audio-only strips — DefaultOn = removed) ────────
		// Default-applied; uncheck to restore the corresponding feature.
		{ID: "strip_swscale", Title: "Strip libswscale", Desc: "Drop the pixel scaler (~1.5M) — audio-only never scales. Restoring it also needs ‘Strip GPU/render’ off (terminal VOs include libswscale).", Category: "Size reduction", DefaultOn: true},
		{ID: "strip_mpv_dead", Title: "Strip GPU/render/screenshot", Desc: "Remove the GPU/shader render stack, screenshot, encode mode, bitmap-sub decode and terminal VOs (~0.7M). Uncheck to restore mpv's video paths.", Category: "Size reduction", DefaultOn: true},
		{ID: "strip_win_resources", Title: "Strip Windows icon/resources", Desc: "Drop the mpv icon/manifest/version from the Windows DLL (~267K). No-op on non-Windows targets.", Category: "Size reduction", DefaultOn: true},

		// ── mpv runtime (applied via apply_mpv_patches_common) ──────────────
		// (patch_optional_deps is build infrastructure — always applied, not a
		// user-facing toggle, so it isn't listed here.)
		{ID: "afmt_reset", Title: "Audio-format reset", Desc: "Reset the audio-format property to auto via the API", Category: "mpv runtime", DefaultOn: true},
		{ID: "prefetch", Title: "Prefetch hook and state", Desc: "An on_prefetch hook that resolves the URL of the next entry while the current one plays (e.g. Plex URLs), and the observable 'prefetch-state' for a Prefetching… UI", Category: "mpv runtime", DefaultOn: true},
		{ID: "audio_output_state", Title: "Audio-output state", Desc: "Observable 'audio-output-state' (connecting/failed)", Category: "mpv runtime", DefaultOn: true},
		{ID: "exclusive_output", Title: "Exclusive output state", Desc: "Observable 'audio-exclusive-state': whether the output has the device for itself, and why not. On macOS a second player with the same device no longer takes it from the first", Category: "mpv runtime", DefaultOn: true},
		{ID: "soft_volume", Title: "Low volume", Desc: "The volume applies as it is on an output of 16 or 32-bit samples, where 12 of 100 and below was silence", Category: "mpv runtime", DefaultOn: true},
		{ID: "embedded_cover_art", Title: "Embedded cover art", Desc: "Expose embedded album-art bytes + MIME as properties", Category: "mpv runtime", DefaultOn: true},
		{ID: "pcm_tap", Title: "PCM tap (visualizer)", Desc: "'pcm-tap-frame' post-DSP samples for spectrum visualizers", Category: "mpv runtime", DefaultOn: true},
		{ID: "bulk_analysis", Title: "Bulk waveform analysis", Desc: "Whole-file min/max waveform envelope on load, decoded from the cache for an HTTP file, and for a stream of unknown length with 'waveform-duration-hint'", Category: "mpv runtime", DefaultOn: true},
		{ID: "loudness_scan", Title: "Offline loudness scan", Desc: "EBU R128 integrated/LRA/true-peak on load (ReplayGain for untagged files). Rides Bulk waveform analysis — disabled with it.", Category: "mpv runtime", DefaultOn: true},
		{ID: "filter_label_tap", Title: "Per-filter audio tap", Desc: "Pre/post tap per filter for plug-in–style meters", Category: "mpv runtime", DefaultOn: true},
		{ID: "chain_eof", Title: "Keep EOF on filter changes", Desc: "Refresh-seek when an af change frees a filter holding the end of file (or resend the EOF when the stream cannot seek), so playback does not stall at the end", Category: "mpv runtime", DefaultOn: true},
		{ID: "gapless_tail", Title: "Play the gapless tail after an underrun", Desc: "Restart a push output (ALSA, PulseAudio, the web output) that ran dry in the last buffer of a file with gapless audio, and park a pull output (PipeWire, AudioUnit, WASAPI) only once its device played its last samples, so keep-open does not park with the tail unplayed", Category: "mpv runtime", DefaultOn: true},
		{ID: "end_wakeup", Title: "Start a short range at once", Desc: "Wake the player when the audio reaches 'end' before the output's queue is full, so a file cut with end or length starts and ends without waiting for another event", Category: "mpv runtime", DefaultOn: true},
		{ID: "position_speed", Title: "Position across a speed change", Desc: "Count what the output still holds at the speed it was made at, so the position does not jump by up to half a second when the speed changes", Category: "mpv runtime", DefaultOn: true},
		{ID: "entry_tail", Title: "Play the end before a start or a dead entry", Desc: "Keep what the output still holds of a file when the next entry has a 'start' or does not open, so its last 0.3 s are heard, and hold the position of the next one at its start meanwhile", Category: "mpv runtime", DefaultOn: true},
		{ID: "keep_open_park", Title: "Keep-open park apart from a pause", Desc: "'keep-open-parked' says keep-open parked the file at its end with the output played out, and a pause of the client in the gapless tail pauses at once instead of draining the output first", Category: "mpv runtime", DefaultOn: true},
		{ID: "lavfi_eof_passthrough", Title: "EOF before data through lavfi", Desc: "Pass an EOF that reaches a new audio filter before any data straight on, so a filter that takes no float (hdcd) is not disabled", Category: "mpv runtime", DefaultOn: true},
		{ID: "hotplug_core_thread", Title: "Audio output and hotplug on the core thread", Desc: "Close the audio output and the audio device watcher on the thread that created them, so a libmpv destroyed from another thread does not crash on Windows (WASAPI is COM)", Category: "mpv runtime", DefaultOn: true},
		{ID: "playlist_prev_dos_path", Title: "playlist-prev-playlist on Windows paths", Desc: "Build the playlist-path prefixes as copies, so playlist-prev-playlist does not touch freed memory on Windows", Category: "mpv runtime", DefaultOn: true},
		{ID: "playlist_no_current", Title: "Playlist commands with no current entry", Desc: "playlist-next-playlist and playlist-prev-playlist fail on an idle core with no current entry (after stop keep-playlist) instead of reading the source playlist of a missing entry (a crash)", Category: "mpv runtime", DefaultOn: true},
		{ID: "chapter_list_reset", Title: "Current chapter after a new chapter-list", Desc: "Forget the last chapter seek when chapter-list is set, so a shorter list does not leave chapter past its end or make chapter-metadata read beyond it (a crash)", Category: "mpv runtime", DefaultOn: true},
		{ID: "seek_while_loading", Title: "Seek while a file opens", Desc: "A seek sent while a file opens is kept and made at the start of its playback, as the start option is, instead of refused: a track over the network plays from where the client sought, not from its beginning", Category: "mpv runtime", DefaultOn: true},
		{ID: "start_preroll", Title: "Right samples from a start", Desc: "Decode an entry with 'start' (or a seek sent while it opened, or a seek in an MP3) from 0.5 s before it, so an MP3, an AAC in ADTS or an Opus file is right from its first sample instead of after the first 20 to 450 ms", Category: "mpv runtime", DefaultOn: true},
		{ID: "fd_pread", Title: "fd:// streams at their own position", Desc: "Read an fd://N of a regular file (an Android content:// URI) with pread at each stream's own position, so the prefetch of the same entry or a second player does not move the offset the current file reads at", Category: "mpv runtime", DefaultOn: true},
		{ID: "af_command_args", Title: "af-command keeps its value", Desc: "A successful af-command updates the arguments af and the filter keep, so a seek, a track switch or the next file keeps the value set live and af reads it; a lavfi graph plays it again instead, and a command sent before a graph starts waits for it; 'af-command-saves-args' and 'af-command-replays-graphs' tell a client the patch is in", Category: "mpv runtime", DefaultOn: true},
		{ID: "read_error", Title: "Read errors at the end of a file", Desc: "Tell a file cut short by a read error from one that ended: 'demuxer-read-error', 'demuxer-skipped-segments' and four END_FILE fields (with the entry's duration and position). Its FFmpeg side keeps a cut HTTP body short after a failed reconnect, counts the HLS and DASH segments lost to errors, and asks again for one the server refuses. A seek after the error tries the read again", Category: "mpv runtime", DefaultOn: true},
		{ID: "open_error", Title: "Why a file failed to open", Desc: "Two END_FILE fields tell why a file failed to open: the network, the content, a block (HTTP 401 or 403, a certificate refused, a captive portal) or the server, with the error code. Needs read_error", Category: "mpv runtime", DefaultOn: true},
		{ID: "gapless_chain", Title: "Audio filters across a gapless change", Desc: "Keep the audio filter chain, with its state and the samples it holds back, from one file to the next of a gapless change, so an equalizer, a limiter or a convolution goes on as in one file instead of starting over with a click at the join", Category: "mpv runtime", DefaultOn: true},
		{ID: "gapless_range", Title: "Audio filters across entries with a start or an end", Desc: "Keep the audio filter chain also across a gapless change between entries cut with 'start' and 'end' (a CUE sheet, chapters as tracks): the range is cut before the filters, and what they hold of one entry plays right before the next. Needs gapless_chain", Category: "mpv runtime", DefaultOn: true},
		{ID: "filter_drain", Title: "Switch a filter off without a jump", Desc: "A filter taken out of the chain while a file plays (a limiter switched off) plays the samples it holds first, instead of cutting them out of the track, and the audio on its way between two filters is kept when one goes in or out. Needs chain_eof", Category: "mpv runtime", DefaultOn: true},
		{ID: "effect_time", Title: "Position with an effect that changes the length", Desc: "With asetrate or atempo in the chain, the position, a seek, an A-B loop, 'start' and 'end' are in the time of the track, and the position goes at the speed that is heard", Category: "mpv runtime", DefaultOn: true},
		{ID: "audio_params", Title: "A new audio format is told", Desc: "An observer of 'audio-params' is told each time the format of the audio changes, also when the output stays as it is", Category: "mpv runtime", DefaultOn: true},
		{ID: "network_hold", Title: "Hold the entry on a network error", Desc: "With network-hold on, a read error holds the file at the end of what it read and a failed open for the network holds the playlist, instead of moving to the next entry. A source the server no longer has is held too, and a refused segment is skipped only when the client asks. Needs read_error and open_error", Category: "mpv runtime", DefaultOn: true},
		{ID: "timer_resolution", Title: "Windows timer-resolution fix", Desc: "Stop mpv pinning the system-wide 1 ms timer at init (it fights DWM frame-pacing → host UI micro-stutter). No-op on non-Windows targets.", Category: "mpv runtime", DefaultOn: true},
		{ID: "audiotrack", Title: "Android AudioTrack output fixes", Desc: "Fix mpv's default Android output: the thread waits instead of spinning when there is nothing to play, audio-stream-silence feeds silence, a track that dies with audioserver reloads the output instead of going silent, and a pause no longer drops the audio the track held. No-op on non-Android targets.", Category: "mpv runtime", DefaultOn: true},

		// ── FFmpeg (applied via apply_ffmpeg_patches) ───────────────────────
		{ID: "libsmb2", Title: "SMB2 / NAS playback", Desc: "Adds the libsmb2 protocol (Samba/NAS)", Category: "FFmpeg", DefaultOn: true},
		{ID: "advanced_editlist", Title: "Fragmented-MP4 edit lists", Desc: "DASH segments keep their edit list (no cut at each segment)", Category: "FFmpeg", DefaultOn: true},
		{ID: "dash_keepalive", Title: "DASH HTTP keep-alive", Desc: "Reuse connections in the DASH demuxer (Plex/Jellyfin)", Category: "FFmpeg", DefaultOn: true},
		{ID: "embed_cacert", Title: "Embedded CA certificates", Desc: "Compile the Mozilla CA root store into libmpv so HTTPS verification works with no on-device cert file (sandboxed macOS, iOS, Android)", Category: "FFmpeg", DefaultOn: true},
		{ID: "tls_extra_ca", Title: "Extra trusted certificates", Desc: "TLS option ca_extra_file: certificates trusted on top of the root store, for a home server with a self-signed certificate or a private CA (stream-lavf-o)", Category: "FFmpeg", DefaultOn: true},
	}
}
