#!/usr/bin/env bash
# release_gate.sh <Build run id> <kit commit>: whether the libraries of that
# Build and that commit of mpv_audio_kit may be published together. They may
# when, on that same commit:
#
#   - the newest complete run of Check mpv_audio_kit on that Build is green:
#     the kit's tests on macOS and Windows, the app builds, the iOS
#     simulator and the Android emulators, on a Build started by a push to
#     release/rN. The Summary job of the check writes that verdict in its
#     check-result artifact, which this reads;
#   - the newest run of the kit's own CI is green;
#   - so is the newest run on that Build of each workflow of the kit for a
#     system the check does not run on: the tvOS simulator, the Tizen and
#     OpenHarmony emulators, and webOS under qemu. Each names its Build in
#     its title.
#
# libmpv-r24 was published after nine green checks that had run the native
# tests alone: green is not enough, the run has to be complete. And a green
# check of an earlier commit says nothing of the ones after it.
#
# There is no exception for a red whose cause is known, and no older green
# run covers a newer red one: run the failed jobs of that run again
# (gh run rerun <run> --failed), and it counts once it is green.
#
# Exit 0 and the runs that count, or exit 1 and what is missing. It only
# reads: it publishes nothing.
#
# Reads GH_TOKEN, or the login of gh, GITHUB_REPOSITORY
# (ales-drnz/libmpv-scripts by default) and KIT_REPO
# (ales-drnz/mpv_audio_kit by default).
#
#   .github/ci/release_gate.sh 42703687387 "$(git -C ../mpv_audio_kit rev-parse HEAD)"
set -euo pipefail

build="${1:-}" kit="${2:-}"
[[ "$build" =~ ^[0-9]+$ && "$kit" =~ ^[0-9a-f]{40}$ ]] ||
  { echo "usage: $0 <Build run id> <kit commit, all 40 characters>" >&2; exit 2; }
repo="${GITHUB_REPOSITORY:-ales-drnz/libmpv-scripts}"
kit_repo="${KIT_REPO:-ales-drnz/mpv_audio_kit}"
tmp="$(mktemp -d)"
trap 'rm -rf "$tmp"' EXIT
missing=0
lacks() { echo "$*" >&2; missing=1; }

# ── The complete check ──────────────────────────────────────────────────────

# Every check-result, newest first. A run whose failed jobs ran again has one
# for each attempt under the same name: the newest is the one that holds.
artifacts="$(gh api "repos/$repo/actions/artifacts?name=check-result&per_page=100" \
  --jq '[.artifacts[] | select(.expired | not)] | sort_by(.created_at) | reverse
        | .[] | "\(.id) \(.workflow_run.id)"')"
found='' others=''
while read -r artifact run; do
  [[ -n "$artifact" ]] || continue
  gh api "repos/$repo/actions/artifacts/$artifact/zip" > "$tmp/result.zip"
  result="$(unzip -p "$tmp/result.zip" check-result.json)"
  read -r of_build of_kit complete counts < <(jq -r \
    '"\(.build_run) \(.kit_sha // "unknown") \(.complete) \(.counts_for_release)"' <<<"$result")
  [[ "$of_build" == "$build" && "$complete" == true ]] || continue
  if [[ "$of_kit" != "$kit" ]]; then
    others+="  run $run, kit ${of_kit:0:8}"$'\n'
    continue
  fi
  found="$run"
  break
done <<<"$artifacts"

if [[ -z "$found" ]]; then
  lacks "No complete check of Build $build on the kit at ${kit:0:8}: run Check mpv_audio_kit with [full check], no other tag, and that commit as kit_ref."
  [[ -z "$others" ]] || printf 'Complete checks of that Build on other commits, which do not count:\n%s' "$others" >&2
else
  conclusion="$(gh api "repos/$repo/actions/runs/$found" --jq '.conclusion // .status')"
  if [[ "$counts" == true && "$conclusion" == success ]]; then
    echo "Complete check of Build $build on the kit at ${kit:0:8}: green, https://github.com/$repo/actions/runs/$found"
  else
    lacks "The newest complete check of Build $build on the kit at ${kit:0:8} does not count ($conclusion, $(jq -r '"green=\(.green) release_build=\(.release_build) never_started=\(.never_started // [] | length)"' <<<"$result")): run its failed jobs again, or the whole check when files never started. https://github.com/$repo/actions/runs/$found"
  fi
fi

# ── The CI of the kit ───────────────────────────────────────────────────────

ci="$(gh api "repos/$kit_repo/actions/workflows/ci.yml/runs?head_sha=$kit&per_page=100" \
  --jq '.workflow_runs | sort_by(.created_at) | last // empty | "\(.id) \(.conclusion // .status)"')"
if [[ -z "$ci" ]]; then
  lacks "The CI of the kit never ran at ${kit:0:8}."
elif [[ "${ci#* }" != success ]]; then
  lacks "The newest CI of the kit at ${kit:0:8} is not green (${ci#* }): https://github.com/$kit_repo/actions/runs/${ci%% *}"
else
  echo "CI of the kit at ${kit:0:8}: green, https://github.com/$kit_repo/actions/runs/${ci%% *}"
fi

# ── The other systems, in the kit ──────────────────────────────────────────

for workflow in tvos tizen-emulator webos-headless ohos-emulator; do
  last="$(gh api "repos/$kit_repo/actions/workflows/$workflow.yml/runs?head_sha=$kit&per_page=100" \
    --jq "[.workflow_runs[] | select(.display_title | test(\"Build $build\\\\b\"))]
          | sort_by(.created_at) | last // empty | \"\(.id) \(.conclusion // .status)\"")"
  if [[ -z "$last" ]]; then
    lacks "$workflow.yml of the kit never ran at ${kit:0:8} on Build $build: gh workflow run $workflow.yml -R $kit_repo --ref <branch at that commit> -f libmpv_scripts_run=$build"
  elif [[ "${last#* }" != success ]]; then
    lacks "The newest $workflow.yml of the kit at ${kit:0:8} on Build $build is not green (${last#* }): https://github.com/$kit_repo/actions/runs/${last%% *}"
  else
    echo "$workflow.yml of the kit at ${kit:0:8} on Build $build: green, https://github.com/$kit_repo/actions/runs/${last%% *}"
  fi
done

if ((missing)); then
  echo "Build $build and the kit at ${kit:0:8} must not be published." >&2
  exit 1
fi
