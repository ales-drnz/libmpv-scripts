# Copyright © 2026 & onwards, Alessandro Di Ronza <ales.drnz@gmail.com>.
# All rights reserved.
# Use of this source code is governed by BSD 3-Clause license that can be found in the LICENSE file.
# shellcheck shell=bash disable=SC2164  # pushd and popd run under the caller's set -e

# The libmpv.framework of macOS, iOS and tvOS: its signature, its files and its
# licenses. Sourced by _apple.sh. Do not run directly.

# ── Framework ────────────────────────────────────────────────────────────────
# apple_sign <Mach-O>: ad hoc signature after the last edit of the binary
# (strip, install_name_tool and bitcode_strip all invalidate the linker's).
# On Apple Silicon a broken-signature dylib SIGKILLs on dlopen; a consumer
# app re-signs on embed, direct host loads do not, and the later
# `codesign --deep` on the xcframework does NOT reliably re-sign this inner
# Mach-O. --identifier is MANDATORY: it must equal the Info.plist
# CFBundleIdentifier. Signed without it, the identifier defaults to
# `libmpv-<hash>`, and iOS installd rejects the device install
# (MismatchedBundleIDSigningIdentifier); Xcode keeps it when it re-signs.
apple_sign() {
  codesign -s - --force --identifier com.ales-drnz.libmpv "$1" 2>/dev/null
}

apple_write_modulemap() {
  cat > "$1" <<'EOF'
framework module mpv {
  umbrella header "client.h"
  export *
  module * { export * }
}
EOF
}

# apple_write_info_plist <file> <minimum version key> <version>.
# CFBundleExecutable must match the binary filename (`libmpv`, no extension):
# Apple validation tools reject mismatches.
apple_write_info_plist() {
  cat > "$1" <<EOF
<?xml version="1.0" encoding="UTF-8"?>
<!DOCTYPE plist PUBLIC "-//Apple//DTD PLIST 1.0//EN" "http://www.apple.com/DTDs/PropertyList-1.0.dtd">
<plist version="1.0"><dict>
<key>CFBundleExecutable</key><string>libmpv</string>
<key>CFBundleIdentifier</key><string>com.ales-drnz.libmpv</string>
<key>CFBundleName</key><string>libmpv</string>
<key>CFBundlePackageType</key><string>FMWK</string>
<key>CFBundleShortVersionString</key><string>${MPV_VERSION}</string>
<key>CFBundleVersion</key><string>1</string>
<key>$2</key><string>$3</string>
</dict></plist>
EOF
}

# Privacy manifest declaring the required-reason APIs libmpv uses internally
# (file timestamps via fstat for cache files; monotonic clock via
# clock_gettime for playback timing). Mandatory since May 2024 for any
# third-party SDK that touches these APIs.
apple_write_privacy_manifest() {
  cat > "$1" <<'EOF'
<?xml version="1.0" encoding="UTF-8"?>
<!DOCTYPE plist PUBLIC "-//Apple//DTD PLIST 1.0//EN" "http://www.apple.com/DTDs/PropertyList-1.0.dtd">
<plist version="1.0">
<dict>
  <key>NSPrivacyTracking</key>
  <false/>
  <key>NSPrivacyCollectedDataTypes</key>
  <array/>
  <key>NSPrivacyAccessedAPITypes</key>
  <array>
    <dict>
      <key>NSPrivacyAccessedAPIType</key>
      <string>NSPrivacyAccessedAPICategoryFileTimestamp</string>
      <key>NSPrivacyAccessedAPITypeReasons</key>
      <array><string>3B52.1</string></array>
    </dict>
    <dict>
      <key>NSPrivacyAccessedAPIType</key>
      <string>NSPrivacyAccessedAPICategorySystemBootTime</string>
      <key>NSPrivacyAccessedAPITypeReasons</key>
      <array><string>35F9.1</string></array>
    </dict>
  </array>
</dict>
</plist>
EOF
}

# apple_framework_files <headers> <framework dir> <resources dir> <minimum
# version key> <version>: what goes in a framework next to the binary. The
# copy of the headers is not masked: a framework without them is not one to
# publish (the tvOS package compiles against them).
apple_framework_files() {
  local headers="$1" fw="$2" res="$3"
  mkdir -p "$fw/Headers" "$fw/Modules" "$res"
  cp -r "$headers"/* "$fw/Headers/"
  apple_write_modulemap "$fw/Modules/module.modulemap"
  apple_write_info_plist "$res/Info.plist" "$4" "$5"
  apple_write_privacy_manifest "$res/PrivacyInfo.xcprivacy"
}

# apple_lipo <out> <dylib...>: one dylib of every arch given. cp -L follows
# the libmpv.dylib -> libmpv.<soversion>.dylib symlink of meson.
apple_lipo() {
  local out="$1"; shift
  if [[ $# -eq 1 ]]; then
    cp -L "$1" "$out"
  else
    lipo -create "$@" -output "$out"
  fi
}

# apple_xcframework <stage dir> <platform> <zip flags> <framework...>:
# builds/release/libmpv_<platform>.xcframework.zip, a single xcframework at its
# root, the layout a SwiftPM .binaryTarget(url:checksum:) expects.
apple_xcframework() {
  local stage="$1" platform="$2" flags="$3"; shift 3
  local xcfw="$stage/libmpv.xcframework" args=() fw
  rm -rf "$xcfw"
  for fw in "$@"; do args+=(-framework "$fw"); done
  xcodebuild -create-xcframework "${args[@]}" -output "$xcfw"
  codesign -s - --force --deep "$xcfw" 2>/dev/null || true
  ok "xcframework: $xcfw"

  # `zip -r` adds to an archive that is there, stale slices and all.
  local release_dir="$LIBMPV_SCRIPTS_ROOT/builds/release"
  local out="$release_dir/libmpv_$platform.xcframework.zip"
  mkdir -p "$release_dir"
  rm -f "$out"
  pushd "$stage" >/dev/null
  # shellcheck disable=SC2086
  zip $flags -r "$out" "libmpv.xcframework" >/dev/null
  popd >/dev/null
  ok "Output: $out"
}
