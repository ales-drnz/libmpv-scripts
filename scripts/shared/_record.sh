# Copyright © 2026 & onwards, Alessandro Di Ronza <ales.drnz@gmail.com>.
# All rights reserved.
# Use of this source code is governed by BSD 3-Clause license that can be found in the LICENSE file.

# The build record of a stage (the patches it applied, its toolchain and its
# components) and the license texts that go with the binaries. Sourced by
# _audio_only.sh, part of it.

# ── Patch record ─────────────────────────────────────────────────────────────
# Each build records the toggleable patches it applied (the ids of the TUI
# catalog; the required ones always are) and the filters FFmpeg was
# configured with, so the manifest states what the binaries contain and not
# what the settings say when it runs (F211). The record lives in the prefix
# of the stage, under share/libmpv-scripts: a cached stage keeps its prefix,
# and with it its record.
#
# patch_record_start <tree> <prefix> — the stage patches a fresh <tree>
# (ffmpeg or mpv) and installs into <prefix>: start its record afresh, with
# the license it is configured for (LIBMPV_LICENSE). The FFmpeg one also keeps
# the AUDIO_FILTERS its configure compiles in.
patch_record_start() {
  local tree="$1" dir="$2/share/libmpv-scripts"
  mkdir -p "$dir"
  PATCH_RECORD="$dir/$tree.patches"
  : > "$PATCH_RECORD"
  printf '%s\n' "$LIBMPV_LICENSE" > "$dir/$tree.license"
  if [[ "$tree" == ffmpeg ]]; then
    printf '%s\n' "$AUDIO_FILTERS" > "$dir/audio_filters"
  fi
}

# record_patch <id> — note <id> in the record of the tree being patched.
record_patch() {
  if [[ -n "${PATCH_RECORD:-}" ]]; then
    printf '%s\n' "$1" >> "$PATCH_RECORD"
  fi
}

# toolchain_note <name> <value> — one more entry of the "toolchain" of the
# records this build writes (write_build_record): what only the platform
# script knows. A later note of the same name replaces the earlier one.
TOOLCHAIN_NOTES=()
toolchain_note() {
  local kept=() n
  for n in ${TOOLCHAIN_NOTES[@]+"${TOOLCHAIN_NOTES[@]}"}; do
    [[ "$n" == "$1="* ]] || kept+=("$n")
  done
  TOOLCHAIN_NOTES=(${kept[@]+"${kept[@]}"} "$1=$2")
}

# toolchain_lines — the "toolchain" of a record as name=value lines: the
# compiler, the build tools on PATH, then the notes. $CC may hold a launcher
# and flags ("ccache gcc"), so it is split into words on purpose.
toolchain_lines() {
  local cc="${BUILD_TOOLCHAIN_CC:-${CC:-}}" line tool n
  if [[ -n "$cc" ]]; then
    # shellcheck disable=SC2086
    # || true: head closing the pipe early is not a failed compiler.
    line="$($cc --version 2>/dev/null | head -1)" || true
    [[ -n "$line" ]] && printf 'compiler=%s\n' "$line"
  fi
  for tool in meson ninja cmake; do
    line="$("$tool" --version 2>/dev/null | head -1)" || true
    [[ -n "$line" ]] && printf '%s=%s\n' "$tool" "${line#cmake version }"
  done
  for n in ${TOOLCHAIN_NOTES[@]+"${TOOLCHAIN_NOTES[@]}"}; do
    printf '%s\n' "$n"
  done
  return 0
}

