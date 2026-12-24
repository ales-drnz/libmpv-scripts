# Copyright © 2026 & onwards, Alessandro Di Ronza <ales.drnz@gmail.com>.
# All rights reserved.
# Use of this source code is governed by BSD 3-Clause license that can be found in the LICENSE file.
# shellcheck shell=bash disable=SC2164  # pushd and popd run under the caller's set -e

# PipeWire and PulseAudio for build_libmpv_linux.sh. Sourced after _helpers.sh
# and _versions.sh. Do not run directly. It reads BUILD_DIR, STUBS_DIR, CC, AR,
# CROSS_TRIPLE and JOBS.

# ── Audio client libraries as lazily loaded stubs ────────────────────────────
# libmpv must load on systems without PipeWire or PulseAudio, so neither is a
# DT_NEEDED: mpv links Implib.so stubs (tools/implib) that dlopen the real
# library on first use, and the Linux mpv patch checks it is there before
# that first use. The stubs ask the patch for the handle (--dlopen-callback),
# so there is one loader. mpv finds these through their own .pc files, which
# point at the stub archives and, for PipeWire, at headers of the pinned
# PIPEWIRE_VERSION built here (focal's libpipewire is too old for mpv).
#
# -DNDEBUG: the Implib.so asserts have no side effects (CHECK still aborts),
# and without them no build path (__FILE__) ends up in the library.
STUB_CFLAGS="-O2 -fPIC -DNDEBUG"

build_audio_stubs() {
  # Cache key: a change of PipeWire version or stub flags rebuilds the stubs.
  local key="pipewire $PIPEWIRE_VERSION, $STUB_CFLAGS"
  [[ -f "$STUBS_DIR/pkgconfig/libpipewire-0.3.pc" && \
     -f "$STUBS_DIR/pkgconfig/libpulse.pc" && \
     "$(cat "$STUBS_DIR/.key" 2>/dev/null)" == "$key" ]] && return
  log "Building PipeWire $PIPEWIRE_VERSION (headers and stub source)..."
  local sdk="$BUILD_DIR/pipewire-sdk"
  local dir="$BUILD_DIR/src/pipewire-$PIPEWIRE_VERSION"
  download_git "https://gitlab.freedesktop.org/pipewire/pipewire.git" "$dir" "$PIPEWIRE_VERSION"
  local bdir="$BUILD_DIR/build/pipewire"
  rm -rf "$bdir" "$sdk"
  # Plain flags: none of the LTO/visibility tuning belongs in a library that
  # only lends its headers and its exported symbol list. auto-features only
  # turns off the `auto` features; the ones listed after it default to
  # `enabled` in 0.3.57 (dbus among them, which would need libdbus).
  CFLAGS="-O2 -fPIC" CXXFLAGS="-O2 -fPIC" LDFLAGS="" \
    meson setup "$bdir" "$dir" --prefix="$sdk" --libdir=lib --buildtype=release \
      --auto-features=disabled '-Dsession-managers=[]' \
      -Djack-devel=false -Dlegacy-rtkit=false \
      -Dexamples=disabled -Dtests=disabled \
      -Dsystemd-user-service=disabled -Dpipewire-jack=disabled \
      -Dpipewire-v4l2=disabled -Dspa-plugins=disabled \
      -Daudiomixer=disabled -Daudioconvert=disabled \
      -Dbluez5-backend-hsp-native=disabled \
      -Dbluez5-backend-hfp-native=disabled \
      -Dbluez5-backend-ofono=disabled -Dbluez5-backend-hsphfpd=disabled \
      -Dcontrol=disabled -Daudiotestsrc=disabled -Dsupport=disabled \
      -Ddbus=disabled -Dvideoconvert=disabled -Dvideotestsrc=disabled \
      -Dvolume=disabled -Dflatpak=disabled
  ninja -C "$bdir" -j"$JOBS"
  ninja -C "$bdir" install

  mkdir -p "$STUBS_DIR/pkgconfig"
  local pulse_so="/usr/lib/$CROSS_TRIPLE/libpulse.so.0"
  [[ -f "$pulse_so" ]] || die "libpulse not found at $pulse_so (libpulse-dev missing?)"
  make_stub pipewire "$sdk/lib/libpipewire-0.3.so.0"
  make_stub pulse "$pulse_so"

  cat > "$STUBS_DIR/pkgconfig/libpipewire-0.3.pc" <<EOF
Name: libpipewire-0.3
Description: PipeWire client library, through a lazily loaded stub
Version: $PIPEWIRE_VERSION
Cflags: -I$sdk/include/pipewire-0.3 -I$sdk/include/spa-0.2 -D_REENTRANT
Libs: $STUBS_DIR/libpipewire-stub.a -ldl -lpthread
EOF
  cat > "$STUBS_DIR/pkgconfig/libpulse.pc" <<EOF
Name: libpulse
Description: PulseAudio client library, through a lazily loaded stub
Version: $(PKG_CONFIG_LIBDIR="/usr/lib/$CROSS_TRIPLE/pkgconfig:/usr/share/pkgconfig" pkg-config --modversion libpulse)
Cflags: -D_REENTRANT
Libs: $STUBS_DIR/libpulse-stub.a -ldl -lpthread
EOF
  printf '%s\n' "$key" > "$STUBS_DIR/.key"
  ok "Audio library stubs ✓"
}

# make_stub <name> <library.so>: $STUBS_DIR/lib<name>-stub.a, trampolines for
# every function <library.so> exports, loaded through mak_<name>_dlopen.
make_stub() {
  local name="$1" lib="$2" out="$STUBS_DIR/$1"
  rm -rf "$out"; mkdir -p "$out"
  python3 "$LIBMPV_SCRIPTS_ROOT/tools/implib/implib-gen.py" -q \
    --target "$CROSS_TRIPLE" --dlopen-callback "mak_${name}_dlopen" \
    --outdir "$out" "$lib"
  local f objs=()
  for f in "$out"/*.tramp.S "$out"/*.init.c; do
    "$CC" $STUB_CFLAGS -c "$f" -o "$f.o"
    objs+=("$f.o")
  done
  rm -f "$STUBS_DIR/lib${name}-stub.a"
  "$AR" rcs "$STUBS_DIR/lib${name}-stub.a" "${objs[@]}"
}
