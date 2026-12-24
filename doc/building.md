# Building

<p><a href="building.md"><picture><source media="(max-width: 640px)" srcset="../imgs/figures/link_building_on_phone.svg" width="50%"><img src="../imgs/figures/link_building_on.svg" width="25%" alt="Building"></picture></a><a href="libraries.md"><picture><source media="(max-width: 640px)" srcset="../imgs/figures/link_libraries_phone.svg" width="50%"><img src="../imgs/figures/link_libraries.svg" width="25%" alt="Libraries"></picture></a><a href="developing.md"><picture><source media="(max-width: 640px)" srcset="../imgs/figures/link_developing_phone.svg" width="50%"><img src="../imgs/figures/link_developing.svg" width="25%" alt="Developing"></picture></a><a href="../CHANGELOG.md"><picture><source media="(max-width: 640px)" srcset="../imgs/figures/link_changelog_phone.svg" width="50%"><img src="../imgs/figures/link_changelog.svg" width="25%" alt="Changelog"></picture></a></p>

## Requirements

Building needs only this repository and the tools of the targets you pick:

| Tool | Needed for |
| :--- | :--- |
| [Go](https://go.dev/dl/) | always, it runs `./build` |
| [Docker](https://docs.docker.com/get-docker/) | Linux, Windows, Android, OHOS, Tizen and webOS (Android on macOS builds without it) |
| Xcode | macOS, iOS and tvOS |
| [emsdk](https://emscripten.org/docs/getting_started/downloads.html) 7.0.0, meson and ninja | the web |

The builds download the rest: the Android NDK, the OpenHarmony SDK and the Tizen 6.0 packages. LG's webOS NDK is installed when the `webos` Docker image is built (see [Tizen and webOS](#tizen-and-webos)).

| Host | Targets |
| :--- | :--- |
| macOS | all of them |
| Linux | all except macOS, iOS and tvOS |
| Windows | all except macOS, iOS, tvOS and the web |

Linux builds only for the architecture of the host. [GitHub Actions](#on-github-actions) builds everything, whatever you have.

Everything lands in `builds/`: the libraries and `manifest.json` in `builds/release/`, the logs in `builds/logs/`, the intermediate trees in `builds/work/`.

---

## The menu

Run `./build`. It has five tabs, opened with the keys 1 to 5. The arrows move, the keys of each tab are at the bottom, and `?` lists all of them. Whatever stops a build or deletes an image asks for a second press.

In the recordings below, the key pressed is at the top right, and `▸▸` marks a build played faster than it ran.

### Build

One row for each platform, with its architectures. Space selects one, `a` the whole platform and `A` everything your computer builds. Enter starts the builds from anywhere in the list.

Each build then has a row with its step, its time and the size of the library it wrote. The end of the log is under them, and Enter opens all of it.

<picture>
  <source media="(prefers-reduced-motion: reduce)" srcset="../imgs/tui_build.png">
  <img src="../imgs/tui_build.gif" width="100%" alt="Builds in progress, with the step and the time of each: the log of one is opened, and a queued one is cancelled">
</picture>

### Tools

Write `manifest.json` for the built libraries (Manifest), check them (Verify), and refresh the bundled CA certificates (Update CA). Two options say whether to stop at the first build that fails, and whether to delete the work files of a platform once it is built.

<picture>
  <source media="(prefers-reduced-motion: reduce)" srcset="../imgs/tui_verify.png">
  <img src="../imgs/tui_verify.gif" width="100%" alt="Verify runs on every library, then the checks and the log of one are opened">
</picture>

### Docker

See, build or delete the Docker images. The image a build needs is created the first time.

<picture>
  <source media="(prefers-reduced-motion: reduce)" srcset="../imgs/tui_docker.png">
  <img src="../imgs/tui_docker.gif" width="100%" alt="The Docker images of the toolchains, with their size: one is deleted, with a second press of x">
</picture>

### Settings

Choose which audio decoders, audio filters and patches go into the build, and in the License tab whether to make the GPL build (see [Licences](licenses.md#the-gpl-build)). Fewer decoders and filters make a smaller library, but a format you remove won't play. Your choices are saved separately from the defaults, and you can reset them at any time.

<picture>
  <source media="(prefers-reduced-motion: reduce)" srcset="../imgs/tui_settings.png">
  <img src="../imgs/tui_settings.gif" width="100%" alt="The sections of the settings: a patch is switched off, and leaving asks whether to save">
</picture>

### Dependencies

The main libraries of the build, with their version and licence. The complete list for each target, with SPDX ids, is in its `THIRD_PARTY_LICENSES.txt`.

<img src="../imgs/tui_dependencies.png" width="100%" alt="The pinned dependencies and their licences">

---

## The platforms

### macOS, iOS and tvOS

On a Mac with Xcode:

```bash
# a universal xcframework
./build macos

# device and simulator
./build ios
./build tvos

# one architecture
./build macos-arm64
```

### Android

On macOS it builds on the host, which is the fastest option. Elsewhere it builds in Docker. The Docker tab can force Docker on macOS too.

```bash
# all three ABIs
./build android

# one ABI
./build android-arm64-v8a
```

### Linux and Windows

Both build in Docker. Linux builds natively on Ubuntu 20.04, for the glibc 2.31 floor, so an x86_64 host builds `linux-x86_64` and an arm64 host builds `linux-aarch64`. Windows cross-compiles both architectures from any host.

```bash
# on an x86_64 host
./build linux-x86_64

# x86_64 and arm64
./build windows
```

### OHOS

For OpenHarmony and HarmonyOS: arm64-v8a for the devices, x86_64 for the emulators. It builds in a `linux/amd64` container with the clang of the public OpenHarmony SDK, which the build downloads at its pin (`scripts/ohos/ohos_sdk.sh`).

```bash
./build ohos
./build ohos-arm64-v8a
```

### Tizen and webOS

Both build in Docker, from any host.

```bash
# armv7l for the TVs, x86_64 for the emulator
./build tizen

./build webos-armv7l
```

The `tizen` image has clang and lld. Each build unpacks a sysroot of Tizen 6.0 packages from download.tizen.org, every package checked against `scripts/tizen/tizen_sysroot.sha256`.

The `webos` image is `linux/amd64`, because LG's NDK runs on x86_64 only. It downloads the webOS NDK 11.2.0 from LG's release, checks its SHA-256 and runs its installer with `-y`, which accepts LG's licence. That licence allows the NDK on your own machines only: do not push the image, and do not publish the NDK or its sysroot. The Build workflow builds the image without the Actions cache for the same reason. `./build verify` takes the TVs' sysroot out of the same installer, into `builds/work/webOS/ndk/`, to check the webOS library.

### Web

On a Linux or macOS host, with the emsdk at 7.0.0 (`./emsdk install 7.0.0 && ./emsdk activate 7.0.0`) and meson and ninja on the `PATH`:

```bash
EMSDK=path/to/emsdk ./build web
```

It builds FFmpeg, mpv and their dependencies as WebAssembly archives in `builds/work/Web/`, then links the module into `builds/release/libmpv_web/` and packs it into `builds/release/libmpv_web.zip`. `scripts/build_libmpv_web.sh` takes the same variables as the other builds, plus `STAGE=link` to relink only.

---

## Targets and variables

`./build` accepts targets as arguments and runs them in order, stopping at the first failure. `./build all` builds everything this host can, except the web, then the manifest.

These variables are passed to the Docker builds:

| Variable | Effect |
| :--- | :--- |
| `JOBS=N` | parallel jobs, all cores by default |
| `ENABLE_LTO_DEPS=0` | turn off link-time optimization for the dependencies |
| `FORCE_DOWNLOAD=1` | download the sources again |
| `KEEP_BUILD=1` | keep the build folders |
| `WIPE_ALL=1` | also delete the downloaded sources |
| `LIBMPV_GPL=1` | the GPL build with Rubber Band (see [Licences](licenses.md#the-gpl-build)) |

Two more apply to the builds on the host (macOS, iOS, tvOS, web, and Android on a Mac) and to CI:

| Variable | Effect |
| :--- | :--- |
| `STRICT_SOURCES=1` | stop on a source that is not pinned |
| `RECORD_SOURCES=<file>` | append the line of every unpinned source to a file |

To build another version of a dependency, set `MPV_VERSION`, `FFMPEG_VERSION` and so on (see `scripts/shared/_versions.sh`). This works for a build on the host or a build script run directly: `./build` does not pass them to Docker.

---

## On GitHub Actions

Every push to a `release/` branch runs `.github/workflows/build.yml` with `STRICT_SOURCES=1`:

- its first job, `release-branch`, stops the run when `LIBMPV_RELEASE` is not of the form `rN`, or not the `rN` of a `release/rN` branch;
- it builds all fifteen libraries and the web module, Apple included;
- it uploads them as the `libmpv-release` artifact, with the records, `licenses.zip` and `manifest.json`;
- it runs `./build verify`, the patch tests, a tone with the Linux library in a bare Debian 11, and the web checks in Node and Chrome;
- beside the release, without holding it back, it runs lint, the tests of the TUI and of `verify/tests`, the web checks in Firefox and the web build with AddressSanitizer.

A build stopped by an unpinned source uploads the line to add as an `unpinned-sources-<job>` artifact.

---

## Troubleshooting

- **"Go not found"**: install Go and run again.
- **A Linux, Windows, Android, OHOS, Tizen or webOS build fails right away**: Docker isn't running.
- **macOS, iOS and tvOS are greyed out**: they need a Mac with Xcode. GitHub Actions can build them instead.
- **The first Docker build is slow**: it is building the image, and later builds reuse it.
- **"Unpinned source"**: a download is not in `scripts/shared/_sources.sha256`. Add the line the error prints, or collect the lines with `RECORD_SOURCES=<file>` in a build on the host.
- **"the Linux build is native-only"**: Linux builds only for the architecture of the host. Use a host of the other architecture, or GitHub Actions.
- **Android in Docker is slow on Apple Silicon**: the NDK is x86_64 only. Build on the host (the default), or turn on Rosetta in Docker Desktop.
