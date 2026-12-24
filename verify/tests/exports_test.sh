#!/usr/bin/env bash
# Copyright © 2026 & onwards, Alessandro Di Ronza <ales.drnz@gmail.com>.
# All rights reserved.
# Use of this source code is governed by BSD 3-Clause license that can be found in the LICENSE file.

# Checks what the build scripts share after the link: the check of the
# exported symbols (assert_exports and its two readers, elf_assert_exports and
# nm_assert_exports, in scripts/shared/_elf.sh) on the output of fake tools,
# and the list of the licenses (write_library_licenses, _record.sh).
#
# Usage: bash verify/tests/exports_test.sh

set -uo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
TMP="$(mktemp -d)"
trap 'rm -rf "$TMP"' EXIT

fails=0
check() { if [[ "$1" == 0 ]]; then echo "ok   $2"; else echo "FAIL $2"; fails=$((fails + 1)); fi; }

# run <env...> -- <commands>: in a shell with the shared functions.
run() {
  local e=(); while [[ "$1" != -- ]]; do e+=("$1"); shift; done; shift
  env "${e[@]}" bash -c "set -euo pipefail
    source '$ROOT/scripts/shared/_helpers.sh'; source '$ROOT/scripts/shared/_versions.sh'
    source '$ROOT/scripts/shared/_audio_only.sh'; $1" > "$TMP/out" 2>&1
}
# Fake readelf and nm: $MPV functions named mpv_* and $OTHER others, with an
# undefined function, a local one and a variable that do not count.
cat > "$TMP/readelf" <<'E2'
#!/usr/bin/env bash
for ((i = 0; i < MPV; i++)); do echo "  1: 00 10 FUNC GLOBAL DEFAULT 12 mpv_$i"; done
for ((i = 0; i < OTHER; i++)); do echo "  1: 00 10 FUNC GLOBAL DEFAULT 12 av_$i"; done
echo "  1: 00 0 FUNC GLOBAL DEFAULT UND mpv_undefined"
echo "  1: 00 10 FUNC LOCAL DEFAULT 12 mpv_local"
echo "  1: 00 10 OBJECT GLOBAL DEFAULT 12 mpv_variable"
E2
cat > "$TMP/nm" <<'E2'
#!/usr/bin/env bash
for ((i = 0; i < MPV; i++)); do echo "00 T ${C}mpv_$i"; done
for ((i = 0; i < OTHER; i++)); do echo "00 T ${C}av_$i"; done
echo "00 D ${C}mpv_variable"
[[ -z "${NM_FAILS:-}" ]]
E2
chmod +x "$TMP/readelf" "$TMP/nm"

for kind in elf macho ndk; do
  case $kind in
    elf)   cmd="elf_assert_exports /x/lib.so '$TMP/readelf'"; c= ;;
    macho) cmd="nm_assert_exports /x/lib.so _ '$TMP/nm' -gU"; c=_ ;;
    ndk)   cmd="nm_assert_exports /x/lib.so '' '$TMP/nm' -D --defined-only"; c= ;;
  esac
  run C=$c MPV=54 OTHER=9 -- "$cmd" && grep -q 'Symbols: 63 total, 54 mpv_\* (lib.so)' "$TMP/out"
  check $? "$kind: 63 functions of which 54 mpv_* pass, and nothing else is counted"
  run C=$c MPV=54 OTHER=146 -- "$cmd"; check $? "$kind: 200 functions pass"
  ! run C=$c MPV=54 OTHER=147 -- "$cmd" && grep -q 'got 201: /x/lib.so' "$TMP/out"
  check $? "$kind: 201 functions stop the build"
  run C=$c VIS_HIDDEN=0 MPV=54 OTHER=9000 -- "$cmd"; check $? "$kind: with VIS_HIDDEN=0 every symbol may be out"
  ! run C=$c MPV=0 OTHER=9 -- "$cmd" && grep -q 'No mpv_\* symbol exported by /x/lib.so' "$TMP/out"
  check $? "$kind: no mpv_* function stops the build"
done
! run C= MPV=0 OTHER=0 NM_FAILS=1 -- "nm_assert_exports /x/lib.so '' '$TMP/nm'" && grep -q 'No mpv_\*' "$TMP/out"
check $? "a tool that cannot read the library stops the build"

lic='write_licenses() { echo "$@"; }; write_library_licenses linux-x86_64 /src mpv=mpv-a pipewire'
base='linux-x86_64 /src mpv=mpv-a ffmpeg openssl libplacebo libxml2 zlib bzip2 xz speexdsp pipewire'
run DISABLED_PATCHES= -- "$lic" && [[ "$(cat "$TMP/out")" == "$base libsmb2" ]]
check $? "licenses: what every library links, what this one adds, and libsmb2"
run DISABLED_PATCHES=libsmb2 LIBMPV_GPL=1 -- "$lic" && [[ "$(cat "$TMP/out")" == "$base rubberband" ]]
check $? "licenses: no libsmb2 with its patch off, rubberband in the GPL build"

if (( fails > 0 )); then echo "$fails check(s) failed"; exit 1; fi
echo "exports_test: ok"
