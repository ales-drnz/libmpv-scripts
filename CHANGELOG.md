## [0.7.2] - 03-01-2027

**Changed**
- The libraries say `mpv v0.42.0+r39`, on the mpv 0.42.0 and FFmpeg 9.0.3 of r38.

**Fixed**
- With `asetrate` or `atempo`, the position is the one of the track and moves at the speed you hear.
- With `asetrate`, a seek, an A-B loop, `start` and `end` go where they say, and a seek no longer ends the file.
- With `atempo` or `asetrate`, an A-B loop lasts as long as the part it repeats.
- With `atempo`, the position of the next file of a gapless change starts from its own beginning.
- The tap of a filter with `asetrate` or `atempo` gives the samples of the instant that is heard.
- An observer of `audio-params` is told each new format, also when the output stays as it is.

## [0.7.1] - 02-01-2027

**Added**
- `mak-track-open` reads a live stream too, from what the player keeps of it, for a client that asks with its fourth argument.
- With `network-hold`, `demuxer-read-cause` says `gone` when the server no longer has what it was serving, and the entry waits instead of ending.
- `demuxer-read-skip` reads on after a segment of HLS or DASH that the server refuses, and asks once for the one after it.

**Changed**
- With `network-hold`, a segment that the server refuses is asked for up to four times in 2.5 seconds, only while there is sound left to play and not after a seek into it, and is no longer skipped without a word.
- With `network-hold`, a refused playlist or manifest that a server is still adding to is asked for in the same way, and the entry waits with `gone`.
- With `network-hold`, the entry also waits when the server refuses the initialisation section of a live HLS stream.
- With `network-hold`, a segment that gets a 429 or a 5xx is asked for once, and the entry waits.
- When a refused segment stops an HLS or DASH stream from opening, it is opened once more after `on_load_fail`, and starts at the first segment that is there, up to fifty further on.
- On iOS and tvOS, a mono or stereo file opened paused no longer stops the sound of other apps: the audio session is activated when the sound starts.
- A reader of an HLS or DASH stream answers `not_kept` as soon as the download stops in the middle, and no longer waits for a retry.
- The libraries say `mpv v0.42.0+r38`, on the mpv 0.42.0 and FFmpeg 9.0.3 of r37.

**Fixed**
- An equaliser, bass, treble or pass filter with a frequency the track does not have no longer crashes when a command changes it.
- `dynaudnorm` with a curve that is not valid no longer crashes when a command changes it.
- An MP3 with a large tag at its end no longer shows a longer duration.
- Two DASH streams that open or read their manifest at the same moment no longer crash the process.
- A seek back in a DASH stream that was read to its end no longer ends the file.
- A seek in a live DASH stream that is interrupted ends, and no longer keeps the process from closing.
- The analysis of an HLS stream ends at a segment that the playlist marks with EXT-X-GAP, however short, and no longer joins the audio around it.
- A seek close to the end of a FLAC file without a seek table no longer ends the file.
- With `network-hold`, an HLS stream of type `EVENT` no longer ends when the server stops answering near the end of what it had listed at the start.
- With `network-hold`, an HLS stream whose segments are refused no longer fills the playlist with its segments.
- A seek in an HLS stream of MPEG-TS with AAC goes to its target instead of the start of the segment.
- After `demuxer-read-retry`, an HLS stream of MPEG-TS with AAC opened in the middle no longer plays seconds of sound again.
- After `demuxer-read-retry`, an HLS stream whose timestamps go back at an `EXT-X-DISCONTINUITY` no longer plays seconds of sound again.
- A web page that a server sends in place of a segment, a playlist or a manifest no longer ends the track in silence: the entry waits, as with a 403.
- A 401 while a file is read again is reported as `blocked`, and the login in the URL is sent.
- With `network-hold`, a segment that an HLS playlist marks with `EXT-X-GAP` is passed over without a request.
- An HLS or DASH stream without its first segments starts at the position the playlist gives to what is left, and no longer at 0.
- An HLS stream of bare AAC or MP3 segments keeps its position when segments are missing, and no sound plays twice.
- An HLS stream of bare AAC segments with timestamps in their ID3 tags no longer starts at the time of a later segment.
- An HLS stream of MP3 segments that each begin with a tag no longer gains time at each, and a few milliseconds no longer play twice after a retry.
- On iOS and tvOS, an output that played nothing no longer deactivates the audio session of the app as it closes.
- With gapless audio, a seek in pause to the last fraction of a second of a file no longer ends it before the resume, and its sound is heard.
- `time-pos` no longer jumps by up to half a second when the speed changes.
- With `network-hold`, the readers, the waveform and the loudness scan no longer wait for ever when a download stops while the player is paused, or while an entry is opened ahead.
- After a seek away from a download that had less than about a second and a seek back, the cache still holds the start of the track, and a reader still opens.
- `source-live` says yes for an HLS playlist of type `EVENT` that is still on the air.
- The waveform and the loudness scan of an HLS or DASH stream with a lost segment of a second or less no longer say they are ready.
- The waveform and the loudness scan of an Ogg Vorbis file no longer misplace about 9 ms of sound where the encoder goes from a long block to a short one, which could leave a bin empty.
- On the web, a download that the network drops for a moment is no longer taken for one that the server does not allow (CORS).

## [0.7.0] - 31-12-2026

**Added**
- `mak-track-open` and the other commands of the reader give exact samples of what the player downloads, HLS, DASH and streams that cannot seek included.
- The entry that comes next is read in the same way while it is opened ahead.
- The command `mak-track-growth` tells how many samples can be read without waiting, and whether more come.

**Changed**
- The commands of the reader answer `pending` for what is not downloaded yet, `not_kept` for what the cache no longer has, and `loading` for an entry that still opens.
- The waveform and the loudness scan of HLS and DASH streams of known length cover them whole.
- The libraries say `mpv v0.42.0+r37`, on the mpv 0.42.0 and FFmpeg 9.0.3 of r36.

**Fixed**
- A file is no longer read again from its start as it opens, which asked for the first two segments of HLS and DASH streams twice.
- HLS streams with AAC keep their cache at the first seek.
- With `exact=no`, a read in an M4A joined from several files is in its place.
- With `exact=yes`, a read in an MP4 with MP3, FLAC or ALAC whose times are a little off is in its place.
- An M4A no longer starts 1024 samples late.
- An HLS playlist of type `EVENT` that has no end yet starts at its first segment also when it is opened ahead.

## [0.6.1] - 28-12-2026

**Added**
- The property `audio-exclusive-state` tells whether the output has the device for itself, and why not.

