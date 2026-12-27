# shellcheck shell=bash
# Copyright © 2026 & onwards, Alessandro Di Ronza <ales.drnz@gmail.com>.
# All rights reserved.
# Use of this source code is governed by BSD 3-Clause license that can be found in the LICENSE file.
#
# Sourced: kit_content <commit> prints the fingerprint of a commit of the
# kit, the number scripts/ci/fingerprint.sh prints there: the SHA-256 of the
# mode, the content and the path of each file but the ones of the
# .github/not-tested.txt of that commit. A commit without that list, a tree
# too large for one answer or a call that fails gives a number of its own,
# equal to no other commit's. Needs kit_repo, and KIT_CONTENT_CACHE, a
# folder to keep the numbers in.
kit_content() {
  local commit="$1" dir="$KIT_CONTENT_CACHE" list tree
  if [[ ! -s "$dir/$commit" ]]; then
    list="$(gh api "repos/$kit_repo/contents/.github/not-tested.txt?ref=$commit" \
      -H 'Accept: application/vnd.github.raw' 2> /dev/null)" || list=''
    list="$(sed '/^#/d; /^$/d' <<<"$list")"
    tree="$(gh api "repos/$kit_repo/git/trees/$commit?recursive=1" \
      --jq 'if .truncated then empty else .tree[] | select(.type != "tree") | "\(.mode) \(.type) \(.sha)\t\(.path)" end' \
      2> /dev/null)" || tree=''
    if [[ -z "$list" || -z "$tree" ]]; then
      echo "alone-$commit"
      return
    fi
    awk 'NR == FNR { out[$0]; next }
      { path = substr($0, index($0, "\t") + 1)
        for (p in out) if (path == p || (p ~ /\/$/ && index(path, p) == 1)) next
        print }' <(echo "$list") <(echo "$tree") |
      LC_ALL=C sort | sha256sum | cut -d' ' -f1 > "$dir/$commit"
  fi
  cat "$dir/$commit"
}
