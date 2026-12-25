#!/usr/bin/env bash
# Compare autoproto with upstream TDLib: the API layer (MTPROTO_LAYER in
# td/telegram/Version.h) and how many upstream commits are not merged yet.
#
# Reports only; it never merges, commits or pushes. With --issue, when the
# layers differ, it opens one GitHub issue (label upstream-sync) or updates
# the open one; that needs gh with a token, and the repository in GH_REPO or
# GITHUB_REPOSITORY.
#
# Exit status: 0 checked (whether or not the layers differ); 2 error.

set -euo pipefail

usage() {
  cat <<'EOF'
Usage: scripts/check-upstream.sh [--issue] [--print-issue] [--no-fetch] [--layer N]

  --issue        when the layers differ, open or update the upstream-sync issue
  --print-issue  print the issue's title and text instead of calling gh
  --no-fetch     do not fetch; use refs/remotes/upstream/master as it is
  --layer N      take N as autoproto's layer instead of reading it (for tests)
EOF
}

issue=0
print_issue=0
fetch=1
layer_override=
while [ $# -gt 0 ]; do
  case "$1" in
    --issue) issue=1 ;;
    --print-issue) print_issue=1 ;;
    --no-fetch) fetch=0 ;;
    --layer) layer_override=${2:?--layer needs a number}; shift ;;
    -h|--help) usage; exit 0 ;;
    *) echo "unknown argument: $1" >&2; usage >&2; exit 2 ;;
  esac
  shift
done

cd "$(git rev-parse --show-toplevel)"

# Fetch by URL, not through a remote (which may have a push address).
if [ "$fetch" = 1 ]; then
  git fetch -q https://github.com/tdlib/td.git +refs/heads/master:refs/remotes/upstream/master
fi

layer_of() {
  git show "$1:td/telegram/Version.h" | sed -n 's/.*MTPROTO_LAYER *= *\([0-9]*\).*/\1/p'
}

head=$(git rev-parse HEAD)
up=$(git rev-parse --verify -q refs/remotes/upstream/master) \
  || { echo "refs/remotes/upstream/master is missing; run without --no-fetch" >&2; exit 2; }
ours=${layer_override:-$(layer_of "$head")}
theirs=$(layer_of "$up")
[ -n "$ours" ] && [ -n "$theirs" ] || { echo "cannot read MTPROTO_LAYER" >&2; exit 2; }
behind=$(git rev-list --count "$head..$up")
up_date=$(git log -1 --format=%cs "$up")
today=$(date -u +%F)

summary="autoproto is at layer $ours; upstream TDLib master (${up:0:12}, $up_date) is at layer $theirs; $behind upstream commits are not merged yet."
echo "$summary"
if [ -n "${GITHUB_STEP_SUMMARY:-}" ]; then
  echo "$summary" >> "$GITHUB_STEP_SUMMARY"
fi

if [ "$ours" = "$theirs" ]; then
  echo "The layers match; nothing to report."
  exit 0
fi
[ "$issue" = 1 ] || [ "$print_issue" = 1 ] || exit 0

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

Last checked: $today. The weekly Upstream check (\`.github/workflows/upstream-check.yml\`) updates this issue in place while it is open. If this date is more than a week old, the check has stopped; see the README.
EOF
)

if [ "$print_issue" = 1 ]; then
  printf 'Title: %s\n\n%s\n' "$title" "$body"
  exit 0
fi

repo=${GH_REPO:-${GITHUB_REPOSITORY:-}}
[ -n "$repo" ] || { echo "--issue needs GH_REPO or GITHUB_REPOSITORY" >&2; exit 2; }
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
    # An edit notifies nobody; a comment does, when a layer moved.
    gh issue comment "$number" -R "$repo" \
      --body "Now: upstream at layer $theirs, autoproto at $ours, $behind upstream commits behind." >/dev/null
  fi
fi
