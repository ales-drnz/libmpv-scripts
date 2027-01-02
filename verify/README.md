# verify

Checks of the built libraries and tests of the patches.

## `./build verify`

It checks every library in `builds/release/`:

- architecture, exported API, the patched mpv properties, the decoders and filters, the spdif muxer, the httpproxy, https and tls protocols;
- that no video code slipped in, and the libraries each one depends on;
- the license: neither `gpl` nor `rubberband` among mpv's features nor Rubber Band's code, and the license texts next to the library, in `licenses.zip` and in `manifest.json` (the opposite with `LIBMPV_GPL=1`);
- on Linux, Android, Tizen and webOS: the SONAME and no `DT_RELR`. On Android the 16 KB alignment of the 64-bit libraries. The glibc floor: 2.31 on Linux, 2.30 on Tizen, 2.39 on webOS;
- the hardening: on every ELF library a non-executable stack, RELRO, `BIND_NOW`, a stack canary and no `TEXTREL`; on the Windows DLLs `DYNAMIC_BASE`, `HIGH_ENTROPY_VA` and `NX_COMPAT`;
- where the host can load it, it opens the library and calls into it. The Tizen and webOS libraries load under qemu-user on the TVs' sysroot: the pinned Tizen 6.0 packages, and the sysroot taken out of LG's webOS NDK installer. Both are downloaded at the first run. LG's licence keeps the NDK and its sysroot on your machine;
- for `libmpv_web.zip`: the files, the record, a shared memory wasm under 12 MB, the exports, the patched properties, the FFmpeg patches, decoders and filters, mpv's version.

The report has one row per library. Enter shows the full log.

## Beside the release before

`compare/compare_release.py` loads two libraries on the machine they are for and compares what they can do: the lists of properties, commands, protocols, demuxers and decoders, every option with its default and range, the samples of every fixture of mpv_audio_kit and of every filter, and HTTPS. Something that is gone or different fails, unless `compare/expected_changes.txt` gives its reason. A filter that plays nothing fails too, even when it did so before.

The lists and the options of the Linux library are also in the repository, in `compare/inventory/linux.txt`, and the library must have exactly those: a meant change is written with `compare_release.py inventory` and shows in its commit. `compare/broken_libraries.sh` breaks copies of the library on purpose and checks that both comparisons fail.

`check-mpv-audio-kit.yml` runs it on Linux, Windows and macOS, on Intel and on ARM, and on Android 10, 13 and 16 arm64 and Android 11 armv7. To run it here:

```bash
bash verify/compare/fetch.sh <Build run id> libmpv_linux-x86_64.so
python3 verify/compare/compare_release.py jobs <kit>/test/fixtures cmp/new/manifest.json cmp/jobs
for side in old new; do
  python3 verify/compare/compare_release.py dump "$(cat cmp/$side/library)" cmp/jobs cmp/$side.tsv
done
python3 verify/compare/compare_release.py compare cmp/old.tsv cmp/new.tsv verify/compare/expected_changes.txt
```

## The web module

```bash
verify/web/run_checks.sh <module dir> <spike dir> <fixtures dir> <work dir>
```

Node and each browser of `BROWSERS` (Chrome, Firefox) decode, filter, play through the `webaudio` output and read over http. See [`web/README.md`](web/README.md).

## Patch tests

```bash
bash verify/tests/native/run.sh <work dir>
```

It builds a debug libmpv with AddressSanitizer against the system FFmpeg, runs the C tests of the patched mpv, then the tests of the patch scripts. It needs meson, ninja, the `ffmpeg` command, the FFmpeg development files, those of libplacebo (mpv includes its headers) and those of SDL2 (`ao=sdl` on its dummy driver is the pull output of the tests), and takes a few minutes.

- `UBSAN=1` also builds libmpv and the tests with two checks of UndefinedBehaviorSanitizer: a signed integer overflow, and a float out of the range of the integer it is cast to. A work dir keeps the setting it was built with. CI runs without it.
- `MEMCHECK=1` builds libmpv and the tests with no sanitizer and runs each mode under valgrind memcheck, which reports a read of memory that was never written, something AddressSanitizer does not see. `memcheck.supp` holds the reports of the system libraries that are left out. It needs valgrind and `libc6-dbg`, and a work dir of its own. The sanitizers job of `checks.yml` runs it, and `UBSAN=1`, on every push.
- A test of the `tsan` kind is built with ThreadSanitizer instead of AddressSanitizer and fails on a data race (`tap_tsan_test.c`). libmpv itself is not built with it.
- `audiotrack_test` needs `jni.h` of the NDK in `ANDROID_NDK_HOME`.

- `FFMPEG_PREFIX=<dir>` links libmpv with the patched FFmpeg that `network_test.sh` built (`<its work dir>/ffprefix`), and runs the tests that the system FFmpeg cannot run. It needs a work dir of its own. `checks.yml` runs it after the network tests.

The kinds of test and how to add one are in [`doc/developing.md`](../doc/developing.md).

