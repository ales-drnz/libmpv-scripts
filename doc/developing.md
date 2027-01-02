# Developing

<p><a href="building.md"><picture><source media="(max-width: 640px)" srcset="../imgs/figures/link_building_phone.svg" width="50%"><img src="../imgs/figures/link_building.svg" width="25%" alt="Building"></picture></a><a href="libraries.md"><picture><source media="(max-width: 640px)" srcset="../imgs/figures/link_libraries_phone.svg" width="50%"><img src="../imgs/figures/link_libraries.svg" width="25%" alt="Libraries"></picture></a><a href="developing.md"><picture><source media="(max-width: 640px)" srcset="../imgs/figures/link_developing_on_phone.svg" width="50%"><img src="../imgs/figures/link_developing_on.svg" width="25%" alt="Developing"></picture></a><a href="../CHANGELOG.md"><picture><source media="(max-width: 640px)" srcset="../imgs/figures/link_changelog_phone.svg" width="50%"><img src="../imgs/figures/link_changelog.svg" width="25%" alt="Changelog"></picture></a></p>

How to change a patch of mpv or FFmpeg, test it, and release the
binaries. [Building](building.md) covers the menu and the platforms;
[`verify/README.md`](../verify/README.md) lists each check with its
requirements.

## The patches

`patches/` holds one Python script per patch, by project (`mpv/`,
`ffmpeg/`, `openssl/`, `rubberband/`) and for mpv by platform (`shared/`, `android/`,
`apple/`, `ios/`, `linux/`, `tizen/`, `web/`, `windows/`). The build scripts run
them on the pristine sources: `apply_mpv_patches_common` in
`scripts/shared/_patches.sh` for the patches of every platform, then each
platform script for its own.

A script edits by anchors, with the engine of `patches/_lib/anchor.py`: an
anchor is a piece of upstream text that must be found exactly, and the edit
replaces it. A missing or repeated anchor stops the build and leaves the
tree as it was, so an upstream change cannot slip a patch into the wrong
place.

```python
def apply(p):
    p.edits('player/playloop.c', [(old, new), ...])

anchor.main(apply, 'patch_example', marker='MAK_EXAMPLE_PATCH_V1')
```

The marker goes into the patched text: a file that has it is left alone,
so a second run changes nothing. Every marker ends with its version (`_V1`,
`_V2`), and a change to what a patch writes raises it. The engine holds the
rule: a file that carries another version of the marker, or the same marker
with no version, was patched by another revision of the script, and the
script stops there instead of leaving old hooks under new sources. Such a
tree is extracted again from the pristine sources.

Each script states its problem and its fix in its docstring; a new one does
the same. Every script takes `--check` (all the checks, nothing written) and
`--list-anchors`.

### The network patches

Seven patches tell a client what happened to a file on the network, and
the player of mpv_audio_kit builds its recovery on them:

- `patch_read_error.py`: the reading stopped on an error
  (`demuxer-read-error`, `mak_read_error` of END_FILE), also a seek of
  the demuxer that failed on the network;
- `patch_open_error.py`: why a file failed to open, in `mak_open_cause`
  and `mak_open_error` of END_FILE (network, content, blocked, server), and
  the Retry-After of the refusal in `mak_open_retry_after`;
- `patch_network_hold.py`: with `network-hold`, a read error is no end of
  the file: the reading waits where it stopped, the decoder keeps its
  state, and the player waits for the cache once it played out
  (`network-held`). `demuxer-read-retry` reads on from the end of the
  cache with no seek, so the playback goes on sample for sample. Only the
  network, a block (401, 403), the server (5xx) and a source that is gone
  are held: data the demuxer cannot parse ends the file, and so does any
  error of a demuxer whose stream read well. A source is gone when the server
  no longer has what it was serving: the resume of a file gets a 400, 404 or
  410, or a segment, or the list a server is still adding to, is refused again
  and again. `demuxer-read-skip` reads on after such a segment, and is refused
  in any other state. A retry or a skip asks for no segment that was skipped
  before; a seek of the player does. When a refused segment fails the open,
  the file is opened once more after `on_load_fail`, and that open starts at
  the first segment that is there, up to fifty further on. One retry runs at a time: `demuxer-read-retry` reads yes and refuses
  another until it ends. `demuxer-read-cause` and `demuxer-retry-after` tell
  the client why it waits and how long the server asked it to. A failed open
  leaves the core idle on the playlist instead of moving on. A client that gives the URL of a file in its
  `on_load` hook sets `network-unresolved` there when it could not learn
  it: the failed open then counts as the network. Each file starts
  with it off.
  It is a property, set after the core is initialized: as an option before
  that, it is refused with no message;