# write_build_record <target> <prefix>... — write builds/release/
# build_<target>.json, the record of libmpv_<target>.*: its release, its
# license, its patches and its filters, from the prefixes it was linked from
# (one per architecture or slice, which must agree). A stage cached from a
# build with the other license setting stops it, and so does a toggle with a
# side in each tree (read_error) found in one record only: a cached FFmpeg
# stage built with it and mpv built again without it, or the reverse.
# write_manifest.sh reads it. RELEASE_DIR overrides the directory.
#
# The record also names the toolchain, "toolchain": the first line of the
# compiler's --version (the $CC the build exports, or BUILD_TOOLCHAIN_CC),
# and meson, ninja and cmake as found on PATH, so a release states what
# compiled it and not only what a Dockerfile asked for. A script adds what
# only it knows (the NDK, Xcode and its SDK, emsdk) with toolchain_note.
# A tool that is not there is left out: the record never stops a build for it.
write_build_record() {
  local target="$1"; shift
  local out="${RELEASE_DIR:-$LIBMPV_SCRIPTS_ROOT/builds/release}"
  mkdir -p "$out"
  BUILD_TOOLCHAIN="$(toolchain_lines)" \
  python3 - "$out/build_$target.json" "$target" "$LIBMPV_RELEASE" "$LIBMPV_LICENSE" "$@" <<'PY'
import json, os, pathlib, sys

out, target, release, license, *prefixes = sys.argv[1:]
# The toggles that patch both trees, FFmpeg and mpv.
TWO_SIDED = {"read_error"}
records = []
for prefix in prefixes:
    d = pathlib.Path(prefix, "share", "libmpv-scripts")
    try:
        trees = {}
        for tree in ("ffmpeg", "mpv"):
            trees[tree] = set((d / f"{tree}.patches").read_text().split())
            built = (d / f"{tree}.license").read_text().strip()
            if built != license:
                sys.exit(f"{prefix}: {tree} was built {built}, this build is "
                         f"{license} (LIBMPV_GPL): clean the build directory "
                         "and build again")
        filters = (d / "audio_filters").read_text().strip().split(",")
    except FileNotFoundError as e:
        sys.exit(f"No patch record {e.filename}: a stage built before the "
                 "record existed, clean the build directory and build again")
    for tree, other in (("ffmpeg", "mpv"), ("mpv", "ffmpeg")):
        for half in sorted(TWO_SIDED & trees[tree] - trees[other]):
            sys.exit(f"{prefix}: {half} is in the {tree} stage and not in the "
                     f"{other} one (a stage built with other patches): clean "
                     "the build directory and build again")
    patches = trees["ffmpeg"] | trees["mpv"]
    records.append((sorted(patches), sorted(t for t in filters if t)))
if not records:
    sys.exit("write_build_record: no prefix")
if any(r != records[0] for r in records[1:]):
    sys.exit(f"The prefixes of {target} differ in patches or filters: "
             f"{dict(zip(prefixes, records))}")
patches, filters = records[0]
toolchain = dict(l.split("=", 1) for l in os.environ.get("BUILD_TOOLCHAIN", "").splitlines()
                 if "=" in l and l.split("=", 1)[1].strip())
pathlib.Path(out).write_text(json.dumps({
    "release": release,
    "target": target,
    "license": license,
    "patches": patches,
    "audioFilters": filters,
    "toolchain": toolchain,
}, indent=2) + "\n")
print(f"Wrote {out} ({license}, {len(patches)} patches, {len(filters)} filters)")
PY
}