**Changed**
- A seek in an MP3 of constant bitrate or in a FLAC with a seek table goes near its target with one request.
- An entry with `start` or `end` is opened ahead as the others are, and one with `start` is read from there.
- The loudness scan takes about a third less time, with the same values.
- Each Build plays through PipeWire, PulseAudio, ALSA and WASAPI, and listens to what comes out.
- The libraries say `mpv v0.42.0+r36`, on the mpv 0.42.0 and FFmpeg 9.0.3 of r35.

**Fixed**
- On macOS, two players of one process no longer take the exclusive device from each other.
- On macOS, an output that shares the device leaves its format to the program that has it.
- On Windows, an output whose exclusive mode is refused plays in shared mode instead of being silent.
- With PipeWire, an exclusive output on a sink in use plays in shared mode instead of opening again without end.
- With 16 and 24 bit output, a low volume is heard instead of being silent, and is as low as asked.
- An entry opened ahead is dropped when the playlist changes and another one is next.
- After a seek in an MP3 the samples are right from the first one, and match the position.
- After a seek while paused, `time-pos` is the time asked for.
- In an A-B loop, `time-pos` no longer goes below A.
- A filter that looks ahead no longer adds silence when the sample format changes between two entries.
- `mak-track-read` tells the end of the track also when the read stops on its last sample.

## [0.6.0] - 27-12-2026

**Added**
- The commands `mak-track-open`, `mak-track-read`, `mak-track-bins`, `mak-track-measure` and `mak-track-close` read the exact samples of a playlist entry, its waveform, its silences, its energy and its loudness.
- The property `source-live` tells a stream with no end known from a file.
- `scripts/prepush.sh` runs the light checks before a push, and the native tests of what changed.

**Changed**
- The waveform, the loudness scan, the output samples and the filter taps belong to each mpv core, where all the cores of a process shared one.
- The libraries say `mpv v0.42.0+r35`, on the mpv 0.42.0 and FFmpeg 9.0.3 of r34.
- The web module makes and destroys a core on a thread of its own with `mak_web_call()`, so its ABI is 4.
- The memcheck job runs in four parts, and the checks of a release start with one command.

**Fixed**
- The waveform and the loudness of AC-3 and E-AC-3 files no longer count the dynamic range compression, which playback leaves out.
- In the browser, a new core no longer freezes the page when every worker is busy.
- The check before a release reads the jobs that hung, and the failures of earlier runs on the same content.

## [0.5.4] - 27-12-2026

**Added**
- The check before a release also compares the Linux library with a list of its formats, filters, protocols and options kept in the repository.

**Changed**
- The libraries say `mpv v0.42.0+r34`, on the mpv 0.42.0 and FFmpeg 9.0.3 of r33.

**Fixed**
- Most audio filters go on without a break between entries cut from one file with `start` and `end`.
- An entry cut with `end` is no longer skipped after a filter that looks ahead, such as `superequalizer`.
- An entry cut with `end` keeps its last sample when a filter is on.
- An MP3, AAC or Opus entry with `start` is right from its first sample, where up to 0.35 seconds were wrong.
- A limiter taken out during playback plays the samples it holds, where the sound jumped by 5 ms.
- The waveform and the loudness of a file longer than it declares reach its end over HTTP too, with a `start` or a small cache, when the server supports range requests.
- A gzip reply served in ranges, or made of several parts, plays to its end.
- `arnndn` reads no memory past its last block.

## [0.5.3] - 25-12-2026

**Changed**
- The libraries say `mpv v0.42.0+r33`, on the mpv 0.42.0 and FFmpeg 9.0.3 of r32.

**Fixed**
- The end of a file is heard when the next entry has a `start` or does not open, where up to 0.35 seconds were lost.
- A file cut with `end` or `length` after a fraction of a second starts up to a quarter of a second sooner.
- The waveform and the loudness of a file reach its last samples.
- They also cover a file longer than it declares, over HTTP when it plays from its start and fits in the cache.
- The waveform of a stream of unknown length rolls when it is turned on during playback.
- A compressed HTTP reply with invalid data ends with an error, where the file never finished opening.
- HTTP 408 and 425 count as a server that fails for now, like 503, and not as a wrong file.
- An `https` address whose host ends with a dot opens.
- `adrc` and `apsyclip` read no memory past their last block, and `vibrato` starts from silence.

## [0.5.2] - 24-12-2026

**Added**
- The check before a release compares every library with the one before it, and fails when a format, a filter, a protocol or an option is gone.

**Changed**
- The libraries are 11 to 22% smaller, and the web module 6%, with the same formats, filters, protocols and options.
- OpenSSL no longer reads `openssl.cnf` or `OPENSSL_CONF`, and a client key with a password fails at once instead of asking for it.
- On Android, a crash report may miss a frame of the C dependencies.
- The menu has five tabs, and shows the steps and the log of the builds while they run.
- Stopping a build, quitting during one and deleting a Docker image ask for the key a second time.

**Removed**
- The choice to build with libass, which no published library had.

**Fixed**
- `audio-tap-frames` goes on to the end of the last track, where it stopped up to 0.4 seconds before it.

## [0.5.1] - 23-12-2026
### All platforms
**Fixed**
- A file that ends with `keep-open` on parks at its last position, where for a moment it could say one a few milliseconds before. Patch `keep_open_park`, V2.

**Changed**
- The libraries say `mpv v0.42.0+r31`, on the mpv, the FFmpeg and the other libraries of r30.

## [0.5.0] - 22-12-2026
### All platforms
**Added**
- `network-hold` keeps the entry on a network error with its decoder, `network-held` says it waits, and `demuxer-read-retry` reads on from the end of the cache, sample for sample. Patch `network_hold`.
- `mak_open_cause` and `mak_open_error` of END_FILE say why a file failed to open, and `mak_open_retry_after` the wait the server asked for. Patch `open_error`, V4.
- With `network-hold` on, HLS and DASH keep a segment, an init section or a live playlist lost to the network instead of skipping it, and read it again. Patch `segment_skips`, V3.
- `demuxer-read-cause` says why a read stopped, and `demuxer-retry-after` the wait the server asked for. Patch `network_hold`.
- `network-unresolved`, set in the `on_load` hook by a client that could not learn the URL to open, makes the failed open count as the network. Patch `network_hold`.
- A seek sent while a file opens is kept and made as its playback starts. Patch `seek_while_loading`.
- A body cut short ends with the HTTP error of its last resume, and `mak_retry_after` tells its Retry-After. Patch `http_read_errors`, V9.
- The resume of a read waits the Retry-After of the server, as the open does. Patch `http_read_errors`, V9.
- A body whose size the server hides goes on after a cut, where it ended, and a 416 at its end is the end. Patch `http_read_errors`, V9.

