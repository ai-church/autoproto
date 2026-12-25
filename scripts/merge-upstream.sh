#!/usr/bin/env bash
# Merge upstream TDLib into autoproto.
#
# Fetches tdlib/td master by URL, merges it into the current branch without
# committing, and settles what it can on its own:
#   - conflicts on paths in scripts/upstream-removed-paths.txt take the
#     deletion (autoproto removed them on purpose);
#   - new upstream files under those paths are dropped.
# Everything else that needs a person is listed at the end: content
# conflicts, files deleted on one side and changed on the other, and new
# upstream files in directories autoproto keeps.
#
# The merge is left uncommitted for a person to build, test and commit.
# With --dry-run it runs in a temporary worktree and only reports.
# It never commits, pushes, or opens anything.
#
# Exit status: 0 nothing to merge, or the merge needs no decision;
#              1 the merge needs decisions (listed); 2 usage or setup error.

set -euo pipefail

usage() {
  cat <<'EOF'
Usage: scripts/merge-upstream.sh [--dry-run] [--no-fetch] [--upstream REF] [--base REF]

  --dry-run       merge in a temporary worktree, report, and remove it;
                  the current checkout is not touched
  --no-fetch      do not fetch; use REF as it is
  --upstream REF  what to merge (default: refs/remotes/upstream/master, which the
                  fetch updates from https://github.com/tdlib/td master)
  --base REF      with --dry-run: the commit to merge into (default: HEAD)
EOF
}

dry_run=0
fetch=1
upstream_ref=refs/remotes/upstream/master
base_ref=HEAD
while [ $# -gt 0 ]; do
  case "$1" in
    --dry-run) dry_run=1 ;;
    --no-fetch) fetch=0 ;;
    --upstream) upstream_ref=${2:?--upstream needs a ref}; shift ;;
    --base) base_ref=${2:?--base needs a ref}; shift ;;
    -h|--help) usage; exit 0 ;;
    *) echo "unknown argument: $1" >&2; usage >&2; exit 2 ;;
  esac
  shift
done

repo=$(git rev-parse --show-toplevel)
cd "$repo"
list="$repo/scripts/upstream-removed-paths.txt"
[ -f "$list" ] || { echo "missing $list" >&2; exit 2; }

if [ "$base_ref" != HEAD ] && [ "$dry_run" = 0 ]; then
  echo "--base works only with --dry-run" >&2; exit 2
fi

# Fetch by URL, not through a remote: an "upstream" remote that someone added
# by hand may still have a push address, and the URL cannot point elsewhere.
if [ "$fetch" = 1 ]; then
  git fetch -q https://github.com/tdlib/td.git +refs/heads/master:refs/remotes/upstream/master
fi

up=$(git rev-parse --verify -q "$upstream_ref^{commit}") \
  || { echo "cannot resolve $upstream_ref" >&2; exit 2; }
base=$(git rev-parse --verify -q "$base_ref^{commit}") \
  || { echo "cannot resolve $base_ref" >&2; exit 2; }

layer_of() {
  git show "$1:td/telegram/Version.h" 2>/dev/null \
    | sed -n 's/.*MTPROTO_LAYER *= *\([0-9]*\).*/\1/p'
}

behind=$(git rev-list --count "$base..$up")
echo "autoproto: ${base:0:12}  layer $(layer_of "$base")"
echo "upstream:  ${up:0:12}  layer $(layer_of "$up")  ($upstream_ref)"
echo "upstream commits not merged yet: $behind"
if [ "$behind" = 0 ]; then
  echo "Nothing to merge."
  exit 0
fi
mb=$(git merge-base "$base" "$up")
echo "merge base: ${mb:0:12}"

# Reads paths on stdin; prints those on the removed list (mode "on") or
# those not on it (mode "off").
filter_list() {
  awk -v mode="$1" '
    NR == FNR {
      sub(/[ \t\r]+$/, "")
      if ($0 == "" || $0 ~ /^#/) next
      if ($0 ~ /\/$/) dirs[++nd] = $0; else files[$0] = 1
      next
    }
    {
      hit = ($0 in files)
      for (i = 1; !hit && i <= nd; i++)
        if (substr($0, 1, length(dirs[i])) == dirs[i]) hit = 1
      if ((mode == "on") == hit) print
    }' "$list" -
}

# Reads "file:#include ..." lines (git grep) after a list of tracked paths;
# prints "file  header" for each quoted include found nowhere in the tree:
# not next to the file, not under an include root, not a configured (.in)
# file, and not a header that the TL generators write into td/generate/auto.
missing_includes() {
  awk '
    NR == FNR { have[$0] = 1; next }
    {
      i = index($0, ":"); file = substr($0, 1, i - 1); rest = substr($0, i + 1)
      if (match(rest, /"[^"]+"/) == 0) next
      h = substr(rest, RSTART + 1, RLENGTH - 2)
      dir = file; sub(/[^\/]*$/, "", dir)
      if ((dir h) in have) next
      n = split(". tdutils tdactor tdnet tdtl tde2e tddb sqlite memprof benchmark test", roots, " ")
      for (r = 1; r <= n; r++) {
        p = (roots[r] == "." ? h : roots[r] "/" h)
        if ((p in have) || ((p ".in") in have)) next
      }
      if (h ~ /^td\/(telegram|mtproto)\/[a-z0-9_]+_api(_json)?\.(h|hpp)$/) next
      print file "  " h
    }' "$1" "$2"
}
include_re='^[[:space:]]*#[[:space:]]*include[[:space:]]*"'
src_globs=('*.h' '*.hpp' '*.cpp' '*.c' '*.mm')

if [ "$dry_run" = 1 ]; then
  work=$(mktemp -d "${TMPDIR:-/tmp}/merge-upstream.XXXXXX")
  cleanup() { git -C "$repo" worktree remove --force "$work" >/dev/null 2>&1 || true; rm -rf "$work"; }
  trap cleanup EXIT
  git worktree add -q --detach "$work" "$base"
else
  work=$repo
  if [ -n "$(git status --porcelain --untracked-files=no)" ]; then
    echo "the working tree has changes; commit or stash them first" >&2; exit 2
  fi
  branch=$(git symbolic-ref --short -q HEAD || true)
  case "$branch" in
    master|main) echo "on $branch: create a branch for the merge first" >&2; exit 2 ;;
  esac
fi
g() { git -C "$work" "$@"; }

echo
echo "Merging..."
g merge --no-ff --no-commit "$up" >/dev/null 2>&1 || true
if ! g rev-parse -q --verify MERGE_HEAD >/dev/null; then
  echo "git merge did not start; run it by hand to see why: git merge --no-commit $upstream_ref" >&2
  exit 2
fi

removed_conflicts=()
decide=()
# Unmerged paths with their two-letter state (see git help status).
while IFS= read -r line; do
  xy=${line:0:2}
  path=${line:3}
  case "$xy" in
    DD|AU|UA|DU|UD|AA|UU) ;;
    *) continue ;;
  esac
  if [ "$xy" != UU ] && [ "$xy" != AA ] && [ -n "$(printf '%s\n' "$path" | filter_list on)" ]; then
    g rm -q -f -- "$path" >/dev/null
    removed_conflicts+=("$path")
    continue
  fi
  case "$xy" in
    UU|AA) decide+=("content conflict:                  $path") ;;
    DU)    decide+=("deleted here, changed upstream:    $path") ;;
    UD)    decide+=("changed here, deleted upstream:    $path") ;;
    AU|UA) decide+=("added on one side in a rename ($xy): $path") ;;
    DD)    decide+=("deleted on both sides in a rename: $path") ;;
  esac
