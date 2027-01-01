#!/bin/bash
# Rebuilds personal/all-in, Wes's own firmware with everything he is working on: tdrive (Multi IO and
# TDrive), with the branches in BRANCHES merged in, then personal/tools (this script, the personal
# build's settings and CI steps, the rerere cache).
#
#   tools/personal/rebuild-all-in.sh              rebuild from origin's branches, test, leave it local
#   tools/personal/rebuild-all-in.sh --push       the same, then force-push personal/all-in
#   tools/personal/rebuild-all-in.sh --save-cache copy this clone's rerere resolutions into personal/tools
#
# Merges, never rebases, so a feature branch can move and the next rebuild picks it up. Conflicts
# that rerere has seen resolve themselves (the cache in tools/personal/rr-cache seeds .git/rr-cache).
# The generated C64 headers (TRMenuFiles/ROMs/*.h, Menu_Regs.i) never need resolving: they are
# rebuilt from the merged sources at the end. A new conflict stops the run: resolve it, git add,
# git commit, run the script again (rerere replays what you did), then --save-cache.
set -euo pipefail
shopt -s inherit_errexit   # so a failing step inside $(...) stops the run too
cd "$(git rev-parse --show-toplevel)"

BASE=tdrive
# name@from: take only the branch's commits after origin/<from> (a branch made on upstream, not on
# tdrive), rebased onto tdrive in a local tmp/ branch
BRANCHES=(feat/lightpen-dma firmware/teensycpu-on-tdrive feat/tr-sidecar@main personal/tools)
# TRCustomBasicCommands needs KickAssembler; leave it out where that can't be fetched
SKIP_C64=${SKIP_C64:-}

GENERATED='TRMenuFiles/ROMs/.*\.h$|Menu_Regs\.i$'
CACHE=tools/personal/rr-cache