**Fixed**
- The read again after a read error holds back only the last packet, so the decoder gets no frame cut short. Patch `read_error`.
- A seek of the demuxer that failed on the network is a read error. A WAV whose first seek failed played from the wrong byte and ended there. Patch `read_error`.
- A seek in an MP4 past what was read, with the network away, waits instead of ending the file as broken. Patch `read_error`.
- A live stream cut by the network is held, not ended. Patch `network_hold`.
- A file prefetched before `network-hold` changed takes the new value. Patch `network_hold`.
- The packet held back at a read error is not lost when the read goes on, which cost an M4A one frame. Patch `read_error`.
- A 404 or data the demuxer cannot parse in the middle of a file ends it instead of holding it. Patch `network_hold`.
- A `demuxer-read-retry` sent while one is under way is refused, and the property reads yes until that one ends. Patch `network_hold`.
- The waveform and the loudness scan of a file go on through a network wait. Patch `network_hold`.
- A connection the system does not allow is the network, not the content. Patch `open_error`.
- A connection the system does not allow is `ENETUNREACH`, and a name that did not resolve is tried again when `reconnect_on_network_error` asks. Patch `open_errors`, V2.
- A hostile SMB server can no longer crash the app when a file opens.

**Changed**
- libsmb2 6.3.2, OpenSSL 4.1.1, HarfBuzz 15.2.0, fontconfig 2.18.4, xz 5.8.5 and expat 2.11.0, and libunibreak 8.0.1 on Linux.
- The libraries say `mpv v0.42.0+r30`.

### Tizen
**Changed**
- The sysroot of the Unified snapshot of 15-12-2026.

### Build
- `open_error_test` builds with a FFmpeg older than 7.1.
- The web harness of the network tests is credentialless, as the kit asks of an app.

## [0.4.5] - 15-12-2026
### All platforms
**Added**
- `amovie`, `afir`, `headphone`, `asplit` and `amix` in a `lavfi=graph` entry, which mpv still refuses as a direct filter.
- The `adpcm_ima_wav` decoder, the IMA ADPCM of field recorders and voice memos.
- An `af-command` to a `lavfi=graph` filter or to `lavfi-bridge` holds across a seek, a track switch and the next file, and one sent before the graph starts is taken. The flag `af-command-replays-graphs` says so. Patch `af_command_args`.
- The fixes FFmpeg made after 9.0.3 to `headphone`, `amovie` and `amix`. Patch `graph_filters`.

**Fixed**
- The audio filters go on across a gapless change, so a filter with state no longer clicks at the join of two tracks. Patch `gapless_chain`.

**Changed**
- The libraries say `mpv v0.42.0+r29`.

### Build
- `_audio_only.sh` sources four parts, and Tizen, webOS and OHOS share one wrapper toolchain setup. The binaries are the same.
- The ASan sweep runs whole graphs: 46 corners of `afir` and `headphone`, and the graphs of the kit's convolution and headphone effects.
- `analysis_start_test` skips its Ogg mode on a system FFmpeg 9.1, whose Vorbis timing is wrong.

## [0.4.4] - 14-12-2026
### All platforms
**Fixed**
- `crossfeed` with a block size reads only the samples of the last short block, where it read up to 32767 samples past its input. Patch `filter_bounds`.

**Changed**
- FFmpeg 9.0.3, which fixes `anlmdn` writing past its frame at the end of a stream. The hunks of `filter_bounds` and `http_read_errors` it now carries are gone.
- The libraries say `mpv v0.42.0+r28`.

### iOS
**Fixed**
- The `audiounit` and `avfoundation` outputs keep the mixing options the app put on the audio session. Patch `ios_audio_stubs`.

### Build
- Verify runs the Windows DLL under Wine: `playlist_prev_test`, and `timer_resolution_test`, which checks that the DLL leaves the system timer resolution alone by default.
- The ASan job sweeps every filter of the release over the corners of the kit's effects, and a line still running at the timeout fails, `apad` apart.
- Under memcheck the native tests leave out only their real-time checks, and the four modes skipped before run.

## [0.4.3] - 24-11-2026
### All platforms
**Added**
- FFmpeg's TLS option `ca_extra_file`: a PEM file trusted on top of the roots in use, where `ca_file` replaces them. mpv reaches it through `stream-lavf-o`. Patch `tls_extra_ca`, off on the web, whose TLS is the browser's.

**Fixed**
- `playlist-prev-playlist` and `playlist-next-playlist` with no current entry, after `stop keep-playlist`, fail. mpv 0.42.0 read the source playlist of the missing entry and the process ended. Patch `playlist_no_current`.

**Changed**
- The libraries say `mpv v0.42.0+r27`.

### OHOS
**Added**
- OpenHarmony and HarmonyOS: `libmpv_ohos-arm64-v8a.so` for the devices and `libmpv_ohos-x86_64.so` for the emulators, built with the public OpenHarmony SDK against its musl, with libc++ linked in. They need only `libc.so` and `libohaudio.so` of the system, and only the calls of API 12 (HarmonyOS 5.0): the build checks the OHAudio calls and the libc imports against API 12.
- `ao_ohaudio`, the audio output over OHAudio, reviewed from the driver of ErBWs: a generation and a wait for the callback in flight before a flush, the clock from the renderer's timestamp, a thread that resumes and watches the renderer, 3 s for the first callback after a start. A rate the renderer refuses, such as 37800 Hz, plays at the next one up.
- The CI plays them on the Oniro emulator, OpenHarmony 7.0, x86_64 with KVM and arm64-v8a under emulation, and checks the tone the emulated sound card records. It runs on each release branch whose OHOS driver or build changes.

### Build
- The TUI builds OHOS: its column, the targets `ohos-arm64-v8a`, `ohos-x86_64` and `ohos`, and the `ohos` image.
- The check of the kit runs its Android integration tests on the Wear OS emulator of API 34 too.
- `ao_close_test silence` waits up to 120 s under valgrind, whose teardown of the output takes seconds on the CI runners.

## [0.4.2] - 16-11-2026

### All platforms
**Changed**
- mpv 0.42.0, from 0.41.0, and FFmpeg 9.0.2, from 8.1.1. The libraries say `mpv v0.42.0+r26`. The client API is 2.6, with the same structs and the same 54 exports.
- mpv 0.42.0 verifies TLS certificates by default (`tls-verify`), and gives the playlist entries of local files as absolute, normalized paths.
- No `env://` protocol and no `env` property: a playlist or a property expansion can no longer read the environment of the app.
- Lua and libcurl are off by name in the mpv build, and the video, disc and window code new in 0.42.0 is stubbed by `strip_mpv_dead`.
- OpenSSL 4.1.0, from 3.5.6, and libplacebo 7.387.0 on every platform, from 6.338.2 or 7.349.0, the floor of mpv 0.42.0.
- zlib 1.4, xz 5.8.4, expat 2.10.0, libxml2 2.15.4, libpng 1.6.59, libiconv 1.19.1, and where libass is kept libass 0.17.5, freetype 2.15.0, fribidi 1.0.18, harfbuzz 15.1.0, fontconfig 2.18.3 and libunibreak 8.0.

