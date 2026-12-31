#!/usr/bin/env bash
# release_gate.sh <Build run id> <kit commit>: whether the libraries of that
# Build and that commit of mpv_audio_kit may be published together. They may
# when:
#
#   - the Build is green, its Verify job by name: the checks may start before
#     it ends;
#   - every run on the libraries of the Build started after they were made: a
#     Build that runs again as a whole makes others under the same number;
#   - the newest complete run of Check mpv_audio_kit on that Build is green:
#     the kit's tests on macOS and Windows, the app builds, the iOS
#     simulator and the Android emulators, on a Build started by a push to
#     release/rN and on the Flutter the kit pins. The Summary job of the
#     check writes that verdict in its check-result artifact, which this
#     reads;
#   - the newest complete run of the kit's own CI with the libraries of that
#     Build is green, and so is the newest run on the commit itself, with the
#     same versions of the dependencies;
#   - so is the newest run on that Build of each workflow of the kit for a
#     system the check does not run on: the tvOS simulator, the Tizen and
#     OpenHarmony emulators, and webOS under qemu. Each names its Build in
#     its title;
#   - Checks is green here on the commit of the Build: the Build itself runs
#     the native tests with AddressSanitizer alone, not under memcheck nor
#     with UndefinedBehaviorSanitizer;
#   - every case of the kit did on every platform what the kit says it does:
#     its test/case_platforms.tsv names the platforms and expected_skips.tsv
#     the skips, and each platform leaves a cases-<platform> artifact in the
#     runs above. case_table.py prints the table and says what it refuses. A
#     commit of the kit without case_platforms.tsv has no table, and one that
#     requires less than main of the kit is refused;
#   - every red of those runs, the Build among them, is explained in the
#     register of reds, which release_checks.py writes: the ones of an
#     earlier attempt, of an older run on the same content, of a partial
#     check of that Build and of the repeated tests (repeat.yml) too.
#     libmpv-r30 and the kit 0.9.5 went out with a defect that a test had
#     shown and a second try had hidden.
#
# A run counts for every commit of the kit with the same content, the files
# of .github/not-tested.txt there (documents and images) left out. What the
# others read did not change, so there is nothing to run again; the run on
# the commit itself covers the documents. A run older than a week does not
# count: the images of the runners move.
#
# libmpv-r24 was published after nine green checks that had run the native
# tests alone: green is not enough, the run has to be complete.
#
# There is no exception for a red whose cause is known, and no older green
# run covers a newer red one: run the failed jobs of that run again
# (gh run rerun <run> --failed), and it counts once it is green.
#
# Exit 0 and the runs that count; 1 and what is missing; 3 when all that is
# missing still runs; 2 for a wrong call. It only reads.
#
# Reads GH_TOKEN, or the login of gh, GITHUB_REPOSITORY
# (ales-drnz/libmpv-scripts by default), KIT_REPO (ales-drnz/mpv_audio_kit by
# default), RELEASE_REDS (the register, ~/.local/state/mak-release/reds.tsv)
# and RELEASE_MAX_DAYS (7).
#
#   .github/ci/release_gate.sh 42703687387 "$(git -C ../mpv_audio_kit rev-parse HEAD)"
set -euo pipefail

build="${1:-}" kit="${2:-}"
[[ "$build" =~ ^[0-9]+$ && "$kit" =~ ^[0-9a-f]{40}$ ]] ||
  { echo "usage: $0 <Build run id> <kit commit, all 40 characters>" >&2; exit 2; }
repo="${GITHUB_REPOSITORY:-ales-drnz/libmpv-scripts}"
kit_repo="${KIT_REPO:-ales-drnz/mpv_audio_kit}"
reds="${RELEASE_REDS:-${XDG_STATE_HOME:-$HOME/.local/state}/mak-release/reds.tsv}"
max_days="${RELEASE_MAX_DAYS:-7}"
# shellcheck source=kit_content.sh
source "$(dirname "${BASH_SOURCE[0]}")/kit_content.sh"
tmp="$(mktemp -d)"
trap 'rm -rf "$tmp"' EXIT
KIT_CONTENT_CACHE="$tmp/content"
mkdir "$KIT_CONTENT_CACHE"
missing=0 running=0
lacks() { echo "$*" >&2; missing=1; }
# The same for a run that has not ended: it may still turn green.
waits() { echo "$*" >&2; running=1; }