# ── License texts ────────────────────────────────────────────────────────────
# write_licenses <target> <src dir> <component>... — write builds/release/
# licenses_<target>/: the license texts of every component linked into
# libmpv_<target>.*, copied from the source trees the build extracted into
# <src dir> (so they are the texts of the versions built), our own LICENSE,
# the notice of the Mozilla CA bundle when embed_cacert is on, README.txt:
# the license of the build and where its exact source is (the commit of this
# repo, and the tarballs and git tags this build checked against
# _sources.sha256, from SOURCES_FETCHED of _helpers.sh), and
# THIRD_PARTY_LICENSES.txt: the same texts in one plain-text file, each
# component with its name, version and SPDX license id, for an app to ship
# as it is. The caller lists
# what it links, by the settings of the build: rubberband only with gpl_build,
# libsmb2 only with patch_on libsmb2, the font stack only without
# libass_stripped, and the runtime libraries of the toolchain it links
# statically whose license asks for its notice in a binary (TOOLCHAIN below,
# texts in scripts/shared/licenses); <component>=<tree> names a tree the build
# extracted under another name (the mpv tree of each Apple arch). A component
# without its tree or its texts stops the build.
# write_manifest.sh packs the directories into licenses.zip. RELEASE_DIR
# overrides the directory.
#
# The same list, with the version of each component, goes into the record of
# the build as "components" (build_<target>.json next to the directory, or
# BUILD_RECORD when the record lives elsewhere): what this binary links, from
# the call that names it, not what _versions.sh pins for every platform. The
# runtime libraries of the toolchain have no version of their own and are
# left to "toolchain". No record there, nothing written.
#
# mpv and FFmpeg get the texts of the license they are built under (LGPL or
# GPL, see gpl_build; the LGPLv3 comes with the GPLv3 it adds to) with their
# own notes on it (Copyright, LICENSE.md); the
# other components every top-level LICENSE / COPYING / COPYRIGHT / NOTICE
# file they ship. A component without an SPDX id in SPDX below stops the
# build, so a new one gets its id.
write_licenses() {
  local target="$1" src="$2"; shift 2
  local out="${RELEASE_DIR:-$LIBMPV_SCRIPTS_ROOT/builds/release}/licenses_$target"
  # safe.directory: in Docker, root reads a checkout of the runner's user.
  local commit="${GITHUB_SHA:-$(git -c safe.directory='*' -C "$LIBMPV_SCRIPTS_ROOT" rev-parse HEAD 2>/dev/null || true)}"
  local extra=()
  patch_on embed_cacert && [[ " $* " == *" openssl "* ]] && extra+=(mozilla-ca)
  rm -rf "$out"
  # The versions a platform script pins itself are not exported.
  LIBPLACEBO_VERSION="${LIBPLACEBO_VERSION:-}" LIBUNIBREAK_VERSION="${LIBUNIBREAK_VERSION:-}" \
  LIBEXPAT_VERSION="${EXPAT_VERSION:-$LIBEXPAT_VERSION}" \
    python3 - "$out" "$target" "$src" "$commit" "$@" ${extra[@]+"${extra[@]}"} <<'PY'
import json, os, pathlib, re, shutil, sys

out, target, src, commit, *components = sys.argv[1:]
out, src = pathlib.Path(out), pathlib.Path(src)
root = pathlib.Path(os.environ["LIBMPV_SCRIPTS_ROOT"])
env = os.environ.get
gpl = env("LIBMPV_LICENSE") == "GPL-3.0-or-later"

def v(name):
    value = env(name, "")
    if not value:
        sys.exit(f"write_licenses: {name} is not set")
    return value[1:] if value.startswith("v") else value

# The SPDX id of each component, as linked here: mpv built with -Dgpl=false
# (true in the GPL build), FFmpeg with --enable-version3 (and --enable-gpl),
# libiconv and xz by their library, the static winpthreads and CRT of
# mingw-w64, the LLVM runtimes under their current license (code older than
# its relicensing is under the legacy NCSA OR MIT, in the same texts).
SPDX = {
    "mpv": "GPL-2.0-or-later" if gpl else "LGPL-2.1-or-later",
    "ffmpeg": "GPL-3.0-or-later" if gpl else "LGPL-3.0-or-later",
    "openssl": "Apache-2.0", "libxml2": "MIT", "zlib": "Zlib", "bzip2": "bzip2-1.0.6",
    "xz": "0BSD", "libiconv": "LGPL-2.1-or-later", "speexdsp": "BSD-3-Clause",
    "pipewire": "MIT", "libplacebo": "LGPL-2.1-or-later", "libsmb2": "LGPL-2.1-or-later",
    "rubberband": "GPL-2.0-or-later", "expat": "MIT", "libpng": "libpng-2.0",
    "freetype": "FTL OR GPL-2.0-or-later", "fribidi": "LGPL-2.1-or-later",
    "harfbuzz": "MIT-Modern-Variant", "fontconfig": "HPND-sell-variant",
    "libass": "ISC", "libunibreak": "Zlib", "mozilla-ca": "MPL-2.0",
    "winpthreads": "MIT AND BSD-3-Clause", "implib": "MIT",
    "mingw-w64-crt": "ZPL-2.1 AND ISC AND BSD-2-Clause AND dtoa AND SunPro AND MIT",
    "llvm-runtimes": "Apache-2.0 WITH LLVM-exception, legacy code NCSA OR MIT",
    "emscripten": "MIT OR NCSA", "musl": "MIT",
}

# The runtime libraries of the toolchain that a build links statically and
# whose license asks for its notice in a binary. No source tree of the build
# holds them, so scripts/shared/licenses/<name>/ has the upstream texts
# (SOURCES.txt there says where from). The caller lists the ones of its
# toolchain:
#   winpthreads    -lwinpthread, both Windows toolchains (MIT, BSD-3-Clause);
#   mingw-w64-crt  the CRT startup code and libmingwex/libmingw32 that -static
#                  links into every MinGW binary, both Windows toolchains: its
#                  ZPL-2.1 and BSD parts ask for the notices in binary form;
#   llvm-runtimes  libc++, libc++abi, libunwind and the compiler-rt builtins,
#                  linked statically on Android (libc++_static), Windows arm64
#                  (llvm-mingw, -static) and web (Emscripten). The LLVM
#                  exception of their Apache-2.0 waives the notice for code
#                  compiled into a binary, but the code older than the
#                  relicensing is still under the legacy NCSA OR MIT, whose
#                  terms keep the notice: shipped as cheap good practice;
#   emscripten     the JS glue and Emscripten's own system libraries in the
#                  web module (MIT OR NCSA, both keep the notice);
#   musl           the libc of the web module, musl as Emscripten bundles it
#                  (MIT).
# Not listed: libgcc and libstdc++ (GCC, Windows x86_64 and Linux), under the
# GCC Runtime Library Exception, which asks for no notice; glibc's static
# start files, under the LGPL with its linking exception; the compiler-rt
# builtins Apple's clang links, which the LLVM exception covers; and
# libc++/libSystem on Apple and glibc on Linux, which are dynamic.
TOOLCHAIN = {
    "winpthreads": ("mingw-w64 winpthreads", ["COPYING"]),
    "mingw-w64-crt": ("mingw-w64 runtime (CRT)", ["COPYING.MinGW-w64-runtime.txt"]),
    "llvm-runtimes": ("LLVM libc++, libc++abi, libunwind and compiler-rt",
                      [f"{d}/LICENSE.TXT" for d in ("libcxx", "libcxxabi", "libunwind", "compiler-rt")]),
    "emscripten": ("Emscripten", ["LICENSE"]),
    "musl": ("musl libc of Emscripten", ["COPYRIGHT"]),
}
VERSION = {"mpv": "MPV_VERSION", "ffmpeg": "FFMPEG_VERSION", "libplacebo": "LIBPLACEBO_VERSION",
           "libsmb2": "LIBSMB2_VERSION", "pipewire": "PIPEWIRE_VERSION",
           "speexdsp": "SPEEXDSP_VERSION", "harfbuzz": "HARFBUZZ_VERSION",
           "freetype": "FREETYPE_VERSION", "openssl": "OPENSSL_VERSION",
           "libxml2": "LIBXML2_VERSION", "zlib": "ZLIB_VERSION", "xz": "XZ_VERSION",
           "bzip2": "BZIP2_VERSION", "libiconv": "LIBICONV_VERSION",
           "rubberband": "RUBBERBAND_VERSION", "fribidi": "FRIBIDI_VERSION",
           "fontconfig": "FONTCONFIG_VERSION", "libass": "LIBASS_VERSION",
           "libpng": "LIBPNG_VERSION", "expat": "LIBEXPAT_VERSION",
           "libunibreak": "LIBUNIBREAK_VERSION"}

def text_of(path):
    data = path.read_bytes()
    try:
        return data.decode("utf-8")
    except UnicodeDecodeError:
        return data.decode("latin-1")

# name: (tree under <src>, the pins in _sources.sha256, license files or
# None for the usual names)
def table(name):
    if name == "mpv":
        return (f"mpv-{v('MPV_VERSION')}", rf"/mpv/archive/refs/tags/v{re.escape(v('MPV_VERSION'))}\.tar",
                ["LICENSE.GPL" if gpl else "LICENSE.LGPL", "Copyright"])
    if name == "ffmpeg":
        return (f"ffmpeg-{v('FFMPEG_VERSION')}", rf"/ffmpeg-{re.escape(v('FFMPEG_VERSION'))}\.tar",
                (["COPYING.GPLv3"] if gpl else ["COPYING.LGPLv3", "COPYING.GPLv3"]) + ["LICENSE.md"])
    if name == "libplacebo":
        return ("libplacebo-git", rf"/libplacebo\.git#v{re.escape(v('LIBPLACEBO_VERSION'))}$", None)
    if name == "libsmb2":
        return ("libsmb2", rf"/libsmb2\.git#v{re.escape(v('LIBSMB2_VERSION'))}$", None)
    if name == "pipewire":
        return (f"pipewire-{v('PIPEWIRE_VERSION')}", rf"/pipewire\.git#{re.escape(v('PIPEWIRE_VERSION'))}$", None)
    if name == "speexdsp":
        ver = re.escape(v("SPEEXDSP_VERSION"))
        return (f"speexdsp*-{v('SPEEXDSP_VERSION')}", rf"/(speexdsp|SpeexDSP)-{ver}\.tar", None)
    if name == "harfbuzz":
        ver = re.escape(v("HARFBUZZ_VERSION"))
        return (f"harfbuzz-{v('HARFBUZZ_VERSION')}", rf"/harfbuzz(/archive/refs/tags/|-){ver}\.tar", None)
    if name == "freetype":
        return (f"freetype-{v('FREETYPE_VERSION')}", rf"/freetype-{re.escape(v('FREETYPE_VERSION'))}\.tar",
                ["LICENSE.TXT", "docs/FTL.TXT", "docs/GPLv2.TXT"])
    var = VERSION.get(name)
    if not var:
        sys.exit(f"write_licenses: unknown component {name}")
    return (f"{name}-{v(var)}", rf"/{name}-{re.escape(v(var))}\.tar", None)

USUAL = re.compile(r"^(licen[cs]e|copying|copyright|notice)([.-].*)?$", re.I)
def lines(path):
    return [tuple(l.split(None, 1)) for l in path.read_text().splitlines()
            if l.strip() and not l.startswith("#")]
# The sources this build checked (SOURCES_FETCHED of _helpers.sh), each once:
# only those, so a component pinned under several URLs (mirrors, .tar.gz and
# .tar.xz) lists the one the build downloaded.
pinned = set(lines(root / "scripts/shared/_sources.sha256"))
fetched = pathlib.Path(env("SOURCES_FETCHED") or "/nonexistent")
pins = list(dict.fromkeys(lines(fetched))) if fetched.is_file() else []
out.mkdir(parents=True)
rows, sources, combined = [], [], []
for name in components:
    name, _, tree_name = name.partition("=")
    dest = out / name
    if name not in SPDX:
        sys.exit(f"write_licenses: no SPDX id for {name}")
    if name == "mozilla-ca":
        dest.mkdir()
        (dest / "NOTICE.txt").write_text(
            "libmpv embeds the Mozilla CA certificate store (patches/ffmpeg/embed_cacert/\n"
            "cacert.pem of libmpv-scripts, from https://curl.se/docs/caextract.html), made\n"
            "from Mozilla's certdata.txt. That data is subject to the terms of the Mozilla\n"
            "Public License, v. 2.0: https://mozilla.org/MPL/2.0/. Its source is the\n"
            "cacert.pem at the libmpv-scripts commit named in README.txt.\n")
        rows.append(f"  {name:<14} the Mozilla CA bundle (MPL-2.0)")
        pem = (root / "patches/ffmpeg/embed_cacert/cacert.pem").read_text()
        when = re.search(r"Certificate data from Mozilla as of: (.*)", pem)
        combined.append(("Mozilla CA certificate store", f"as of {when.group(1).strip()}" if when else "?",
                         SPDX[name], [("NOTICE.txt", text_of(dest / "NOTICE.txt"))]))
        continue
    if name in TOOLCHAIN:
        title, files = TOOLCHAIN[name]
        for f in files:
            (dest / f).parent.mkdir(parents=True, exist_ok=True)
            shutil.copyfile(root / "scripts/shared/licenses" / name / f, dest / f)
        rows.append(f"  {name:<14} {title} of the toolchain: {', '.join(files)}")
        combined.append((title, "of the toolchain", SPDX[name],
                         [(f, text_of(dest / f)) for f in files]))
        continue
    if name == "implib":
        # tools/implib of this repo: the trampolines of the Linux audio stubs.
        dest.mkdir()
        shutil.copyfile(root / "tools/implib/LICENSE.txt", dest / "LICENSE.txt")
        rows.append(f"  {name:<14} tools/implib of libmpv-scripts: LICENSE.txt")
        at = re.search(r"at commit `([0-9a-f]+)`", (root / "tools/implib/README.md").read_text())
        combined.append(("Implib.so", f"commit {at.group(1)}" if at else "?", SPDX[name],
                         [("LICENSE.txt", text_of(dest / "LICENSE.txt"))]))
        continue
    pattern, pin, files = table(name)
    pattern = tree_name or pattern
    trees = sorted(p for p in src.glob(pattern) if p.is_dir())
    if len(trees) != 1:
        sys.exit(f"write_licenses: {len(trees)} source trees {src}/{pattern} for {name}")
    tree = trees[0]
    if files is None:
        files = sorted(p.name for p in tree.iterdir() if p.is_file() and USUAL.match(p.name))
    if not files:
        sys.exit(f"write_licenses: no license file in {tree}")
    for f in files:
        if not (tree / f).is_file():
            sys.exit(f"write_licenses: no {f} in {tree}")
        (dest / f).parent.mkdir(parents=True, exist_ok=True)
        shutil.copyfile(tree / f, dest / f)
    rows.append(f"  {name:<14} {tree.name}: {', '.join(files)}")
    combined.append((name, v(VERSION[name]), SPDX[name], [(f, text_of(dest / f)) for f in files]))
    found = [f"  {h}  {u}" + ("" if (h, u) in pinned else "  (not pinned)")
             for h, u in pins if re.search(pin, u)]
    sources += found or [f"  {name}: no source checked against scripts/shared/_sources.sha256"]

dest = out / "libmpv-scripts"
dest.mkdir()
for f in ("LICENSE", "LICENSE.LGPL-2.1", "NOTICE"):
    shutil.copyfile(root / f, dest / f)
rows.insert(0, "  libmpv-scripts the build scripts and the patches of this repo: LICENSE (BSD-3-Clause),"
               "\n                 NOTICE (its files under the LGPL, MIT and MPL-2.0), LICENSE.LGPL-2.1;"
               "\n                 what a patch changes in mpv or FFmpeg is under their license")
combined.insert(0, ("libmpv-scripts", f"commit {commit or '(unknown)'}",
                    "BSD-3-Clause, with files under LGPL-2.1-or-later, MIT and MPL-2.0 (NOTICE)",
                    [(f, text_of(dest / f)) for f in ("LICENSE", "LICENSE.LGPL-2.1", "NOTICE")]))

release, license = env("LIBMPV_RELEASE", "?"), env("LIBMPV_LICENSE", "?")
what = ("This build of libmpv is GPL, version 3 or later: an app that ships it\n"
        "must be distributed under the GPLv3 too, with its source." if gpl else
        "This build of libmpv is LGPL, version 3 or later (the LGPLv3 is a set of\n"
        "permissions on top of the GPLv3, so both texts are here). It lets an app\n"
        "link the library whatever its own license, on its conditions, among them:\n"
        "ship these texts, say that the app uses libmpv and that libmpv is under\n"
        "the LGPL, provide the source of this library (see Source below), and let\n"
        "the user replace it with one built from modified source. libmpv is a\n"
        "separate dynamic library or module on every platform. The texts are the terms.")
(out / "README.txt").write_text(f"""libmpv {release} for {target}: {license}

{what}

Components, and the license files of each one in the directory of its name:
{chr(10).join(rows)}

Source: https://github.com/ales-drnz/libmpv-scripts at commit {commit or "(unknown)"}
builds this library from the upstream sources below, pinned by SHA-256 (tarballs)
or commit (git tags) in scripts/shared/_sources.sha256, with the patches under
patches/ of that commit:
{chr(10).join(sources)}
""")

# THIRD_PARTY_LICENSES.txt: the texts above in one file, for an app to ship
# without reading the directories. The ids are SPDX; the texts are what
# applies.
rule = "=" * 78
parts = [f"""Licenses of libmpv {release} for {target}: {license}

{what}

Each component linked into this library follows: its name, version and SPDX
license id, then the full text of each of its license files. The ids are a
guide; the texts are the terms.
"""]
for name, version, spdx, texts in combined:
    parts.append(f"{rule}\n{name} {version}\nLicense: {spdx}\n{rule}\n")
    for f, body in texts:
        parts.append(f"--- {f} ---\n\n{body.rstrip()}\n")
(out / "THIRD_PARTY_LICENSES.txt").write_text("\n".join(parts))
print(f"Wrote {out} ({len(components) + 1} components)")

record = pathlib.Path(env("BUILD_RECORD") or out.parent / f"build_{target}.json")
if record.is_file():
    data = json.loads(record.read_text())
    # combined holds libmpv-scripts, then one entry per component, in order.
    names = [c.partition("=")[0] for c in components]
    data["components"] = {name: version
                          for name, (_, version, _, _) in zip(names, combined[1:])
                          if name not in TOOLCHAIN}
    record.write_text(json.dumps(data, indent=2) + "\n")
PY
}