**Fixed**
- A live PCM entry with an A-B loop plays on past B to its end. On mpv 0.42.0 it stopped at B.
- The HLS demuxer of FFmpeg 9.0 keeps its persistent connections and prefetch under mpv, which it turned off because mpv reads the playlist itself. A segment input without a connection to reuse opens a new one instead of aborting.
- A chunked HTTP body read to its last chunk ends with EOF on FFmpeg 9.0, not with a read error.
- A stream whose cache fills before its end gets its analysis again from the re-open, or from playback on a hinted length. When the demuxer let go of the cache feed before the analysis reached the cut, the waveform and the loudness ended failed.

### Android
**Changed**
- NDK r30, from r28c. minSdk stays 24.

### Tizen
**Fixed**
- A seek no longer plays audio from before it: a reset waits for a write that has not reached the device yet, which it used to flush ahead of.

### Web
**Changed**
- Emscripten 7.0.0, from 6.0.12. The module targets Chrome 92, Firefox 114 and Safari 15.2: Firefox 114 is the first with the module workers an ES6 module with pthreads starts.
- mpv's dummy subprocess in the browser: Emscripten declares `clone` without implementing it.

### Build
- The Linux image (Ubuntu 20.04) runs the build tools on CPython 3.14.10 from python-build-standalone, pinned by SHA-256: mpv 0.42.0 needs Python 3.9 at build time. meson 1.12.1, cmake 4.4.5 and ninja 1.13.2 there.
- llvm-mingw 20261104, Hangover 11.16, Go 1.27.4 for the TUI and `actions/setup-java` 6.3.0.
- fontconfig downloads from its GitLab packages, where its tarballs are since 2.17.
- The FFmpeg patches follow 9.0.2. `filter_bounds` leaves to upstream the checks of `af_aecho.c` and `af_pan.c`, and `read_error` takes libavformat 63.
- The native tests build libplacebo 7.387.0 from its pinned tag, `ao_close_test` sees the file `mp_fopen` opens, and the `sanitizers` job of `checks.yml` runs them under valgrind memcheck and with UBSan on every push.
- `verify_mpv_config` asserts lua, libcurl and dvda off.
- The AES of OpenSSL is the constant-time C one (`OPENSSL_AES_CONST_TIME`). GHASH, the hash of AES-GCM, stays the C one with tables. The assembly stays out: it is 1.3 MB of the Linux library.
- Every build script starts its log with `start_build_log`. The Tizen and webOS logs keep their last lines at exit, as the others do.
- The threads of the analysis are named `mak/scan`, `mak/scan-work` and `mak/scan-feed`.
- The native tests follow one time rule, stated in `mpv_test.h`: they wait on a condition with a ceiling that grows under valgrind, and keep fixed windows only for what must not happen. `pcm_tap_test idle`, `ao_close_test silence` and `af_command_args_test labels` run under memcheck again.

## [0.4.1] - 15-11-2026

### All platforms
**Fixed**
- The loudness scan no longer reports ready from part of a file: when a decode worker measured nothing it reports failed, and a file whose channel layout changes midway reports unavailable.
- A file that declares a sample rate above 1 MHz or a length above 5,000,000 s fails both scans at once, and one that declares more than 48 hours gets its waveform and no loudness. The bulk scan allocated by the declared length.
- NaN and infinite samples of a float file read as silence in the waveform, the loudness scan, the filter tap and the PCM tap. One such sample left NaN in the envelope and emptied the rest of the loudness.
- A waveform grown from playback drops the audio past its axis, which went into its last bin, and a rolling one shows nothing old in a gap after its window moved.
- The PCM tap never makes the thread of the audio output wait: it drops a chunk while a read copies its window.
- The loudness scan copies its channel layout into a zeroed one. It read a layout left as the stack had it, which could free a wild pointer when a scan started.
- The analysis of a file URL with percent escapes, set by a hook in `stream-open-filename`, reads the file it names. It failed while the file played.
- An SMB close on a server that stopped answering returns after 5 s when no network timeout is set.
- The filter tap finds a slot by a hash, with no read of a name being written, and clamps the distance to its ring before a cast.
- The libraries say `mpv v0.41.0+r25`.

**Changed**
- The Mozilla CA bundle is the one of 5-11-2026, 118 roots, from the one of 14-05-2026. In: SECOM TLS ECC Root CA 2024, SECOM TLS RSA Root CA 2024, Telia EC TLS Root CA v3, Telia RSA TLS Root CA v3.
- Out of the bundle: Atos TrustedRoot 2011, Entrust Root Certification Authority, SecureSign Root CA12, ePKI Root Certification Authority, emSign ECC Root CA C3, emSign ECC Root CA G3, emSign Root CA C1.
- The message of an SMB timeout reads `SMB2 request timed out`, for connect and close alike.

### Linux, Tizen, webOS
**Changed**
- The libraries are built with a stack canary and `_FORTIFY_SOURCE=2`, in mpv, FFmpeg and every dependency, and linked with full RELRO, `BIND_NOW` and a stack that is not executable. The TV libraries had none of it.
- The Tizen and webOS armv7l libraries name `ld-linux.so.3` among their needed libraries, for the guard of the canary.

### Web
**Fixed**
- The web build logs a URL without its user info and its query.

### Build
- `verify_binaries.sh` L16 asserts the hardening of every ELF library, Android included, and `DYNAMIC_BASE`, `HIGH_ENTROPY_VA` and `NX_COMPAT` on the Windows DLLs. L17 asserts that the DLLs import neither `timeBeginPeriod` nor `timeEndPeriod`.
- The Docker base images are pulled by digest, and meson, ninja and cmake are one version each, with the hashes of their wheels. The Apple jobs select Xcode by version.
- Each build record names its toolchain and the components it links, and the manifest lists both per target, as `toolchain` and `components`.
- Android builds only with the pinned NDK, its zip checked by SHA-256, and the web build checks four more tools of emsdk. `ALLOW_ANY_NDK=1` takes another NDK.
- libiconv is built and listed among the licenses only when libass is kept: the default Android and Windows libraries never linked it.
- A failed strip, a leaking export list or an Apple framework without its headers stops the build. Archives are unpacked in a staging directory, and the build log is complete when a script exits.
- `update_cacert.sh` checks the bundle against its published checksum and lists the roots that enter and leave. `--check` prints the list and writes nothing.
- Every patch marker has a version: a source tree patched by an older release stops the build with a message. An anchor that changes a file writes it whole.
- New native tests: loudness against the signals of EBU Tech 3341 and 3342, hostile inputs, the rolling window, an exit in the middle of a scan, and `playlist-prev-playlist` on the Windows DLL under Wine. `UBSAN=1` adds the overflow checks, a `tsan` kind finds data races, and `MEMCHECK=1` runs the tests under valgrind memcheck, for the reads of memory that was never set.
- `checks.yml` runs the lint, the TUI tests and the native tests on every push and pull request, and Build calls it. Android builds one job per ABI, and every job has a timeout.
- The check of the kit takes its Build run from the input or finds it, with no default, names its runners and Flutter by version, and its Summary job says whether the run counts for a release. A file that never started on a device makes it not green. `release_gate.sh` refuses a Build without a complete green check.
- The TUI builds with Go 1.26.

