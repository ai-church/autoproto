#!/usr/bin/env bash
# Compare autoproto with upstream TDLib: the API layer (MTPROTO_LAYER in
# td/telegram/Version.h) and how many upstream commits are not merged yet.
#
# Reports only; it never merges or pushes. With --issue, when the layers
# differ, it opens one GitHub issue (label upstream-sync) or updates the open
# one. --issue needs gh with a token, and the repository in GH_REPO or
# GITHUB_REPOSITORY.
#
# Exit status: 0 checked (whether or not the layers differ); 2 error.

set -euo pipefail

issue=0
fetch=1
for arg in "$@"; do
  case "$arg" in
    --issue) issue=1 ;;
    --no-fetch) fetch=0 ;;
    -h|--help) echo "Usage: scripts/check-upstream.sh [--issue] [--no-fetch]"; exit 0 ;;
    *) echo "unknown argument: $arg" >&2; exit 2 ;;
  esac
done

cd "$(git rev-parse --show-toplevel)"

if [ "$fetch" = 1 ]; then
  if ! git remote get-url upstream >/dev/null 2>&1; then
    git remote add upstream https://github.com/tdlib/td.git
    git remote set-url --push upstream no_push
  fi
  # Commits and trees only; the few files read below are fetched on demand
  # when the clone is partial, and are already there otherwise.
  git fetch -q --filter=blob:none upstream master
fi

layer_of() {
  git show "$1:td/telegram/Version.h" | sed -n 's/.*MTPROTO_LAYER *= *\([0-9]*\).*/\1/p'
}

head=$(git rev-parse HEAD)
up=$(git rev-parse upstream/master)
ours=$(layer_of "$head")
theirs=$(layer_of "$up")
[ -n "$ours" ] && [ -n "$theirs" ] || { echo "cannot read MTPROTO_LAYER" >&2; exit 2; }
behind=$(git rev-list --count "$head..$up")
up_date=$(git log -1 --format=%cs "$up")

summary="autoproto is at layer $ours; upstream TDLib master (${up:0:12}, $up_date) is at layer $theirs; $behind upstream commits are not merged yet."
echo "$summary"
if [ -n "${GITHUB_STEP_SUMMARY:-}" ]; then
  echo "$summary" >> "$GITHUB_STEP_SUMMARY"
fi

if [ "$ours" = "$theirs" ]; then
  echo "The layers match; nothing to report."
  exit 0
fi
[ "$issue" = 1 ] || exit 0

repo=${GH_REPO:-${GITHUB_REPOSITORY:-}}
[ -n "$repo" ] || { echo "--issue needs GH_REPO or GITHUB_REPOSITORY" >&2; exit 2; }
label=upstream-sync
title="Upstream TDLib is at layer $theirs (autoproto: $ours)"
body=$(cat <<EOF
Upstream [TDLib](https://github.com/tdlib/td) master is at API layer **$theirs**; autoproto is at layer **$ours**.

| | commit | layer |
| --- | --- | --- |
| autoproto master | \`${head:0:12}\` | $ours |
| upstream master | [\`${up:0:12}\`](https://github.com/tdlib/td/commit/$up) ($up_date) | $theirs |

Upstream commits not merged yet: **$behind**.

To update, see "Keeping up with upstream" in the README:

\`\`\`bash
git switch -c merge-upstream-$theirs origin/master
scripts/merge-upstream.sh --dry-run   # report only
scripts/merge-upstream.sh             # merge, then resolve what it lists
\`\`\`

This issue is opened and updated by the weekly upstream check (\`.github/workflows/upstream-check.yml\`). It is updated in place while it stays open.
EOF
)

gh label create "$label" -R "$repo" --color c5def5 \
  --description "autoproto is behind upstream TDLib" >/dev/null 2>&1 || true
number=$(gh issue list -R "$repo" --label "$label" --state open --limit 1 \
  --json number --jq '.[0].number // empty')
if [ -z "$number" ]; then
  gh issue create -R "$repo" --title "$title" --label "$label" --body "$body"
else
  old_title=$(gh issue view "$number" -R "$repo" --json title --jq .title)
  gh issue edit "$number" -R "$repo" --title "$title" --body "$body" >/dev/null
  echo "updated issue #$number"
  if [ "$old_title" != "$title" ]; then
    # An edit notifies nobody; a comment does, when the layer moved.
    gh issue comment "$number" -R "$repo" --body "Upstream moved to layer $theirs ($behind commits behind)." >/dev/null
  fi
fi
