<picture><source media="(max-width: 640px)" srcset="imgs/figures/banner_phone.svg"><img src="imgs/figures/banner.svg" width="100%" alt="libmpv-scripts. Audio-only libmpv, built for every platform."></picture>

<p><a href="CHANGELOG.md"><picture><source media="(max-width: 640px)" srcset="imgs/figures/badge_version_phone.svg" width="25%"><img src="imgs/figures/badge_version.svg" width="12.5%" alt="version 0.7.0"></picture></a><a href="https://mpv.io"><picture><source media="(max-width: 640px)" srcset="imgs/figures/badge_mpv_phone.svg" width="25%"><img src="imgs/figures/badge_mpv.svg" width="12.5%" alt="mpv 0.42.0"></picture></a><a href="https://ffmpeg.org"><picture><source media="(max-width: 640px)" srcset="imgs/figures/badge_ffmpeg_phone.svg" width="25%"><img src="imgs/figures/badge_ffmpeg.svg" width="12.5%" alt="FFmpeg 9.0.3"></picture></a><a href="LICENSE"><picture><source media="(max-width: 640px)" srcset="imgs/figures/badge_license_phone.svg" width="25%"><img src="imgs/figures/badge_license.svg" width="12.5%" alt="BSD-3-Clause"></picture></a><a href="https://github.com/ales-drnz/libmpv-scripts"><picture><source media="(max-width: 640px)" srcset="imgs/figures/badge_stars_phone.svg" width="25%"><img src="imgs/figures/badge_stars.svg" width="12.5%" alt="Star"></picture></a><a href="https://discord.gg/g2Qf4Mq9MP"><picture><source media="(max-width: 640px)" srcset="imgs/figures/badge_discord_phone.svg" width="25%"><img src="imgs/figures/badge_discord.svg" width="12.5%" alt="Discord"></picture></a><a href="https://www.patreon.com/cw/ales_drnz"><picture><source media="(max-width: 640px)" srcset="imgs/figures/badge_patreon_phone.svg" width="25%"><img src="imgs/figures/badge_patreon.svg" width="12.5%" alt="Patreon"></picture></a><a href="https://www.buymeacoffee.com/ales.drnz"><picture><source media="(max-width: 640px)" srcset="imgs/figures/badge_coffee_phone.svg" width="25%"><img src="imgs/figures/badge_coffee.svg" width="12.5%" alt="Buy a coffee"></picture></a></p>