**Docs**
- The README and `doc/developing.md` cover Tizen and webOS, the differences between platforms, the hardening flags and the steps of a release with its check and its tags.

## [0.4.0] - 10-11-2026

### All platforms
**Added**
- `duration-estimated`: yes when FFmpeg estimated the duration from the bitrate, an MP3 without a Xing header or ADTS AAC, so a client holding the real length can prefer it.

**Fixed**
- The same file loaded again keeps its complete waveform and loudness scan instead of decoding it again: the same URL, duration, hint and track, and for a local file the same size and time.
- The ring of a filter tap follows the format of its stream and goes when the tap turns off, and a writer left from an older tap writes nothing.
- The libraries say `mpv v0.41.0+r24`.
- The TUI cuts a colored line at the width of the terminal: in Verify the row of a binary with failures lost its end and showed half a color code.

**Docs**
- The README shows six screens of the TUI in place of the recording. `tools/screenshots/render.sh` draws them from the TUI's own previews.

### Tizen
**Added**
- `build_libmpv_tizen.sh` makes `libmpv_tizen-armv7l.so` for the TVs, Tizen 6.0 on with softfp floats, and `libmpv_tizen-x86_64.so` for the TV emulator, with clang on a sysroot of pinned Tizen 6.0 packages (`scripts/tizen/tizen_sysroot.py`).
- `ao_tizen` (patch `ao_tizen`), an output on Tizen's `audio_out`: it follows the device's clock and asks mpv to reopen a device that refuses every write.
- The Build, the TUI and `verify_binaries.sh` know both libraries.

### webOS
**Added**
- `build_libmpv_webos.sh` makes `libmpv_webos-armv7l.so` for LG TVs with webOS 26 on, with LG's webOS NDK, playing through ALSA. The `webos` stage of the Dockerfile installs the NDK at its checksum and is never pushed, as its licence asks.
- `verify_binaries.sh` takes the TVs' sysroot out of the NDK's installer, without running it, and checks the library on the 32-bit userland. The Build and the TUI know it.

## [0.3.3] - 8-11-2026

### All platforms
**Fixed**
- A pause in an `on_unload` or `on_after_end_file` hook with `keep-open=no` plays the rest of the file before the output closes.
- A pull output paused in its last few milliseconds keeps them: its delay holds while paused, and the resume plays the rest. This was the paused delay of `ao_audiotrack` alone, and now covers PipeWire, WASAPI and AAudio too.
- The libraries say `mpv v0.41.0+r23`.

### Android
**Fixed**
- E-AC3 passthrough opens the output at the rate of its IEC61937 stream, 192 kHz, instead of the output's own.

**Added**
- The check of the kit runs its Android tests on an Android TV emulator of API 36 too, with the media keys of a remote sent two ways.

### Build
- `scripts/shared/_cross.sh` holds the dependency builds of Linux, Android, Windows and the Apple platforms, and takes the toolchain from the environment. `scripts/shared/_apple.sh` holds what macOS, iOS and tvOS share. The binaries are the same as before.
- `verify_binaries.sh` is a driver of `scripts/verify/`, one file per platform.
- `doc/developing.md`: how to change and test a patch and release the binaries.

## [0.3.2] - 5-11-2026

