#!/usr/bin/env bash
# resolve_kit.sh <branch, tag or commit> [Flutter version]: the commit of mpv_audio_kit a run
# of Check mpv_audio_kit tests. Every job checks out this commit and not the
# branch: a push while the run is queued would otherwise give the jobs that
# start late another version than the first ones, under one green result.
#
# Also the Flutter of the run: the one given, else the one the kit pins at
# that commit (.github/flutter-version), so the check of a Build and the CI
# of the kit test the same one.
#
# Prints kit_sha=<commit> and flutter=<version> for GITHUB_OUTPUT. Reads GH_TOKEN and KIT_REPO
# (ales-drnz/mpv_audio_kit by default).
set -euo pipefail

ref="${1:-}"
repo="${KIT_REPO:-ales-drnz/mpv_audio_kit}"
[[ -n "$ref" ]] || { echo "usage: $0 <branch, tag or commit> [Flutter version]" >&2; exit 2; }
sha="$(gh api "repos/$repo/commits/$ref" --jq .sha)" || sha=''
if [[ ! "$sha" =~ ^[0-9a-f]{40}$ ]]; then
  echo "::error title=Kit::$ref is no branch, tag or commit of $repo." >&2
  exit 1
fi
flutter="${2:-}"
if [[ -z "$flutter" ]]; then
  flutter="$(gh api "repos/$repo/contents/.github/flutter-version?ref=$sha" \
    -H 'Accept: application/vnd.github.raw')" || flutter=''
  flutter="${flutter//[[:space:]]/}"
fi
if [[ ! "$flutter" =~ ^[0-9]+\.[0-9]+\.[0-9]+$ ]]; then
  echo "::error title=Flutter::no version for $ref ('$flutter'): give the flutter input." >&2
  exit 1
fi
echo "kit_sha=$sha"
echo "flutter=$flutter"