- `patch_ffmpeg_http_read_errors.py`: a body cut short ends with the HTTP
  error of its last resume, and `mak_retry_after` tells its Retry-After;
- `patch_ffmpeg_segment_skips.py`: an HLS or DASH segment lost to the
  network ends the reading with the error instead of being skipped, when
  the option `mak_network_hold` of the demuxer is on: `network-hold` sets
  it. A segment the server refuses is asked for four times in 2.5 s, or
  until mpv has less than half a second left to play, which it tells through
  `control_message_cb`. Then the reading ends before it
  (`AVERROR_MAK_SOURCE_GONE`). A playlist or a
  manifest that is loaded again, and the init section of a live list, follow
  the same steps, and end with the 404 of a file, since there is nothing to
  skip. The rule is one for
  both demuxers, in `segment_skips/mak_segments.h`. Off, the segment is
  skipped and counted, as upstream skips it;
- `patch_ffmpeg_open_errors.py`: a refused certificate, a name that does
  not resolve and a connection the system does not allow get codes of their
  own, which `mak_open_cause` reads;
- `patch_seek_while_loading.py`: a seek sent while a file opens is made as
  its playback starts, which the kit uses to go on from a point.

`network_hold_test`, `source_gone_test`, `open_error_test` and
`read_error_test` cover them, against a local server that cuts, refuses or
goes down, and `analysis_gone_test` has what the analysis does there. Most of
`source_gone_test` and all of `analysis_gone_test` need the FFmpeg of the
build: `run.sh` runs them with `FFMPEG_PREFIX`, and `segment_gone_test` of `network_test.sh`
covers the demuxers alone: what they ask for, and that every packet is at the
time the list gives it, whatever segments are missing. A change to what one of them reports changes what the kit reads: raise the marker. A new
field of END_FILE changes its layout, which `verify/struct_layout.py`
measures for the release and the kit checks its FFI structs against.

## Testing a patch

A fix starts with a test that fails without it.

**Native tests**: `verify/tests/native/`, C programs run against a debug
libmpv with AddressSanitizer:

```bash
bash verify/tests/native/run.sh <work dir>                        # all
bash verify/tests/native/run.sh --reuse <work dir> keep_open_park_test:unload
DISABLED_PATCHES=keep_open_park bash verify/tests/native/run.sh --reuse <work dir> keep_open_park_test
UBSAN=1 bash verify/tests/native/run.sh <work dir>                # with the overflow checks
MEMCHECK=1 bash verify/tests/native/run.sh <memcheck work dir>    # under valgrind memcheck
```

The first run downloads mpv and FFmpeg and builds libmpv, a few minutes;
`--reuse` keeps them. It keeps the patched libmpv too, while the patches
and `DISABLED_PATCHES` are the ones it was made from, and builds it again
when they are not. `DISABLED_PATCHES` builds without a patch, to see its
test fail. `SHARD=2/4` runs one part in four, as the memcheck jobs do.
`LANES=3` runs three modes at a time: most of them wait for playback. The
tests that time something run after the others, one at a time, by the rule
at the top of `native/lanes.sh`. What is printed keeps the order of the
list, and each mode has its log in `<work dir>/runs`.
`UBSAN=1` also builds libmpv and the tests with two checks of
UndefinedBehaviorSanitizer, a signed integer overflow and a float out of
the range of the integer it is cast to: either stops the test. A work dir
keeps the setting it was built with, so `--reuse` on one built the other
way is refused.

