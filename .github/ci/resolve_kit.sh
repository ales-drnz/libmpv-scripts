#!/usr/bin/env bash
# resolve_kit.sh <branch, tag or commit>: the commit of mpv_audio_kit a run
# of Check mpv_audio_kit tests. Every job checks out this commit and not the
# branch: a push while the run is queued would otherwise give the jobs that
# start late another version than the first ones, under one green result.
#
# Prints kit_sha=<commit> for GITHUB_OUTPUT. Reads GH_TOKEN and KIT_REPO
# (ales-drnz/mpv_audio_kit by default).
set -euo pipefail

ref="${1:-}"
repo="${KIT_REPO:-ales-drnz/mpv_audio_kit}"
[[ -n "$ref" ]] || { echo "usage: $0 <branch, tag or commit>" >&2; exit 2; }
sha="$(gh api "repos/$repo/commits/$ref" --jq .sha)" || sha=''
if [[ ! "$sha" =~ ^[0-9a-f]{40}$ ]]; then
  echo "::error title=Kit::$ref is no branch, tag or commit of $repo." >&2
  exit 1
fi
echo "kit_sha=$sha"