### Contributions
- [@erikjara](https://github.com/erikjara): added the tvOS build ([#3](https://github.com/ales-drnz/libmpv-scripts/pull/3)).

### All platforms
**Added**
- `keep-open-parked` (patch `keep_open_park`): keep-open parked the file at its end, with the output played out. A pause of the client before that is no park.

**Fixed**
- A pause in the gapless tail pauses at once, instead of draining the output first, and the tail plays on the resume.
- An analysis turned on once an `fd://` source has loaded reads that source, even when the client has reused the descriptor, and each player of the process keeps its own, with no limit (not on Windows).
- `verify/struct_layout.py` works with clang 23, and the Build checks the form of `LIBMPV_RELEASE` on every branch.
- The libraries say `mpv v0.41.0+r22`.

### tvOS
**Added**
- `build_libmpv_tvos.sh` makes `libmpv_tvos.xcframework.zip` with the iOS script and the tvOS SDKs, for Apple TV and its simulator. The Build, the TUI and `verify_binaries.sh` know it.

### Apple
**Added**
- `verify_binaries.sh` checks that the slices of an xcframework are of its platform, with a device slice on iOS and tvOS.

## [0.3.1] - 5-11-2026

### All platforms
**Breaking**
- `mpv_event_end_file` ends with `mak_duration` and `mak_position`, the duration and position of the entry when it ended (-1 when unknown). `mak-end-file-fields` says how many `mak_` fields it carries.

**Added**
- `manifest.json` has `structLayout`, the size and offsets of the client API structs per data model.

**Fixed**
- A pull output (PipeWire, CoreAudio, AudioUnit, WASAPI, AAudio, AudioTrack, OpenSL ES) plays to the end with keep-open, instead of parking up to 0.2 s early.
- A chunked body from a server with `Accept-Ranges` whose resume is refused ends on a read error (not on the web).
- A seek after a read error tries the read again with mpv's Matroska demuxer.
- `eof-cached` reads no for a cache range that ends on a read error.
- The duration hint wins over a duration estimated from the bitrate, and yields to an exact one.
- A hinted stream cut by a read error is not `ready` and publishes no loudness.
- `waveform-duration-hint` refuses a length past 5e6 s, and the file plays without one.
- A stream that seeks only with `force-seekable` takes the duration hint and is opened once.
- The AAC priming of a fragmented MP4 is skipped again outside DASH.
- Each stream of an `fd://` source reads at its own position (`fd_pread` toggle).
- The analysis of an `fd://` source reads that source even when the client reuses the descriptor on `FILE_LOADED`.
- An `af` change that drops the held EOF ends a stream that cannot seek.
- The libraries say `mpv v0.41.0+r21`.

### Web
**Breaking**
- The module has ABI 2: its layout table has `mak_duration` and `mak_position`.

**Added**
- The module takes a shared `wasmMemory` of the client, and starts at 32 MB instead of 128.

**Fixed**
- The module reads files through short answers, outages, credentials, refused resumes and expired redirects, and a failed preflight no longer refuses the origin.
- A `makWebAudio.init` that fails leaves no context and no device.

## [0.3.0] - 2-11-2026

### Breaking
- The libraries are LGPL, version 3 or later, instead of GPLv3: mpv and FFmpeg are built without their GPL parts, and Rubber Band is left out with the `rubberband` filters of FFmpeg and mpv.
- The GPL build with Rubber Band is an opt-in for a library built by hand: `LIBMPV_GPL=1`, or Settings ▸ License in the TUI. A work tree built before stops the build: clean `builds/work/`.
- The playlist prefetch runs a new hook, `on_prefetch`, before it opens the next entry, and `on_load` runs once per entry, when it starts (`patch_prefetch.py`).
- `mpv_event_end_file` ends with two new fields, `mak_read_error` and `mak_skipped_segments`, so the struct is 8 bytes longer.
- `patch_prefetch_hook.py` and `patch_prefetch_state.py` are one script, `patch_prefetch.py`, with one toggle, `prefetch`. A saved setting that turned an old toggle off is ignored.

### Added
- `licenses.zip`, published with the libraries: the license texts of each target, the statically linked toolchain runtimes included, and the sources the build downloaded (`write_licenses`). The manifest names the license and the hash of the zip.
- libmpv for the browser: `libmpv_web.zip`, a WebAssembly module that reads `http://`, `https://` and `blob:` URLs through `fetch` and plays through `ao=webaudio` (mpv_audio_kit [#26](https://github.com/ales-drnz/mpv_audio_kit/issues/26)).
- `prefetch-open-filename` and `prefetch-playlist-entry-id` name the next entry while `on_prefetch` runs.
- `END_FILE` and the new `demuxer-read-error` tell a file cut short by a read error from one that ended, and `demuxer-skipped-segments` counts the HLS and DASH segments lost (`read_error` toggle).
- `waveform-duration-hint` gives the length of an HTTP stream that cannot seek and tells none, so its waveform and loudness decode from mpv's cache (mpv_audio_kit [#29](https://github.com/ales-drnz/mpv_audio_kit/issues/29)).

### Fixed
- The prefetch hook runs while the current file plays: the output no longer runs dry, `time-pos` keeps moving, and `playlist-next` and `stop` no longer wait for it.
- A seek after a read error tries the read again, instead of serving the end of the file from the cache.
- FFmpeg ends a resume refused with an error reply, or a chunked body that stops early, with EIO instead of a complete file.
- An `af-command` value stays in its filter's arguments, so a seek, a loop, a track switch or the next file keep it.
- The http reconnect no longer retries for seconds on a body without `Content-Length` that ends with its connection.
- With gapless audio, a push output that ran dry in its last buffer plays the file to its last sample instead of parking up to 0.4 s early (`gapless_tail` toggle).
- A DASH keep-alive refused for another host logs at verbose level instead of a warning every few seconds.
- A patch script whose anchor moved leaves the tree as it was and reports every anchor that fails.
- The manifest lists the patches and the audio filters each build recorded, not those of the current settings.
- Windows: a refused `http://` or `smb2://` connection fails at once instead of after the network timeout (`patch_ffmpeg_winsock_poll.py`).

### Build
- The TUI builds the web module (`./build web`) and lists the `read_error` toggle. Verify checks the web module and the license of every library.
- The native tests cover the read error, hint, Windows poll and gapless tail cases, and the Android emulators run the media session tests of the kit.
- The Build pins its actions by commit, and Check mpv_audio_kit tells the kit's tests which release they check.
- Updated the stamp to `libmpv-r20`: `mpv-version` reads `mpv v0.41.0+r20`.

## [0.2.3] - 22-10-2026

### Fixed
- The waveform of an HTTP file decoded from the cache reads `decoding`, with the bins it reached as `coverage_bins` and `progress`, until `ready`, instead of `progressive` (mpv_audio_kit [#28](https://github.com/ales-drnz/mpv_audio_kit/issues/28), by [@erikjara](https://github.com/erikjara)). When the pass hands over to the re-open, `progress` starts again from 0.

## [0.2.2] - 19-10-2026

### Fixed
- While an `on_load` hook runs for the playlist prefetch, the playing file keeps its demuxer, so `dump-cache` no longer aborts and its tracks and metadata stay. `path` names the entry being loaded (`patch_prefetch_hook.py`).
- Two players in one process prefetch independently, and the prefetch skips an entry whose per-file options differ from the playing one, so its HTTP headers never reach the next host.
- `prefetch-state` turns `failed` as soon as the prefetch open fails, and going idle closes the prefetched file and resets the state.
- The waveform and the loudness scan no longer crash past 8 channels or on an MP3 that turns mono, and they describe the track that plays. An external track grows its waveform from playback.
- An `fd://` or `fdclose://` source, what an Android `content://` URI becomes, gets its waveform and loudness scan instead of `failed`.
- Stopping or leaving a file stops its analysis and download, whichever player of the process started it. Turning the loudness scan off stops a pass it ran alone, and a failed worker ends it as `failed`.
- The analysis follows the playback axis of a file whose timestamps do not start at zero, and an HTTP file whose duration is estimated past its end is analyzed from the cache instead of being downloaded again.
- Windows: the audio output closes on mpv's core thread when a core is destroyed, before the device watcher (`patch_hotplug_core_thread.py`).
- iOS: mpv no longer sets the `MoviePlayback` session mode at each output init, so the app keeps its own mode.
- `audio-spdif` passthrough works and https plays through an HTTP proxy: FFmpeg keeps its spdif muxer and the httpproxy protocol.
- FFmpeg audio filters such as chorus, pan and aiir refuse values that read or write out of their buffers, and live dynaudnorm and adrc commands no longer leak (`patch_ffmpeg_filter_bounds.py`).
- SMB honours FFmpeg's interrupt, so stop and quit no longer wait about 120 s for a silent server, and a close after a dropped connection no longer writes into freed memory.
- An `smb2://` URL reads the password from the authority only and keeps a `%` that starts no valid escape; a `%00` escape fails the open. With `network-timeout` 0 the SMB connect gets 30 s.
- The PCM tap starts over when the output changes channel count or rate, and stops copying audio when nobody reads it, keeping the frame of a pause.
- A live PCM entry with `loop-file` or an A-B loop on plays once to its end instead of spinning on a failing seek (`patch_pcm_stream.py`).
- A shorter `chapter-list` after a chapter seek no longer crashes in `chapter-metadata` (`patch_chapter_list_reset.py`).
- Android: the audiotrack output waits when there is nothing to play instead of spinning on a whole core, and feeds silence with `audio-stream-silence` (`patch_audiotrack.py`).
- Android: after audioserver dies, audiotrack reopens the output instead of a track that never starts. A pause keeps the audio and the position the track held instead of skipping 0.1 to 0.3 s.

### Changed
- The embedded CA bundle and the system store load only when TLS verification is on.

### Build
- Verify fails when the x86_64 DLL crashes or stalls under native Wine, and checks every library for the spdif muxer and the httpproxy, https and tls protocols.
- The macOS and iOS builds run on the `macos-26` image and log the Xcode, SDK and tool versions.
- The iOS audio session patch, the libsmb2 FFmpeg patch and `patch_prefetch_state.py` stop the build when an anchor is missing instead of shipping without the change.
- The patches have native tests: `verify/tests/native/run.sh` runs the C tests of the fixes on an AddressSanitizer libmpv, and `network_test.sh` checks SMB and TLS against local servers. The release waits for them.
- The TUI shows the per-slice, feature and code-signing checks of Verify, and its version follows this CHANGELOG. It lists the Android `audiotrack` patch, on by default.

### Docs
- The comments of the bulk analysis, the taps and the Android JNI bridge match the code.

## [0.2.1] - 15-10-2026

### Fixed
- A `playlist-remove` or `playlist-clear` sent from an `on_load` hook during the playlist prefetch no longer reads the freed entry: the prefetch keeps it until the hook returns and skips it when it was removed (`patch_prefetch_hook.py`).
- Two players tapping the same filter label no longer write one ring from two threads, which could write past its buffer. The tap writers share a lock that a single player never waits on.
- The tap and the progressive waveform keep every sample of a frame larger than 8192 floats, such as a FLAC block of 4608 stereo samples, so the tap PTS no longer drifts.
- Turning `waveform-enabled` off during a loudness scan no longer leaves `loudness-scan-data` on `scanning`: the scan restarts on its own.
- After a stop or a skip the cache-fed analysis stops decoding the old file and ends as `failed`, instead of leaving the waveform on `progressive` and the loudness on `scanning`.
- The SMB timeout is read in microseconds, as mpv passes it, so `network-timeout` applies to SMB too.

### Build
- Every mpv patch checks all its anchors before writing a file, and runs a second time without effect.
- Every build extracts a fresh FFmpeg tree. A second Windows build no longer fails on `--enable-libsmb2`.
- `filter_label_tap` builds without `bulk_analysis`, and the build warns when `bulk_analysis` runs without it.
- libiconv falls back to two GNU mirrors, checked against the same pin.
- The NDK, llvm-mingw and Hangover downloads are checked against their published hashes.
- CI uses the Node 24 actions, caches the Docker images and runs with a read-only token.
- `write_manifest.sh` also writes `SHA256SUMS`.

## [0.2.0] - 14-10-2026

### Breaking
- On Linux and Android the library's SONAME is `libmpv_audio_kit.so`, so it no longer clashes with another plugin's libmpv. The release asset names are unchanged.
- The per-filter tap is keyed on chain labels instead of filter types: `analyzer-taps` and `audio-tap-frames` take and return labels, and two instances of one filter get separate rings.
- The Checksums, libs and Clean actions are gone, since mpv_audio_kit 0.5.0 takes libmpv through its build hook. The new Manifest action writes `manifest.json`.

### Added
- Live PCM input: the mak-pcm protocol plays raw PCM that the app feeds through the exported `mak_pcm_*` functions, with no temp file or callback on an mpv thread (mpv_audio_kit [#27](https://github.com/ales-drnz/mpv_audio_kit/issues/27)). The analysis, the playlist prefetch and `force-seekable` never open it twice or skip its data.
- The raw audio demuxer passes live PCM on as it arrives instead of in 125 ms packets, and decodes a short packet at its real length.

### Fixed
- Removing or rebuilding a filter that holds the end of the file, such as `rubberband` in the last few hundred milliseconds, no longer stops playback there for good: mpv re-seeks to decode the end again (`patch_chain_eof.py`).
- The same holds right after a seek: a filter with a long look-ahead, such as `dynaudnorm`, can take a short file whole with its end before playback restarts, and replacing it then stalled playback for good after a fraction of a second (`patch_chain_eof.py`).
- A new audio filter whose first input is the end of the stream, as during the refresh seek of `patch_chain_eof.py`, passes it on and waits for data instead of building on a dummy float format. A filter that takes no float, such as `hdcd`, was disabled for good (`patch_lavfi_eof_passthrough.py`).
- PipeWire and PulseAudio stay loaded until the process exits: the stubs unloaded them from an exit handler, under the audio thread of an app that exits without destroying the player.
- The loudness scan of a Matroska file no longer reads -70 LUFS: it placed frames by their timestamps, rounded to 1 ms, so no block was complete. It now counts samples, and the waveform of an MP3 no longer ends one encoder delay short.
- The analysis of a local file gives the result of one decode of it: the parallel workers seeked with no pre-roll, so loudness and peaks drifted at each boundary. Each worker now decodes half a second before its region, and formats whose seek is not sample exact use one worker.
- The loudness scan of an MP2 file no longer crashes the process or reads garbage peaks: it converted the decoded samples as the probe's sample format, float, while the decoder outputs 16 bit.
- Enabling the waveform or the loudness scan while a file opens no longer opens it a second time: the scan starts once the file is loaded. An HTTP file was requested twice, and a Jellyfin HLS transcode could fail to open (mpv_audio_kit [#22](https://github.com/ales-drnz/mpv_audio_kit/issues/22)).

### Changed
- The waveform and loudness scan of an HTTP file that plays from its start decode it from mpv's demuxer cache instead of opening it again, so the file is downloaded once (mpv_audio_kit [#22](https://github.com/ales-drnz/mpv_audio_kit/issues/22)). When one clean pass from the start is not possible, such as after a seek past the cache, the analysis opens the file again as before, with the same result.
- Linux builds on Ubuntu 20.04, so the library needs glibc 2.31 instead of 2.38, plus ALSA (`libasound.so.2`). It loads PipeWire and PulseAudio only when they are installed, and skips a PipeWire older than 0.3.57 in favour of PulseAudio, then ALSA.
- Linux builds natively, one architecture per host: the menu greys out the other one, and `./build all` skips what the host cannot build.
- Linux keeps plain RELA relocations: RELR would need glibc 2.36.
- mpv's version string carries the release (`mpv v0.41.0+r16`), and a build writes `manifest.json` with the versions, the compiled filters and the hash of every library.

### Build
- Every source tarball, Windows included, is pinned by SHA-256, and every git source (libplacebo, libsmb2, PipeWire) by the commit of its tag. CI stops on an unpinned source and uploads the line to add.
- A missing git tag stops the build instead of falling back to the default branch.
- CI runs `scripts/verify_binaries.sh` on the nine libraries once they are built, and the verify image can load the foreign Linux arch.
- Verify also checks the SONAME, the absence of `DT_RELR`, the 16 KB alignment of the 64 bit Android libraries, the glibc 2.31 floor and every audio filter, and counts a failing tool as a failure.
- CI loads the Linux x86_64 library in a Debian 11 container without PipeWire and PulseAudio, lists the audio devices and plays a tone, falling through to ALSA and then the null output. The container falls back to archive.debian.org as Debian 11 moves there.
- The Android build stops on `DT_RELR` or on 64 bit libraries not aligned for 16 KB pages.
- The PipeWire and PulseAudio stubs come from Implib.so, vendored in `tools/implib`. They build without asserts, so no build path ends up in the library, and rebuild when `PIPEWIRE_VERSION` changes.

## [0.1.7] - 10-10-2026

### Fixed
- Windows: `playlist-prev-playlist` across two playlist files no longer aborts on the ta canary assertion. It appended a separator to a string that the previous append had moved (`patch_playlist_prev_dos_path.py`).
- Windows: destroying a libmpv core that had read `audio-device-list` no longer crashes the process or corrupts its heap. The device watcher (WASAPI, which is COM) was torn down on the thread destroying the core instead of the core thread that created it (`patch_hotplug_core_thread.py`).
- OpenSSL no longer cleans up from an exit handler, which ran before the analysis drain and freed TLS state under a running scan.
- When an analysis worker fails to start, the ones already running are stopped before the join instead of decoding their whole region.

## [0.1.6] - 24-09-2026

### Fixed
- The bulk analysis re-opens a network source with mpv's own network options (`tls-verify`, `tls-ca-file`, `http-header-fields`, user agent, cookies, proxy), so the waveform and loudness scan no longer skip certificate verification or drop auth headers (mpv_audio_kit [#19](https://github.com/ales-drnz/mpv_audio_kit/issues/19)).
- The bulk waveform downmixes to mono with the same channel average as the progressive path, so peaks stay within `[-1, 1]` instead of reaching about 1.41 on correlated stereo.
- A cancelled analysis worker is joined only once, which could crash the process.
- The detached analysis threads are cancelled and drained before the last core is destroyed or the process exits, so they no longer decode while libav and TLS state are freed under them.

### Added
- `waveform-data` carries a per-bin `rms` array next to `min` and `max`, on the bulk, progressive and rolling paths (mpv_audio_kit [#20](https://github.com/ales-drnz/mpv_audio_kit/issues/20)).
- A GitHub Actions workflow builds every platform, Apple included, on each push to a release branch.

## [0.1.5] - 22-08-2026

### Fixed
- The Android binaries no longer pack their relative relocations as `DT_RELR`, which the Android linker ignores below API 30, leaving every relative pointer unrelocated and crashing libmpv on load (mpv_audio_kit [#16](https://github.com/ales-drnz/mpv_audio_kit/issues/16)). They now use APS2 packing, supported since API 23, which costs about 150 KB on each 64 bit binary.

### Changed
- `mpv_elf_size_ldflags` now takes the packing format as an argument, `android` or `relr`. Linux keeps `relr` and its flags are unchanged; `DT_RELR` stays safe there because glibc emits a `GLIBC_ABI_DT_RELR` version dependency, so an old loader refuses the library instead of crashing.

## [0.1.4] - 18-06-2026

### Changed
- The `timer_resolution` patch now forces mpv's high-resolution-timer policy to `never` (was `perwait`): the Windows libmpv no longer changes the system-wide 1 ms timer resolution at all.

## [0.1.3] - 16-06-2026

### Added
- Offline loudness analysis: a new toggleable `loudness_scan` patch measures whole-file EBU R128 (integrated LUFS, range, sample and true peak) on load (rides `bulk_analysis`, disabled with it).
- Embedded CA root store: a new toggleable `embed_cacert` patch compiles the Mozilla CA bundle into OpenSSL, so HTTPS verification needs no on-device cert file (sandboxed macOS, iOS, Android); `tls-ca-file` still overrides it.
- A Tools action in the build menu to refresh the bundled Mozilla CA list (`update_cacert.sh`).

### Fixed
- Windows UI micro-stutter: a new toggleable `timer_resolution` patch stops mpv pinning the system-wide 1 ms timer at init (it disrupted the compositor's frame pacing). No-op off Windows.

### Changed
- The `bulk_analysis`, `pcm_tap` and `filter_label_tap` patches now ship their C as real `.c` and `.h` files (Python appliers are anchor-only); binaries are byte-identical.

### Build
- Further binary size reduction on every platform: mpv orchestration code and the compression and infrastructure deps (`zlib`, `bzip2`, `xz`, `libxml2`) build at `-Os` and `-Oz` while codec and DSP code stays at `-O2`.

## [0.1.2] - 9-06-2026

### Fixed
- iOS and macOS `libmpv.framework` was signed with the wrong identifier which blocked physical-iPhone installs; the build scripts now sign with `--identifier`.

### Added
- `verify_binaries.sh` Layer 15: asserts each xcframework slice's code-signing identifier matches its `CFBundleIdentifier`.

## [0.1.1] - 9-06-2026

### Changed
- Audio-filter whitelist corrected (86 → 87): removed `headphone`, added `aintegral` and `asetrate`.
- The four size-reduction patches are now toggleable from Settings ▸ Patches, all default-on.

### Build
- Audio-only `libmpv` binaries are **~50–65% smaller** at full feature parity; the `mpv_*` API is unchanged.
- `verify_binaries.sh` gained a macOS `dlopen` test, an adaptive feature-presence layer, and per-slice validation.

## [0.1.0] - 05-06-2026

### Added
- Initial release of the build kit that compiles an audio-only `libmpv` for macOS, iOS, Linux, Windows and Android.
- A terminal menu (`./build`) to pick what to build and watch live progress.
- Verify, to audit every produced binary.
- Checksums, to install the binaries into the `mpv_audio_kit` package.
- A `local` and `remote` switch to choose whether `mpv_audio_kit` uses the local libs or downloads them from GitHub Releases.
- Settings to pick which audio decoders and filters are included, and a Dependencies list of the bundled libraries.
- A multi-stage Docker setup with one image per platform, and a Docker tab to build, size and delete them, so you only keep the toolchains you actually use.
