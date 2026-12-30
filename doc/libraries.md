# Libraries

<p><a href="building.md"><picture><source media="(max-width: 640px)" srcset="../imgs/figures/link_building_phone.svg" width="50%"><img src="../imgs/figures/link_building.svg" width="25%" alt="Building"></picture></a><a href="libraries.md"><picture><source media="(max-width: 640px)" srcset="../imgs/figures/link_libraries_on_phone.svg" width="50%"><img src="../imgs/figures/link_libraries_on.svg" width="25%" alt="Libraries"></picture></a><a href="developing.md"><picture><source media="(max-width: 640px)" srcset="../imgs/figures/link_developing_phone.svg" width="50%"><img src="../imgs/figures/link_developing.svg" width="25%" alt="Developing"></picture></a><a href="../CHANGELOG.md"><picture><source media="(max-width: 640px)" srcset="../imgs/figures/link_changelog_phone.svg" width="50%"><img src="../imgs/figures/link_changelog.svg" width="25%" alt="Changelog"></picture></a></p>

## The files

| Platform | Architectures | File in `builds/release/` |
| :--- | :--- | :--- |
| macOS | arm64 and x86_64, universal | `libmpv_macos.xcframework.zip` |
| iOS | arm64 device, arm64 and x86_64 simulator | `libmpv_ios.xcframework.zip` |
| tvOS | arm64 device, arm64 and x86_64 simulator | `libmpv_tvos.xcframework.zip` |
| Android | arm64-v8a, armeabi-v7a, x86_64 | `libmpv_android-<abi>.so` |
| Linux | x86_64, aarch64 | `libmpv_linux-<arch>.so` |
| Windows | x86_64, arm64 | `libmpv_windows-<arch>.dll` |
| OHOS | arm64-v8a, x86_64 for the emulators | `libmpv_ohos-<abi>.so` |
| Tizen | armv7l for the TVs, x86_64 for the emulator | `libmpv_tizen-<arch>.so` |
| webOS | armv7l | `libmpv_webos-armv7l.so` |
| Web | wasm32 with threads | `libmpv_web.zip` |

They export only `mpv_*`, plus the `mak_pcm_*` functions that feed live PCM to the `mak-pcm` protocol. There are no video decoders.

---

## What each one needs

| Platform | Minimum | Audio output |
| :--- | :--- | :--- |
| macOS | macOS 12.0 | CoreAudio, AVFoundation |
| iOS and tvOS | 15.0 | AudioUnit, AVFoundation |
| Android | API 24 | AudioTrack, AAudio, OpenSL ES |
| Linux | glibc 2.31 and ALSA | ALSA, PulseAudio, PipeWire |
| Windows | Windows 10 | WASAPI |
| OHOS | API 12 | OHAudio |
| Tizen | Tizen 6.0 | `ao_tizen` |
| webOS | webOS 26 | ALSA |
| Web | a cross-origin isolated page | Web Audio |

On every ELF platform the SONAME is `libmpv_audio_kit.so`, so the library can live next to another plugin's libmpv.

### Linux

PipeWire (0.3.57 or later) and PulseAudio are loaded only when they are installed. ALSA is always needed.

### OHOS

The library depends only on the system's `libc.so` and `libohaudio.so`. libc++ and libunwind are linked in, so the app needs no `libc++_shared.so`.

### Tizen

It runs on the TVs from 2021 on, with their glibc 2.30. The audio output uses the system's `capi-media-audio-io` and `capi-media-sound-manager`. libgcc and libstdc++ are linked in.

### webOS

It needs glibc 2.39, ALSA and the libstdc++ of webOS 26.

### Web

The module is built by Emscripten 7.0.0 with pthreads. The zip holds `libmpv.mjs`, `libmpv.wasm`, the AudioWorklet `mak_webaudio_processor.js` and `build_web.json`.

- It also exports the `mak_web_*`, `mak_wa_*` and `mak_webio_*` calls of its glue, and `malloc` and `free`.
- The page must be cross-origin isolated (COOP and COEP).
- A server of another origin must send CORS headers and expose `Content-Range`. Without it, a server that caps each answer cuts the file.
- The memory starts at 32 MB and grows to 2 GB. A client can pass a smaller shared `wasmMemory`.
- There is no SMB.

---

## Records

Each build leaves `build_<target>.json`, with the licence, the patches and the filters, and its licence texts. `./build manifest` turns them into `manifest.json` and `licenses.zip`, and fails when the libraries disagree. [Licences](licenses.md#licenseszip) says what the zip holds.

---

## Installing into mpv_audio_kit

`mpv_audio_kit` gets libmpv through a build hook (`hook/build.dart`). When an app builds, the hook downloads the library for the target from the package's `libmpv-rN` GitHub release and checks its SHA-256. To point the package at a release, run this in `mpv_audio_kit`:

```bash
# a published release
scripts/update_libmpv.sh r37

# before publishing it
scripts/update_libmpv.sh r37 path/to/manifest.json
```

It writes the release into `lib/src/internals/library/libmpv_release.dart` and the hashes from `manifest.json` into the hook, installs the web module of `libmpv_web.zip` in `web/` once its hashes and ABI check, and copies the manifest to `tool/codegen`. Before publishing, `libmpv_web.zip` and `licenses.zip` must sit beside `manifest.json`, as they do in the Build's `libmpv-release` artifact.

---

## Checking them

`./build verify` checks every library in `builds/release/`: architecture, API, patched properties, decoders and filters, no video code, dependencies and licence. Where the host can load a library, it calls into it.

The patches, the network protocols and the web module have tests of their own. Their commands and requirements are in [`verify/README.md`](../verify/README.md).