`MEMCHECK=1` builds libmpv and the tests with no sanitizer and runs each
mode under valgrind memcheck. It reports a read of memory that was never
written, which AddressSanitizer does not see, and the mode fails with exit
99. `memcheck.supp` lists the reports of the system libraries that are left
out; a report in the patches is a defect, not a suppression. It needs
valgrind and `libc6-dbg`, and a work dir of its own. The few modes that
valgrind runs too slowly for what they time are skipped with the reason
(`MEMCHECK_SLOW` in `run.sh`), and so are the `tsan` test and the tests of
the patch scripts. The sanitizers job of `checks.yml` runs it, and
`UBSAN=1`, on every push.

The `CASES` table at the top of `run.sh` lists each test, its kind and its
modes:

- `lib`: linked with the patched libmpv, one process per mode;
- `unit`: includes one patched source file of mpv, with stubs around it,
  for a function no API reaches (`pull_pause_tail_test.c` and `buffer.c`);
- `audiotrack`: includes `ao_audiotrack.c` with its patch and a simulated
  JNI. It needs `jni.h` of the NDK in `ANDROID_NDK_HOME`;
- `tizen`: includes the `ao_tizen.c` its patch adds, on the headers of
  `tizen_sim/` in place of Tizen's;
- `tsan`: a unit test built with ThreadSanitizer instead of
  AddressSanitizer, for the data races (`tap_tsan_test.c`). libmpv itself
  is not built with it.

A new test is a `.c` file in that folder and a row of `CASES`. It prints
`RESULT PASS` and exits 0; anything AddressSanitizer or LeakSanitizer finds
fails it, and so does a data race in a `tsan` test.

The tests need the packages listed at the top of `run.sh`. On a host that
lacks them, an Ubuntu 24.04 container with them works. Give it
`--security-opt seccomp=unconfined`, and run the tests under
`setarch x86_64 -R`: AddressSanitizer fails under address randomization.

**Tests of the patch scripts**: `verify/tests/patches/`, run at the end of
`run.sh`. They apply the scripts to pristine sources and break each anchor
in turn (`anchor_corrupt_test.sh`). A script whose patched text changes
updates its test there (for `patch_audiotrack.py`, the `FIXES` list of
`audiotrack_patch_test.sh`).

**Network tests**: `verify/tests/network_test.sh`, for the FFmpeg patches
of HTTP, SMB, HLS and DASH. It leaves that FFmpeg in `<work dir>/ffprefix`,
and with `FFMPEG_PREFIX=<work dir>/ffprefix` `run.sh` builds libmpv on it and
runs the modes of its `PATCHED` table: the ones that need an FFmpeg patch, or
a newer FFmpeg than the system's.

**The outputs of iOS and tvOS**: `verify/tests/ios_session_test.sh`, in a
simulator on a Mac.

**After a refactor of the scripts**: `patch_identity_test.sh` checks that
two revisions of `patches/` make the same trees, so no rebuild is needed.

## The build scripts

A platform has one script, `scripts/build_libmpv_<platform>.sh`: its options,
its toolchain, its patches, and the arguments that are its own. What they
share is in `scripts/shared/`:

| File | What it has |
| :--- | :--- |
| `_versions.sh`, `_sources.sha256` | The pinned versions, and the checksum of every source |
| `_helpers.sh` | Log lines, checked downloads, extraction, the clean-up |
| `_audio_only.sh`, `_config.sh` | Which patches and components are on, and the arguments of FFmpeg and mpv |
| `_patches.sh` | The patches of every platform |
| `_cross.sh` | The toolchains of Linux and Windows |
| `_deps.sh`, `../build_openssl.sh` | The builds of the dependencies, of FFmpeg and of mpv |
| `_android.sh` | The NDK |
| `_apple.sh`, `_framework.sh` | The slices of macOS, iOS and tvOS, and their frameworks |
| `_wrapped.sh` | The build of Tizen, webOS and OHOS |
| `_linux_audio.sh` | The PipeWire and PulseAudio stubs of Linux |
| `_elf.sh` | Hardening flags, and the checks of a finished library |
| `_record.sh` | The build record and the licence texts |

A dependency is built the same way everywhere by its `cross_build_*`, which
reads the toolchain from variables such as `CC` and `CROSS_PREFIX_DIR`. A
platform that needs a patch or an argument of its own passes it in the call.