save_cache() {
  local tmp; tmp=$(mktemp -d)
  git worktree add -q "$tmp" personal/tools
  mkdir -p "$tmp/$CACHE"
  for d in .git/rr-cache/*/; do
    [ -f "$d/postimage" ] || continue
    # skip the generated headers' entries: they are big and never needed
    head -c 200 "$d/preimage" | grep -qE '_PRG_H|_BIN_H|^ *;' && continue
    cp -r "$d" "$tmp/$CACHE/"
  done
  git -C "$tmp" add "$CACHE"
  git -C "$tmp" diff --cached --quiet || git -C "$tmp" commit -q -m "tools: the rerere cache for personal/all-in"
  git worktree remove "$tmp"
  echo "Saved. Push personal/tools to keep it."
}

if [ "${1:-}" = "--save-cache" ]; then save_cache; exit 0; fi

git diff --quiet && git diff --cached --quiet || { echo "The working tree has changes: commit or stash them first." >&2; exit 1; }
git config rerere.enabled true
git config rerere.autoupdate true
git fetch -q origin

mkdir -p .git/rr-cache
seed=$(mktemp -d)
if git cat-file -e "origin/personal/tools:$CACHE" 2>/dev/null; then
  git archive "origin/personal/tools" "$CACHE" | tar -x -C "$seed"
  cp -rn "$seed/$CACHE/." .git/rr-cache/
fi

# A branch that still carries an older copy of tdrive (tdrive was rebased or force-pushed since the
# branch was made: some of its commits are already in tdrive under other hashes) goes in as one
# squashed commit in a local tmp/ branch: its net change since it forked off tdrive's history (git's
# fork point, from this clone's record of where origin/tdrive has been), applied onto tdrive with
# --3way, so rerere can replay earlier resolutions. Replaying its commits one by one over tdrive's
# own changes conflicts at each step, and merging it as it is would bring the old tdrive commits in a
# second time. A tmp/ branch made from the same branch and tdrive commits is reused. The branch on
# origin is left as it is.
fix_generated_and_count() {
  for f in $(git diff --name-only --diff-filter=U | grep -E "$GENERATED" || true); do
    git checkout --ours -- "$f" 2>/dev/null || git show "HEAD:$f" > "$f"; git add "$f"
  done
  if git diff --name-only --diff-filter=U | grep -q '^tools/lib/c64-projects.test.mjs$'; then
    n=$(node -e "console.log(require('./tools/c64-projects.json').projects.length)")
    python3 - "$n" <<'PY'
import re, sys
p = 'tools/lib/c64-projects.test.mjs'; s = open(p).read()
s = re.sub(r'<<<<<<< [^\n]*\n.*?=======\n.*?>>>>>>> [^\n]*\n', lambda m: "  assert.equal(projects.length, %s);\n" % sys.argv[1], s, flags=re.S)
open(p, 'w').write(s)
PY
    git add tools/lib/c64-projects.test.mjs
  fi
}

squash_onto_base() {   # squash_onto_base branch from-commit
  local b=$1 from=$2 src base
  src=$(git rev-parse "origin/$b"); base=$(git rev-parse "origin/$BASE")
  if git rev-parse -q --verify "tmp/$b" >/dev/null &&
     git log -1 --format=%B "tmp/$b" | grep -q "personal-all-in-source: $b $src" &&
     git log -1 --format=%B "tmp/$b" | grep -q "personal-all-in-base: $BASE $base"; then
    echo "tmp/$b"; return
  fi
  git checkout -q -B "tmp/$b" "origin/$BASE" >&2
  local mb out
  mb=$(git merge-base "$from" "origin/$b")   # its own changes only, whatever has come into <from> since
  out=$(git diff --binary "$mb" "origin/$b" | git apply --3way --index 2>&1 || true)
  if grep -q '^error:' <<<"$out"; then
    echo "Couldn't apply $b's changes onto $BASE (in tmp/$b):" >&2
    grep '^error:' <<<"$out" >&2
    exit 1
  fi
  fix_generated_and_count >&2
  if [ -n "$(git diff --name-only --diff-filter=U)" ]; then
    echo "Applying $b's changes onto $BASE (in tmp/$b) left conflicts rerere hasn't seen:" >&2
    git diff --name-only --diff-filter=U >&2
    echo "Resolve them, git add them, then commit with these two lines in the message and run this again:" >&2
    echo "  personal-all-in-source: $b $src" >&2
    echo "  personal-all-in-base: $BASE $base" >&2
    exit 1
  fi
  if git diff --cached --quiet; then
    echo "$b's changes came to nothing on $BASE (tmp/$b): is it already in $BASE?" >&2
    exit 1
  fi
  git commit -q -m "$b on $BASE, squashed for personal/all-in

personal-all-in-source: $b $src
personal-all-in-base: $BASE $base" >&2
  git checkout -q --detach >&2
  echo "tmp/$b"
}

source_of() {
  local b=$1 fp from
  if [[ "$b" == *@* ]]; then
    from=${b#*@}; b=${b%@*}
    squash_onto_base "$b" "origin/$from"; return
  fi
  if [ -z "$(git cherry "origin/$BASE" "origin/$b" | grep '^-' || true)" ]; then echo "origin/$b"; return; fi
  fp=$(git merge-base --fork-point "origin/$BASE" "origin/$b" || true)
  if [ -z "$fp" ]; then
    echo "origin/$b carries an older tdrive and this clone can't tell where it forked: rebase it onto $BASE first." >&2
    exit 1
  fi
  squash_onto_base "$b" "$fp"
}

git checkout -q -B personal/all-in "origin/$BASE"
for b in "${BRANCHES[@]}"; do
  src=$(source_of "$b")
  git checkout -q personal/all-in
  b=${b%@*}
  echo "== merging $b$([ "$src" = "origin/$b" ] || echo " (rebased onto $BASE)")"
  if ! git merge -q --no-ff --no-edit "$src"; then
    for f in $(git diff --name-only --diff-filter=U | grep -E "$GENERATED" || true); do
      git checkout --ours -- "$f" && git add "$f"
    done
    left=$(git diff --name-only --diff-filter=U)
    if [ -n "$left" ]; then
      echo "Not resolved by rerere:" >&2; echo "$left" >&2
      echo "Resolve them, git add, git commit, then run this script again." >&2
      exit 1
    fi
    git commit -q --no-edit
  fi
done

echo "== rebuilding the C64 images"
projects=$(node -e "const s=(process.argv[1]||'').split(',');console.log(require('./tools/c64-projects.json').projects.map(p=>p.name).filter(n=>!s.includes(n)).join(','))" "$SKIP_C64")
node tools/build-c64.mjs --project "$projects" | tail -1
git add -u
git diff --cached --quiet || git commit -q -m "c64: rebuild the menu images from the merged sources"

echo "== testing"
npm test >/tmp/all-in-test.log 2>&1 || { grep -E '^not ok|^# (pass|fail)' /tmp/all-in-test.log; echo "Tests failed (log in /tmp/all-in-test.log)." >&2; exit 1; }
grep -E '^# (pass|fail)' /tmp/all-in-test.log

if [ "${1:-}" = "--push" ]; then git push -f origin personal/all-in; fi