## The audio session of iOS and tvOS

```bash
bash verify/tests/ios_session_test.sh <work dir> ios tvos
```

It runs the two outputs of iOS and tvOS in a simulator, and checks when each of them activates and deactivates the audio session of the app. It downloads the pinned sources and compiles the two outputs alone, in under a minute. It needs a Mac with Xcode and a simulator of each system; `checks.yml` runs it on every push. A call that interrupts the sound and a route with more than two channels stay for a device.

## The outputs

```bash
python3 verify/linux_outputs_test.py builds/release/libmpv_linux-x86_64.so
bash verify/tests/native/win/run_wine.sh builds/release/libmpv_windows-x86_64.dll <work dir>
```

The first one starts PipeWire and PulseAudio servers of its own, plays through them and through ALSA, and listens to what comes out: with another default sink, a sink that goes away, a server that stops, and in exclusive mode with the sink free and in use. The second one runs the Windows library under Wine, WASAPI included. Build runs both. mpv_audio_kit tries the outputs of Android on its emulators, and CoreAudio on a Mac.

```bash
python3 verify/streams_test.py gaps builds/release/libmpv_linux-x86_64.so
python3 verify/streams_test.py jellyfin builds/release/libmpv_linux-x86_64.so <published libmpv.so>
```

`gaps` listens for holes in what plays while the analysis reads the same download. `jellyfin` starts a Jellyfin in Docker, reads what it converts, and compares the samples with those of the same bytes in a file. The `[streams]` tag of `check-mpv-audio-kit.yml` runs both.

## Network tests

```bash
bash verify/tests/network_test.sh <work dir>
```

It builds libsmb2 and a minimal FFmpeg with AddressSanitizer and the network patches, then checks them against a local impacket SMB server, `openssl s_server` and a local HTTP server. It covers:

- the URL parsing;
- a stop while the server stalls, and the connect deadline;
- the embedded CA roots;
- an HTTP body cut short;
- the HLS and DASH segments lost to errors;
- the HLS and DASH segments, playlists and manifests a server refuses, with and without `mak_network_hold`: how many requests, how long, what is played, and that a cancel and a seek do not wait;
- the AAC priming of a fragmented MP4, skipped once and never cut at DASH segments.

It needs cmake, ninja, the OpenSSL and libxml2 development files, the `ffmpeg` command, and impacket for the python in `SMB_PYTHON`. It takes about two minutes.

## Tests of the checks and of the tools

Each runs alone, with no library built, and the TUI job of `checks.yml` runs them all:

| Test | What it checks |
| :--- | :--- |
| `verify/tests/hardening_test.sh` | the hardening checks, on recorded `readelf` and `llvm-readobj` output of good and bad libraries, and on small libraries linked here when the host has `cc` and `readelf` |
| `verify/tests/l13_windows_test.sh` | how the exit code of the Windows load helper becomes pass, fail, warn or skip |
| `verify/tests/xcf_slices_test.sh` | the slices of an xcframework |
| `verify/tests/components_test.sh` | the markers of the spdif muxer and of the protocols |
| `verify/tests/manifest_test.sh` | `write_manifest.sh` against the build records |
| `verify/tests/release_branch_test.sh` | `LIBMPV_RELEASE` against the name of a release branch |
| `verify/tests/release_gate_test.sh` | what a release needs green before it is published |
| `verify/tests/lanes_test.sh` | how `run.sh` runs its modes several at a time (`native/lanes.sh`), on made-up tests |
| `verify/tests/images_test.sh` | that `images.yml` makes every image whose cache `build.yml` reads, and that the paths of `.github/not-tested.txt` are there |
| `verify/tests/case_table_test.sh` | the table of the kit's cases by platform, and what it refuses |
| `verify/tests/compare_release_test.sh` | what `compare/compare_release.py` calls a loss, on made-up dumps |
| `verify/tests/struct_layout_test.sh` | `verify/struct_layout.py`. It needs clang |
| `verify/tests/patches/anchor_engine_test.py` | the anchor engine of the patch scripts, the rule of the versioned markers included |
| `verify/tests/tizen_sysroot_test.py` | `scripts/tizen/tizen_sysroot.py`, without the network |
| `verify/tests/webos_ndk_test.sh` | `scripts/webos/webos_ndk.sh`: the same NDK version and SHA-256 as the Dockerfile, and an installer that is unpacked and never run |

`verify/tests/webos_l12_test.sh` runs in the `mpv-build-verify` image, after Verify in the Build workflow: a webOS library binds the 32-bit glibc of the NDK's sysroot only.

## Identity after a refactor

```bash
bash verify/tests/patches/patch_identity_test.sh <reference root> <pristine mpv> <pristine ffmpeg> <pristine rubberband> <work dir>
```

Run it by hand. It checks that this tree's `patches/` and those of a reference revision (`git archive <rev> patches | tar -x`) make the same source trees, so a refactor of the patch scripts needs no rebuild. Pass `-` for the rubberband tree to leave out its case.