The build scripts for the libmpv inside [`mpv_audio_kit`](https://pub.dev/packages/mpv_audio_kit). They compile [mpv](https://mpv.io) and [FFmpeg](https://ffmpeg.org) without video, with the patches the package relies on: exact samples, waveforms, a loudness scan, audio taps, recovery from network errors and more. The targets are macOS, iOS, tvOS, Android, Linux, Windows, OpenHarmony and HarmonyOS (OHOS), Tizen, webOS and the browser.

<p><a href="doc/building.md"><picture><source media="(max-width: 640px)" srcset="imgs/figures/link_building_phone.svg" width="50%"><img src="imgs/figures/link_building.svg" width="25%" alt="Building"></picture></a><a href="doc/libraries.md"><picture><source media="(max-width: 640px)" srcset="imgs/figures/link_libraries_phone.svg" width="50%"><img src="imgs/figures/link_libraries.svg" width="25%" alt="Libraries"></picture></a><a href="doc/developing.md"><picture><source media="(max-width: 640px)" srcset="imgs/figures/link_developing_phone.svg" width="50%"><img src="imgs/figures/link_developing.svg" width="25%" alt="Developing"></picture></a><a href="CHANGELOG.md"><picture><source media="(max-width: 640px)" srcset="imgs/figures/link_changelog_phone.svg" width="50%"><img src="imgs/figures/link_changelog.svg" width="25%" alt="Changelog"></picture></a></p>

```bash
git clone https://github.com/ales-drnz/libmpv-scripts
cd libmpv-scripts
./build
```

On Windows use `build.cmd`. You need [Go](https://go.dev/dl/), and the toolchain of the targets you pick: [Docker](https://docs.docker.com/get-docker/), Xcode for Apple, the emsdk for the web.

<picture>
  <source media="(prefers-reduced-motion: reduce)" srcset="imgs/tui_targets.png">
  <img src="imgs/tui_targets.gif" width="100%" alt="The menu in use: three platforms chosen, their builds followed to the end, then the other four tabs">
</picture>

---

## What it produces

<picture><source media="(max-width: 640px)" srcset="imgs/figures/libraries_phone.svg"><img src="imgs/figures/libraries.svg" width="100%" alt="The 16 files of builds/release, in MB: libmpv_macos.xcframework.zip 6.96, libmpv_ios.xcframework.zip 10.33, libmpv_tvos.xcframework.zip 10.33, libmpv_android-arm64-v8a.so 6.36, libmpv_android-armeabi-v7a.so 6.69, libmpv_android-x86_64.so 6.92, libmpv_linux-x86_64.so 7.58, libmpv_linux-aarch64.so 8.05, libmpv_windows-x86_64.dll 6.99, libmpv_windows-arm64.dll 6.71, libmpv_ohos-arm64-v8a.so 7.37, libmpv_ohos-x86_64.so 7.77, libmpv_tizen-armv7l.so 5.55, libmpv_tizen-x86_64.so 7.76, libmpv_webos-armv7l.so 5.48, libmpv_web.zip 2.01"></picture>

<picture><source media="(max-width: 640px)" srcset="imgs/figures/needs_phone.svg"><img src="imgs/figures/needs.svg" width="100%" alt="What each platform needs, and its audio outputs. macOS: macOS 12.0; CoreAudio, AVFoundation. iOS: iOS 15.0; AudioUnit, AVFoundation. tvOS: tvOS 15.0; AudioUnit, AVFoundation. Android: API 24; AudioTrack, AAudio, OpenSL ES. Linux: glibc 2.31, ALSA; ALSA, PulseAudio, PipeWire. Windows: Windows 10; WASAPI. OHOS: API 12; OHAudio. Tizen: Tizen 6.0; capi-media-audio-io. webOS: webOS 26; ALSA. Web: COOP and COEP; Web Audio"></picture>

What each file exports and links against is in [Libraries](doc/libraries.md).

---

## How a build works

<picture><source media="(max-width: 640px)" srcset="imgs/figures/build_flow_phone.svg"><img src="imgs/figures/build_flow.svg" width="100%" alt="A build in six steps. Download the pinned sources, checked by SHA-256 or commit. Apply the patch scripts. Build each target in its own toolchain: Xcode and the emsdk on the host, the others in a Docker image. Record manifest.json and licenses.zip. Verify every library. Release libmpv-r37 for mpv_audio_kit."></picture>

Every patch finds its place by exact text, and stops the build when upstream has changed underneath it. The versions are in `scripts/shared/_versions.sh`, the checksum of every source in `scripts/shared/_sources.sha256`.

[GitHub Actions](doc/building.md#on-github-actions) builds all sixteen files, whatever computer you have.

---

## From the command line

<picture><source media="(max-width: 640px)" srcset="imgs/figures/command_phone.svg"><img src="imgs/figures/command.svg" width="100%" alt="./build android-arm64-v8a verify. ./build opens the menu, and with a target builds it. android is the platform: on its own, all its architectures. -arm64-v8a is one architecture. verify is what runs next: a failure stops the run."></picture>

```bash
# every target
./build list

# everything this computer can build
./build all

# one library, then the checks
./build android-arm64-v8a verify
```

---

## Documentation

- [Building](doc/building.md): requirements, the menu, each platform, variables, GitHub Actions and troubleshooting
- [Libraries](doc/libraries.md): what each file exports and needs, the records of a build, installing into mpv_audio_kit
- [Developing](doc/developing.md): the patches, their tests, the build scripts, CI and releases
- [Verify](verify/README.md): the checks of the libraries and the tests of the patches
- [Licences](doc/licenses.md): the terms of the libraries, and what `licenses.zip` holds
- [CHANGELOG](CHANGELOG.md)

---

## Licences

This repository is BSD-3-Clause, except the files [`NOTICE`](NOTICE) lists. The libraries are **LGPL-3.0-or-later**, and an app of any licence can link them. In short, the app must:

- ship the licence texts (`THIRD_PARTY_LICENSES.txt` in `licenses.zip` is ready to ship);
- say that it uses libmpv under the LGPL;
- provide the source (`README.txt` in `licenses.zip` names every source);
- let the user replace the library.

[Licences](doc/licenses.md) has the details.

mpv and FFmpeg belong to their own projects, and libmpv-scripts is not affiliated with them.

If these scripts help you, you can support the work on [Patreon](https://www.patreon.com/cw/ales_drnz) or [Buy Me a Coffee](https://www.buymeacoffee.com/ales.drnz).

<p><a href="https://ales-drnz.com"><picture><source media="(max-width: 640px)" srcset="imgs/figures/foot_author_phone.svg" width="50%"><img src="imgs/figures/foot_author.svg" width="50%" alt="Alessandro Di Ronza"></picture></a><a href="https://claude.com/claude-code"><picture><source media="(max-width: 640px)" srcset="imgs/figures/foot_claude_phone.svg" width="50%"><img src="imgs/figures/foot_claude.svg" width="50%" alt="Made with Claude"></picture></a></p>