done < <(g status --porcelain=v1 --untracked-files=no)

# New upstream files since the merge base (renames count as new paths).
added=$(git diff --no-renames --name-only --diff-filter=A "$mb" "$up")
dropped=0
if [ -n "$added" ]; then
  while IFS= read -r path; do
    if g ls-files --error-unmatch -- "$path" >/dev/null 2>&1; then
      g rm -q -f -- "$path" >/dev/null
      dropped=$((dropped + 1))
    fi
  done < <(printf '%s\n' "$added" | filter_list on)
  while IFS= read -r path; do
    # A path the conflict loop already listed is not listed twice.
    case " ${decide[*]:-} " in *" $path "*) continue ;; esac
    if g ls-files --error-unmatch -- "$path" >/dev/null 2>&1; then
      decide+=("new upstream file, kept directory: $path")
    fi
  done < <(printf '%s\n' "$added" | filter_list off)
fi

# Files that merged cleanly can still use code autoproto removed. Without a
# build, the sign of it is an include of a header that is not in the tree.
# Only includes that the merge breaks are listed, not ones already
# unresolved before it (headers of other platforms, unbuilt benchmarks).
tmp_inc=$(mktemp -d "${TMPDIR:-/tmp}/merge-upstream-inc.XXXXXX")
git ls-tree -r --name-only "$base" > "$tmp_inc/base-files"
git grep -E "$include_re" "$base" -- "${src_globs[@]}" | sed "s/^$base://" > "$tmp_inc/base-inc" || true
missing_includes "$tmp_inc/base-files" "$tmp_inc/base-inc" | sort -u > "$tmp_inc/base-missing"
g ls-files | sort -u | while IFS= read -r f; do [ -e "$work/$f" ] && echo "$f"; done > "$tmp_inc/new-files"
g grep -E "$include_re" -- "${src_globs[@]}" > "$tmp_inc/new-inc" || true
missing_includes "$tmp_inc/new-files" "$tmp_inc/new-inc" | sort -u > "$tmp_inc/new-missing"
# Files still in conflict are left out: they are listed already, and their
# conflict markers hold both sides' includes. One line per file.
g diff --name-only --diff-filter=U | sort -u > "$tmp_inc/unmerged"
while IFS= read -r line; do
  decide+=("includes headers not in the tree:  $line")
done < <(comm -13 "$tmp_inc/base-missing" "$tmp_inc/new-missing" \
  | awk 'NR == FNR { skip[$0] = 1; next }
         !($1 in skip) { if (!($1 in h)) order[++n] = $1; h[$1] = h[$1] (h[$1] == "" ? "" : ", ") $2 }
         END { for (i = 1; i <= n; i++) print order[i] " (" h[order[i]] ")" }' "$tmp_inc/unmerged" -)
rm -rf "$tmp_inc"

echo
echo "Settled from the removed-paths list:"
echo "  conflicts resolved as deleted: ${#removed_conflicts[@]}"
echo "  new upstream files dropped:    $dropped"

left=$(g diff --name-only --diff-filter=U | wc -l)
echo
if [ "${#decide[@]}" = 0 ]; then
  echo "Nothing needs a decision."
else
  echo "Needs a person (${#decide[@]}):"
  printf '  %s\n' "${decide[@]}"
  echo
  echo "For each: resolve it, or, if autoproto does not need the file, delete it"
  echo "and add its path to scripts/upstream-removed-paths.txt. A new file in a"
  echo "kept directory is merged in as it is; it is only built if a CMakeLists.txt"
  echo "names it."
fi

echo
if [ "$dry_run" = 1 ]; then
  echo "Dry run: nothing was changed (still unmerged in the trial: $left)."
else
  echo "The merge is staged but not committed (still unmerged: $left)."
  echo "Then: build, run the tests, and commit the merge (git commit)."
fi

[ "${#decide[@]}" = 0 ] && exit 0 || exit 1