# over <what> <state> <url>: whether that run ended green; says it when not.
over() {
  case "$2" in
    success) ;;
    queued | in_progress | waiting | pending | requested) waits "$1 still runs ($2): $3"; return 1 ;;
    *) lacks "$1 is not green ($2): $3"; return 1 ;;
  esac
}

# verdict <what> <repository> <run id>: says whether that run counts, and
# puts it with the ones whose reds are looked at. One line for each kind of
# answer, which release.sh of the kit reads.
counted=()
verdict() {
  local what="$1" of="$2" run="$3" line state at age url head note=''
  # The age in seconds comes from jq: date -d is GNU's alone.
  line="$(gh api "repos/$of/actions/runs/$run" \
    --jq '"\(.conclusion // .status) \(.created_at) \(now - (.created_at | fromdateiso8601) | floor) \(.head_sha)"')"
  read -r state at age head <<<"$line"
  url="https://github.com/$of/actions/runs/$run"
  counted+=("$of $run")
  [[ "${4:-}" ]] && head="$4"
  [[ "$of" == "$kit_repo" || "${4:-}" ]] && [[ "$head" != "$kit" ]] && note=" (run at ${head:0:8}, the same content)"
  over "$what" "$state" "$url" || return 0
  if ((age > max_days * 86400)); then
    lacks "$what is of ${at%T*}, more than $max_days days ago: run it again. $url"
    return
  fi
  echo "$what: green$note, $url"
}

# ── The Build ───────────────────────────────────────────────────────────────

# Of any age: what must be recent are the checks on its libraries.
line="$(gh api "repos/$repo/actions/runs/$build" --jq '"\(.conclusion // .status) \(.head_sha)"')"
read -r state source_sha <<<"$line"
counted+=("$repo $build")
url="https://github.com/$repo/actions/runs/$build"
if over "Build $build" "$state" "$url"; then
  verified="$(gh api "repos/$repo/actions/runs/$build/jobs?filter=latest&per_page=100" \
    --jq '[.jobs[] | select(.name == "Verify") | .conclusion] | last // "missing"')"
  if [[ "$verified" == success ]]; then
    echo "Build $build: green, $url"
  else
    lacks "Verify of Build $build is not green ($verified): $url"
  fi
fi
libs_at="$(gh api "repos/$repo/actions/runs/$build/artifacts?name=libmpv-release&per_page=100" \
  --jq '[.artifacts[] | select(.name == "libmpv-release" and (.expired | not)) | .created_at] | max // empty')"
[[ -n "$libs_at" ]] || lacks "Build $build has no libmpv-release: $url"

# on_libs <what> <repository> <run id>: refuses a run on older libraries.
on_libs() {
  local made
  made="$(gh api "repos/$2/actions/runs/$3" --jq .created_at)"
  [[ ! "$made" < "$libs_at" ]] ||
    lacks "$1 started before the libraries of Build $build were made ($libs_at): run it again. https://github.com/$2/actions/runs/$3"
}

content="$(kit_content "$kit")"
same() { [[ "$1" == "$kit" || "$(kit_content "$1")" == "$content" ]]; }

# ── The complete check ──────────────────────────────────────────────────────

# Every check-result, by run and then by attempt, newest first: a run whose
# failed jobs ran again has one for each attempt under the same name.
artifacts="$(gh api "repos/$repo/actions/artifacts?name=check-result&per_page=100" \
  --jq '[.artifacts[] | select(.expired | not)] | sort_by([.workflow_run.id, .created_at]) | reverse
        | .[] | "\(.id) \(.workflow_run.id)"')"
found='' others='' older=()
while read -r artifact run; do
  [[ -n "$artifact" ]] || continue
  gh api "repos/$repo/actions/artifacts/$artifact/zip" > "$tmp/result.zip"
  result="$(unzip -p "$tmp/result.zip" check-result.json)"
  read -r of_build of_kit complete counts of_flutter < <(jq -r \
    '"\(.build_run) \(.kit_sha // "unknown") \(.complete) \(.counts_for_release) \(.flutter // "unknown")"' <<<"$result")
  [[ "$of_build" == "$build" ]] || continue
  if [[ "$complete" != true ]]; then
    # It does not count, but its reds do.
    if [[ "$of_kit" != unknown ]] && same "$of_kit"; then older+=("$repo $run"); fi
    continue
  fi
  if [[ "$of_kit" == unknown ]] || ! same "$of_kit"; then
    others+="  run $run, kit ${of_kit:0:8}"$'\n'
    continue
  fi
  if [[ -n "$found" ]]; then
    [[ "$run" == "$found" ]] || older+=("$repo $run")
    continue
  fi
  found="$run" found_kit="$of_kit" found_counts="$counts" found_flutter="$of_flutter" found_result="$result"
done <<<"$artifacts"

check="Complete check of Build $build on the kit at ${kit:0:8}"
if [[ -z "$found" ]]; then
  lacks "No complete check of Build $build on the kit at ${kit:0:8}: run Check mpv_audio_kit with [full check], no other tag, and that commit as kit_ref."
  [[ -z "$others" ]] || printf 'Complete checks of that Build on other contents of the kit, which do not count:\n%s' "$others" >&2
else
  flutter="$(gh api "repos/$kit_repo/contents/.github/flutter-version?ref=$kit" -H 'Accept: application/vnd.github.raw')"
  flutter="${flutter//[[:space:]]/}"
  state="$(gh api "repos/$repo/actions/runs/$found" --jq '.conclusion // .status')"
  if [[ "$state" == success && "$found_counts" != true ]]; then
    lacks "$check does not count ($(jq -r '"green=\(.green) release_build=\(.release_build) never_started=\(.never_started // [] | length)"' <<<"$found_result")): run its failed jobs again, or the whole check when files never started. https://github.com/$repo/actions/runs/$found"
  elif [[ "$state" == success && "$found_flutter" != "$flutter" ]]; then
    lacks "$check ran on Flutter $found_flutter, and the kit pins $flutter: run it without the flutter input. https://github.com/$repo/actions/runs/$found"
  else
    verdict "$check" "$repo" "$found" "$found_kit"
    on_libs "$check" "$repo" "$found"
  fi
fi

# ── The CI of the kit ───────────────────────────────────────────────────────

# The name of the artifact with the versions a run resolved.
lock_of() {
  gh api "repos/$kit_repo/actions/runs/$1/artifacts?per_page=100" \
    --jq '[.artifacts[] | select(.name | startswith("ci-lock-"))] | sort_by(.created_at) | last | .name // empty'
}
by_us='select(.event == "push" or .event == "workflow_dispatch")'
own="$(gh api "repos/$kit_repo/actions/workflows/ci.yml/runs?head_sha=$kit&per_page=100" \
  --jq "[.workflow_runs[] | $by_us] | sort_by(.id) | last // empty | .id")"
# The complete ones on this content and this Build, newest first: the kit's
# changes_gate.sh names their artifact.
name="ci-complete-${content:0:20}-$build" complete=()
while read -r run; do
  [[ -n "$run" ]] || continue
  event="$(gh api "repos/$kit_repo/actions/runs/$run" --jq .event)"
  [[ "$event" != push && "$event" != workflow_dispatch ]] || complete+=("$run")
done < <(gh api "repos/$kit_repo/actions/artifacts?name=$name&per_page=100" \
  --jq '[.artifacts[] | select(.expired | not) | .workflow_run.id] | unique | reverse | .[]')
if [[ -z "$own" ]]; then
  lacks "The CI of the kit never ran at ${kit:0:8}: gh workflow run ci.yml -R $kit_repo --ref <branch at that commit> -f libmpv_scripts_run=$build -f scope=auto"
else
  verdict "CI of the kit at ${kit:0:8}" "$kit_repo" "$own"
fi
if [[ ${#complete[@]} -eq 0 ]]; then
  lacks "No complete CI of the kit on the content of ${kit:0:8} with the libraries of Build $build: gh workflow run ci.yml -R $kit_repo --ref <branch at that commit> -f libmpv_scripts_run=$build"
else
  what="Complete CI of the kit on Build $build"
  on_libs "$what" "$kit_repo" "${complete[0]}"
fi
if [[ ${#complete[@]} -gt 0 && "${complete[0]}" != "$own" ]]; then
  verdict "$what" "$kit_repo" "${complete[0]}"
  if [[ -n "$own" ]]; then
    here="$(lock_of "$own")" there="$(lock_of "${complete[0]}")"
    [[ -n "$here" && "$here" == "$there" ]] ||
      lacks "The CI at ${kit:0:8} resolved other dependencies (${here:-none named}) than the complete one (${there:-none named}): run the complete CI again."
  fi
fi
for run in "${complete[@]:1}"; do older+=("$kit_repo $run"); done

# ── The other systems, in the kit ──────────────────────────────────────────

for workflow in tvos tizen-emulator webos-headless ohos-emulator; do
  first=''
  while read -r run head; do
    [[ -n "$run" ]] && same "$head" || continue
    if [[ -z "$first" ]]; then first="$run"; else older+=("$kit_repo $run"); fi
  done < <(gh api "repos/$kit_repo/actions/workflows/$workflow.yml/runs?event=workflow_dispatch&per_page=100" \
    --jq "[.workflow_runs[] | select(.display_title | test(\"Build $build\\\\b\"))]
          | sort_by(.id) | reverse | .[] | \"\(.id) \(.head_sha)\"")
  if [[ -z "$first" ]]; then
    lacks "$workflow.yml of the kit never ran at ${kit:0:8} on Build $build: gh workflow run $workflow.yml -R $kit_repo --ref <branch at that commit> -f libmpv_scripts_run=$build"
  else
    what="$workflow.yml of the kit at ${kit:0:8} on Build $build"
    verdict "$what" "$kit_repo" "$first"
    on_libs "$what" "$kit_repo" "$first"
  fi
done

# ── The checks of this repository ──────────────────────────────────────────

checks="$(gh api "repos/$repo/actions/workflows/checks.yml/runs?head_sha=$source_sha&per_page=100" \
  --jq "[.workflow_runs[] | $by_us] | sort_by(.id) | last // empty | .id")"
if [[ -z "$checks" ]]; then
  lacks "Checks never ran at ${source_sha:0:8}, the commit of Build $build: push it to a wip/ branch, or gh workflow run checks.yml -R $repo --ref <branch at that commit>"
else
  verdict "Checks at ${source_sha:0:8}" "$repo" "$checks"
fi

# ── The cases of the kit by platform ───────────────────────────────────────

# kit_list <name> <commit or branch> <file>: a list of test/ in the kit. 1
# and an empty file when it does not have it; no answer ends the gate.
kit_list() {
  gh api "repos/$kit_repo/contents/test/$1?ref=$2" -H 'Accept: application/vnd.github.raw' > "$3" 2> "$tmp/said" && return
  grep -q 'HTTP 404' "$tmp/said" && { : > "$3"; return 1; }
  cat "$tmp/said" >&2
  exit 1
}

# The cases-<platform>.json and skips-<part>.json of a run that counts, for
# case_table.py, and in kits the commits with this content they are of. The newest of a name comes
# last: a job that ran again leaves another.
cases_of() {
  local of="$1" run="$2" list id name of_kit
  list="$(gh api --paginate "repos/$of/actions/runs/$run/artifacts?per_page=100" \
    --jq '.artifacts[] | select(.expired | not) | select(.name | test("^(cases|skips)-"))
          | "\(.created_at) \(.id) \(.name)"' | sort)"
  mkdir "$tmp/cases/$run"
  while read -r _ id name; do
    [[ -n "$id" ]] || continue
    gh api "repos/$of/actions/artifacts/$id/zip" > "$tmp/cases.zip"
    unzip -p "$tmp/cases.zip" "$name.json" > "$tmp/cases/$run/$name.json" || true
    of_kit="$(jq -r .kit "$tmp/cases/$run/$name.json" 2> /dev/null || true)"
    if [[ "$of_kit" =~ ^[0-9a-f]{40}$ ]] && same "$of_kit"; then kits+=("$of_kit"); fi
  done <<<"$list"
}

required_in() { awk -F '[ ]*\t[ ]*' '!/^#/ && $2 == "required" { print $1 }' "$1" | sort; }

has_platforms=1
kit_list case_platforms.tsv "$kit" "$tmp/case_platforms.tsv" || has_platforms=0
# What main requires stays required: a platform leaves the list, or goes on
# trial, in a commit of its own on main, not in the one to release.
kit_list case_platforms.tsv main "$tmp/main_platforms.tsv" || true
while read -r platform; do
  [[ -z "$platform" ]] || lacks "$platform is required on main of the kit, and not at ${kit:0:8}: test/case_platforms.tsv."
done < <(comm -23 <(required_in "$tmp/main_platforms.tsv") <(required_in "$tmp/case_platforms.tsv"))

if ((!has_platforms)); then
  echo "The kit at ${kit:0:8} has no test/case_platforms.tsv: no table of its cases."
elif ! kit_list expected_skips.tsv "$kit" "$tmp/expected_skips.tsv"; then
  lacks "The kit at ${kit:0:8} has test/case_platforms.tsv and no test/expected_skips.tsv."
else
  mkdir "$tmp/cases"
  kits=("$kit")
  while read -r of run; do cases_of "$of" "$run"; done < <(printf '%s\n' "${counted[@]}" | sort -u)
  got=0
  python3 -B "$(dirname "${BASH_SOURCE[0]}")/case_table.py" "$tmp/case_platforms.tsv" "$tmp/expected_skips.tsv" \
    "$tmp/cases" "$build" "${kits[@]}" || got=$?
  # 3: files of platforms alone, which a run that goes on may still leave.
  if ((got == 3 && running)); then :; elif ((got)); then missing=1; fi
fi

# ── The reds on the way ────────────────────────────────────────────────────

repeated="$(gh api "repos/$kit_repo/actions/workflows/repeat.yml/runs?per_page=100" \
  --jq '.workflow_runs[] | "\(.id) \(.head_sha)"')"
while read -r run head; do
  [[ -n "$run" ]] && same "$head" && older+=("$kit_repo $run")
done <<<"$repeated"

# Every job that failed in an attempt of a run that counts, or in an older
# run on the same content. One that reached its time limit ends as cancelled,
# like one that a newer run stopped: its annotation tells them apart. The analysis on the Flutter of the day only tells
# what is coming, and never fails its run.
while read -r of run; do
  [[ -n "$run" ]] || continue
  # In a variable: a call that fails inside <(...) reads as no job at all.
  jobs="$(gh api --paginate "repos/$of/actions/runs/$run/jobs?filter=all&per_page=100" \
    --jq '.jobs[] | select(.conclusion == "failure" or .conclusion == "timed_out" or .conclusion == "cancelled")
          | select(.name | test("Flutter latest") | not) | "\(.id)\t\(.run_attempt)\t\(.conclusion)\t\(.name)"')"
  while IFS=$'\t' read -r job attempt how what; do
    [[ -n "$job" ]] || continue
    if [[ "$how" == cancelled ]]; then
      said="$(gh api "repos/$of/check-runs/$job/annotations" --jq '.[].message')"
      [[ "$said" == *"exceeded the maximum execution time"* ]] || continue
    fi
    why="$(awk -F'\t' -v job="$job" '$1 == job { print $2 ": " $3; exit }' "$reds" 2> /dev/null || true)"
    if [[ -n "$why" ]]; then
      echo "Red before, explained: $what, attempt $attempt of run $run: $why"
    else
      lacks "Red before, not explained: $what, attempt $attempt of https://github.com/$of/actions/runs/$run/job/$job. Read it, then: .github/ci/release_checks.py --explain $job \"<why>\""
    fi
  done <<<"$jobs"
done < <(printf '%s\n' "${counted[@]+"${counted[@]}"}" "${older[@]+"${older[@]}"}" | sort -u)

if ((missing)); then
  echo "Build $build and the kit at ${kit:0:8} must not be published." >&2
  exit 1
fi
if ((running)); then
  echo "Build $build and the kit at ${kit:0:8}: not yet." >&2
  exit 3
fi