## Differences between the platforms

The FFmpeg configuration is one for every platform (`ffmpeg_common_args` in
`scripts/shared/_config.sh`), and `verify_ffmpeg_config` checks it after
each configure: the lists of decoders, parsers, filters and protocols are
shared. What differs:

| What | Where | Decided in |
| :--- | :--- | :--- |
| Network | The web has no sockets and no OpenSSL: http, https and `blob:` URLs go through the `webio` protocols, on the browser's fetch. Every other platform has FFmpeg's network protocols on OpenSSL | `ffmpeg_web_args` and `patch_ffmpeg_webio.py` in `scripts/build_libmpv_web.sh`, the `web` case of `verify_ffmpeg_config` |
| SMB | Not on the web. libsmb2 everywhere else | `DISABLED_PATCHES` in `scripts/build_libmpv_web.sh` |
| Kerberos for SMB | The GSS framework is linked on macOS and iOS only. tvOS has no GSS framework, and the other builds add no Kerberos library | `apply_libsmb2_post_install_fixes` in `scripts/shared/_patches.sh` |
| AudioToolbox decoders | `aac_at`, `alac_at` and `mp3_at` on macOS, iOS and tvOS only. FFmpeg's configure leaves them out elsewhere | `--enable-audiotoolbox` in the macOS and iOS scripts, the AudioToolbox case of `verify_ffmpeg_config` |
| Audio outputs | CoreAudio and AVFoundation on macOS. AudioUnit and AVFoundation on iOS and tvOS. AudioTrack, AAudio and OpenSL ES on Android. WASAPI on Windows. ALSA, PulseAudio and PipeWire on Linux. `ao_tizen` on Tizen. ALSA on webOS. `webaudio` on the web | the `-D<output>=enabled` arguments of mpv in each platform script |
| Optimization of mpv | `-Oz` on Android, macOS, iOS, tvOS and the web. `-Os`, from meson's `-Doptimization=s`, on Linux, Windows, Tizen and webOS | `-Dc_args` in `scripts/build_libmpv_android.sh`, `apple_mpv_c_args` in `scripts/shared/_apple.sh`, `WEB_OPT` in `scripts/build_libmpv_web.sh`, `mpv_common_args` in `scripts/shared/_config.sh` |
| C++ runtime | Linked in on Tizen (`-static-libstdc++`), on Android (the NDK's static libc++) and on Windows (`-static`). The system's `libstdc++.so.6` on webOS, whose NDK has no static one, and on Linux | the link arguments of mpv in each platform script, the NEEDED allowlist of `scripts/verify/common.sh` |
| ALSA on Linux and webOS | `libasound.so.2` is a `DT_NEEDED`: the library does not load without it. PipeWire and PulseAudio on Linux are stubs loaded at the first use | `-Dalsa=enabled` and `build_audio_stubs` in `scripts/shared/_linux_audio.sh`, `ALLOWED_LIBS` in `scripts/build_libmpv_webos.sh` |
| glibc floor | 2.31 on Linux, 2.30 on Tizen, 2.39 on webOS | `LINUX_GLIBC_FLOOR`, `TIZEN_GLIBC_FLOOR` and `WEBOS_GLIBC_FLOOR` in `scripts/shared/_elf.sh` |
| Android `x86` | `ABIS` accepts it, with FFmpeg's assembly off, but no target of `./build` and no job of the Build workflow builds it: it is never tested | `scripts/build_libmpv_android.sh`, `tui/targets.go`, `.github/workflows/build.yml` |

## Hardening flags

The ELF builds of Linux, Tizen and webOS take their hardening from two
functions of `scripts/shared/_elf.sh`:

- `hardening_cflags`: `-fstack-protector-strong` and `-D_FORTIFY_SOURCE=2`.
  It is in the `CFLAGS` and `CXXFLAGS` every dependency reads, in FFmpeg's
  `--extra-cflags` and in mpv's `-Dc_args`.
- `hardening_ldflags`: `-Wl,-z,relro,-z,now,-z,noexecstack`, in mpv's link
  arguments: full RELRO, so the GOT is read-only once the library is loaded.

meson drops the `CFLAGS` and `LDFLAGS` of the environment for a language
whose `-Dc_args` or `-Dc_link_args` is given, which is why mpv takes both
explicitly.

Android and Windows add nothing: the NDK already gives the canary, fortify,
full RELRO and `BIND_NOW`, and binutils and llvm-mingw set `DYNAMIC_BASE`,
`HIGH_ENTROPY_VA` and `NX_COMPAT`. The Windows DLLs have no stack canary.

Each build asserts its result (`assert_hardening`), and L16 of
`verify_binaries.sh` checks the shipped files again: a non-executable
`GNU_STACK`, `GNU_RELRO`, `BIND_NOW`, `__stack_chk_fail` among the undefined
symbols and no `TEXTREL` on ELF, the three DllCharacteristics on Windows.
`verify/tests/hardening_test.sh` runs those checks on good and bad samples,
in the TUI job of `checks.yml`.

## In CI

- `checks.yml` runs on a push to any branch but `release/` and `ci/`, and
  on every pull request, unless the commit changes only the documents:
  lint as warnings, `go vet` and `go test` of the TUI with the tests of
  `verify/tests`, the native tests with AddressSanitizer, and the outputs of
  iOS and tvOS in a simulator. It needs no secret, so a pull request from a fork runs it too.
  The native tests and the simulators are skipped when they passed in the
  last week on the same files: `.github/not-tested.txt` names the files they
  do not read, and they delete them first. By hand
  (`gh workflow run checks.yml --ref <branch>`) everything runs.
- `images.yml` makes the Docker images of `build.yml` on every push to
  `main`, so that the first Build of a release finds their layers in the
  Actions cache: a branch reads its own cache and the one of `main` alone.
- Every workflow installs Ubuntu packages with `.github/ci/apt_install.sh`,
  which gives up on a slow mirror and tries again. `apt_install_test.sh`
  fails on a direct `apt-get`.
- `build.yml` builds everything on a push to `release/rN`, or by hand
  (`gh workflow run build.yml --ref <branch>`): fifteen libraries and the
  web module. It calls the jobs of `checks.yml` instead of copying them,
  and its release waits for the native ones. The `webos` image is built
  without the Actions cache, because LG's licence keeps the NDK on our
  machines.
- `check-mpv-audio-kit.yml` runs the tests of mpv_audio_kit against the
  binaries of a Build:

  ```bash
  gh workflow run check-mpv-audio-kit.yml --ref <branch> \
    -f libs_run=<Build run id> -f kit_ref=<kit branch> -f tags='[native]'
  ```

  Without `libs_run` it takes the latest successful Build of `release/rN`
  started by a push, `rN` being `LIBMPV_RELEASE` of that branch, and stops
  when there is none. A push to a `ci/` branch starts it too, with the
  tags, and `[libs_run <id>]` if needed, in the commit message.

  Without a tag it runs the kit's tests on macOS and Windows, the app builds
  and the iOS simulator. `[full check]` adds the Android emulators;
  `[android emu]`, `[native]` and the others at the top of the workflow
  run only their part, and leave the rest out. `[streams]` plays downloads
  on a PipeWire and the transcodes of a real Jellyfin, and compares their
  samples (`verify/streams_test.py`). The libraries are also
  compared with the last published release on Linux, Windows, macOS and
  Android, on x86_64 and on ARM (`verify/compare`, alone with
  `[compare only]`), and on Linux with the inventory of the repository
  (`verify/compare/inventory/linux.txt`). The Android emulators are
  API 24, 29 and 34 on phones, and API 36 on Android TV;
  `.github/diag/android_emulator.sh` runs the integration tests of the
  kit's `test_app` on each. Tizen, webOS, tvOS and OpenHarmony run in
  workflows of the kit, which the release gate asks for.

  A run that left jobs out is still green. Its Summary job lists every
  job with its result and the tag that left it out, and says whether the
  run is a complete check: `[full check]` with no other tag, every job
  green, on a Build started by a push to `release/rN`. The runners and
  Flutter are named by version in the workflow; a new Flutter is tried
  with `-f flutter=<version>` before the pin moves.

## Releases

Work goes to `wip/rN-<topic>` branches, and to `release/rN` once its CI is
green and the change has had a review. A push to `release/rN` builds the
release: `LIBMPV_RELEASE` must be `rN` there, or the first job stops. Push
the same commit to its `wip/` branch, so `checks.yml` runs beside the Build.

Before a push, `scripts/prepush.sh` runs what takes CI an hour to say: the
names the LGPL build refuses, lint, the tests of `verify/tests`, and the
native tests the change asks for, in a container of Ubuntu 24.04. The kit
has its own, and its CI runs on the branch before the final Build:
everything but the pin of the libraries is ready by then.

1. The Build of `release/rN` is green, verify included. Its run id is the
   one of every step below: the libraries published are the ones checked.
2. Every check of that Build is green, on the commit of the kit that will
   be published. One command starts what is missing, follows it and asks
   the gate:

   ```bash
   .github/ci/release_checks.py <Build run id> <kit commit> --ref <kit branch>
   ```

   It can be called as soon as the Build runs. The checks start when `Collect
   release` ends, while `Verify` goes on, and the gate is asked only once
   the whole Build is green. A Build that runs again as a whole makes other
   libraries: the checks from before it do not count.

   The run with the longest Mac job starts first, by the times of the last
   green runs. The others with Mac jobs are held until its long ones have a
   place, ten minutes at most, and the status line says `held`.

   It reads the reds of the Build before it starts anything. It can be
   stopped and called again. A red of the machine (a download, a
   mirror, a container that does not start) runs again by itself, and is
   written in a register. A red test stops it: read the log, then write the
   reason with `--explain <job> "<why>"`. It never runs a test again.

   `release_gate.sh <Build run id> <kit commit>` has the last word. It asks
   for the Build itself, green, for the newest complete check
   (`[full check]`), the kit's CI, its tvOS, Tizen, webOS and OpenHarmony
   workflows, all on the libraries of that Build, and for `checks.yml` on the commit of the Build. A run counts for
   every commit of the kit with the same content, the files of its
   `.github/not-tested.txt` left out, and for a week. The CI on the commit
   itself must be green too: for documents and images it takes some
   minutes. An older green run does not cover a newer red one, and a red
   of an earlier attempt, of the Build too, needs its reason in the register.

   Every platform of the kit's `test/case_platforms.tsv` leaves the results
   of its cases in one of those runs. The gate prints them as a table, and
   refuses a case that failed or never ended, a skip that
   `test/expected_skips.tsv` does not name, one it names that ran, and a
   required platform with no results. A skip of a whole file is printed with
   the number of tests it covered. A platform that `main` of the kit
   requires cannot be on trial, or gone, in the commit to publish.

   A check with a file that never started on the simulator or on an
   emulator does not count: the Summary job lists it under "Never started".
   Run the whole check again, since there is no red job to run alone. A
   later commit to `release/rN` is a new Build, and needs its own checks.
3. The `libmpv-rN` release goes on `mpv_audio_kit` with the libraries,
   `libmpv_web.zip`, `licenses.zip` and `manifest.json` of the
   `libmpv-release` artifact of that run. Its notes come from the
   CHANGELOG.
4. The commit of that Build (`source.commit` of `manifest.json`) gets the
   annotated tag `libmpv-rN` here, so the source of the published binaries
   stays reachable once the branch is gone.
5. `release/rN` goes to `main` with the version in the CHANGELOG, that
   commit gets the annotated tag `vX.Y.Z`, and mpv_audio_kit runs
   `scripts/update_libmpv.sh rN`.

   ```bash
   git tag -a libmpv-rN <commit of the Build> -m 'Source of the libmpv-rN binaries (manifest commit)'
   git tag -a vX.Y.Z <release commit on main> -m 'libmpv-scripts X.Y.Z (libmpv-rN)'
   git push origin libmpv-rN vX.Y.Z
   ```

   A tag starts no workflow.

Each version of mpv_audio_kit runs on the one release of its pin
(`doc/adr` of the kit, record 0003): a fix of the binaries is a new `rN`,
never a new upload to an old one.
