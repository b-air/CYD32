#!/usr/bin/env bash
# SPDX-License-Identifier: AGPL-3.0-only
# SPDX-FileCopyrightText: 2026 CYD32 contributors
# Local tests for scripts/denylist-check.sh. Uses invented witness strings only;
# never a real deny-list value. Run from anywhere: tests/denylist-check.sh
set -euo pipefail

root="$(CDPATH='' cd -- "$(dirname "$0")/.." && pwd)"
script="$root/scripts/denylist-check.sh"
png_text="$root/scripts/png_text.py"
[[ -x "$script" && -f "$png_text" ]] || { echo "missing denylist-check.sh or png_text.py" >&2; exit 2; }

# Invented witnesses — not a real deny-list entry.
W="W1TNESS-TOKEN-TEST-ONLY"
W2="OTHER-W1TNESS-TOKEN-TEST"

fail=0
pass=0
report() {
  local name="$1" rc="$2" expect="$3"
  if [[ "$rc" == "$expect" ]]; then
    pass=$((pass + 1))
    echo "PASS  $name (exit $rc)"
  else
    fail=$((fail + 1))
    echo "FAIL  $name (exit $rc, expected $expect)"
  fi
}

# Isolated repo: a copy of the script, optional allow-list next to it, and one dummy tracked file.
# There is no path override; an invented allow-list must sit beside that copy.
setup_repo() {
  local dir="$1"
  rm -rf "$dir"
  mkdir -p "$dir/scripts" "$dir/src"
  git -C "$dir" init -q -b main
  git -C "$dir" config user.name "Test User"
  git -C "$dir" config user.email "test@example.invalid"
  git -C "$dir" config commit.gpgsign false
  cp "$script" "$dir/scripts/denylist-check.sh"
  cp "$png_text" "$dir/scripts/png_text.py"
  chmod +x "$dir/scripts/denylist-check.sh"
  printf 'clean\n' > "$dir/src/ok.txt"
  git -C "$dir" add src/ok.txt scripts/denylist-check.sh scripts/png_text.py
  git -C "$dir" commit -q -m "initial clean commit"
}

write_list() {
  printf '%s\n' "$1" > "$2"
}

TMP="$(mktemp -d)"
trap 'rm -rf "$TMP"' EXIT

# --- 1. Allowed SHA with a metadata hit is skipped; scan is green. ---
r="$TMP/t-skip"
setup_repo "$r"
git -C "$r" commit -q --allow-empty -m "commit with ${W} in the message"
hit_sha="$(git -C "$r" rev-parse HEAD)"
printf '%s\n# already public, history kept by owner decision 2026-12-06\n' "$hit_sha" \
  > "$r/scripts/denylist-allow-shas.txt"
write_list "$W" "$TMP/list1"
set +e
out="$(cd "$r" && DENYLIST_GIT_RANGE=HEAD bash scripts/denylist-check.sh "$TMP/list1" src/ok.txt 2>&1)"
rc=$?
set -e
report "allowed SHA is skipped" "$rc" 0
if ! grep -q 'skipped 1 allowed commit' <<<"$out"; then
  fail=$((fail + 1))
  echo "FAIL  allowed SHA is skipped (missing skipped-count log)"
  echo "$out"
else
  pass=$((pass + 1))
  echo "PASS  skipped-count log (1)"
fi

# --- 2. A later commit that carries a witness still fails. ---
r="$TMP/t-new"
setup_repo "$r"
git -C "$r" commit -q --allow-empty -m "old hit ${W}"
old_sha="$(git -C "$r" rev-parse HEAD)"
printf '%s\n' "$old_sha" > "$r/scripts/denylist-allow-shas.txt"
git -C "$r" commit -q --allow-empty -m "new hit ${W} must not be skipped"
write_list "$W" "$TMP/list2"
set +e
out="$(cd "$r" && DENYLIST_GIT_RANGE=HEAD bash scripts/denylist-check.sh "$TMP/list2" src/ok.txt 2>&1)"
rc=$?
set -e
report "new commit with a hit still fails" "$rc" 1
if ! grep -q 'commit metadata' <<<"$out"; then
  fail=$((fail + 1))
  echo "FAIL  new commit with a hit still fails (no metadata hit in output)"
else
  pass=$((pass + 1))
  echo "PASS  new commit failure names metadata"
fi
# The skip log should still mention the one allowed parent.
if ! grep -q 'skipped 1 allowed commit' <<<"$out"; then
  fail=$((fail + 1))
  echo "FAIL  new-commit case did not skip the allowed parent"
else
  pass=$((pass + 1))
  echo "PASS  allowed parent still skipped when a later commit fails"
fi

# --- 3. Invalid allow-list formats fail closed (exit 2). ---
r="$TMP/t-bad"
setup_repo "$r"
write_list "$W" "$TMP/list3"
invalid_cases=(
  "deadbeef"
  "0330f15ebbbd23dd3b3d81262730770a728a64f8xxx"
  "0330f15ebbbd23dd3b3d81262730770a728a64f*"
  "not-a-sha-at-all-just-text-and-more-text-xx"
)
i=0
for raw in "${invalid_cases[@]}"; do
  i=$((i + 1))
  printf '%s\n' "$raw" > "$r/scripts/denylist-allow-shas.txt"
  set +e
  out="$(cd "$r" && DENYLIST_GIT_RANGE=HEAD bash scripts/denylist-check.sh "$TMP/list3" src/ok.txt 2>&1)"
  rc=$?
  set -e
  report "invalid allow-list #$i fails closed" "$rc" 2
done
# Duplicate full SHAs are also invalid.
sha0="$(git -C "$r" rev-parse HEAD)"
printf '%s\n%s\n' "$sha0" "$sha0" > "$r/scripts/denylist-allow-shas.txt"
set +e
out="$(cd "$r" && DENYLIST_GIT_RANGE=HEAD bash scripts/denylist-check.sh "$TMP/list3" src/ok.txt 2>&1)"
rc=$?
set -e
report "duplicate allow-list SHA fails closed" "$rc" 2

# --- 4. Hit at the start of >100 KiB metadata is detected (SIGPIPE regression). ---
r="$TMP/t-big"
setup_repo "$r"
# Author holds the witness (first field of the metadata format); body pads to >100 KiB.
pad="$TMP/pad"
python3 -c 'import sys; sys.stdout.write("P"*120000)' > "$pad"
git -C "$r" \
  -c user.name="$W" \
  -c user.email="pad@example.invalid" \
  commit -q --allow-empty -F "$pad"
write_list "$W" "$TMP/list4"
# No allow-list file.
rm -f "$r/scripts/denylist-allow-shas.txt"
set +e
out="$(cd "$r" && DENYLIST_GIT_RANGE=HEAD bash scripts/denylist-check.sh "$TMP/list4" src/ok.txt 2>&1)"
rc=$?
set -e
report "hit at start of >100KiB metadata is detected" "$rc" 1
# Also 200 KiB, the size SecOps saw miss with the old pipe.
python3 -c 'import sys; sys.stdout.write("P"*200000)' > "$pad"
git -C "$r" \
  -c user.name="$W" \
  -c user.email="pad@example.invalid" \
  commit -q --allow-empty -F "$pad"
set +e
out="$(cd "$r" && DENYLIST_GIT_RANGE=HEAD bash scripts/denylist-check.sh "$TMP/list4" src/ok.txt 2>&1)"
rc=$?
set -e
report "hit at start of >200KiB metadata is detected" "$rc" 1

# --- 5. File contents are still scanned even when the commit SHA is allowed. ---
r="$TMP/t-file"
setup_repo "$r"
printf 'payload %s\n' "$W" > "$r/src/ok.txt"
git -C "$r" add src/ok.txt
git -C "$r" commit -q -m "file content change only"
file_sha="$(git -C "$r" rev-parse HEAD)"
printf '%s\n' "$file_sha" > "$r/scripts/denylist-allow-shas.txt"
write_list "$W" "$TMP/list5"
set +e
out="$(cd "$r" && DENYLIST_GIT_RANGE=HEAD bash scripts/denylist-check.sh "$TMP/list5" src/ok.txt 2>&1)"
rc=$?
set -e
report "file content hit is not skipped by allow-list" "$rc" 1
if grep -q 'commit metadata' <<<"$out"; then
  fail=$((fail + 1))
  echo "FAIL  file content case also flagged metadata (should have been skipped)"
else
  pass=$((pass + 1))
  echo "PASS  file content case did not flag skipped metadata"
fi

# --- 6. Allowed SHA that is not an ancestor of HEAD warns, and is not skipped. ---
r="$TMP/t-orphan"
setup_repo "$r"
git -C "$r" checkout -q --orphan other
git -C "$r" commit -q --allow-empty -m "orphan with ${W}"
orphan_sha="$(git -C "$r" rev-parse HEAD)"
git -C "$r" checkout -q main 2>/dev/null || git -C "$r" checkout -q master
# Keep the orphan reachable so cat-file succeeds, but it is not an ancestor of HEAD.
git -C "$r" update-ref refs/heads/orphan "$orphan_sha"
printf '%s\n' "$orphan_sha" > "$r/scripts/denylist-allow-shas.txt"
write_list "$W2" "$TMP/list6"   # no hit on main; the warning is the point
set +e
out="$(cd "$r" && DENYLIST_GIT_RANGE=HEAD bash scripts/denylist-check.sh "$TMP/list6" src/ok.txt 2>&1)"
rc=$?
set -e
report "non-ancestor allow SHA still exits 0 when no hit" "$rc" 0
if ! grep -q 'is not an ancestor of HEAD' <<<"$out"; then
  fail=$((fail + 1))
  echo "FAIL  missing non-ancestor warning"
else
  pass=$((pass + 1))
  echo "PASS  non-ancestor allow SHA warns"
fi

# --- 7. A missing allow-list SHA (not in the repo) warns, check continues. ---
r="$TMP/t-missing"
setup_repo "$r"
printf 'aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa\n' > "$r/scripts/denylist-allow-shas.txt"
write_list "$W2" "$TMP/list7"
set +e
out="$(cd "$r" && DENYLIST_GIT_RANGE=HEAD bash scripts/denylist-check.sh "$TMP/list7" src/ok.txt 2>&1)"
rc=$?
set -e
report "non-existent allow SHA still exits 0 when no hit" "$rc" 0
if ! grep -q 'does not exist as a commit' <<<"$out"; then
  fail=$((fail + 1))
  echo "FAIL  missing existence warning"
else
  pass=$((pass + 1))
  echo "PASS  non-existent allow SHA warns"
fi

# --- 8. PR range that touches the allow-list file warns. ---
r="$TMP/t-pr"
setup_repo "$r"
base="$(git -C "$r" rev-parse HEAD)"
printf '%s\n' "$(git -C "$r" rev-parse HEAD)" > "$r/scripts/denylist-allow-shas.txt"
git -C "$r" add scripts/denylist-allow-shas.txt
git -C "$r" commit -q -m "add allow-list"
head="$(git -C "$r" rev-parse HEAD)"
write_list "$W2" "$TMP/list8"
set +e
out="$(cd "$r" && DENYLIST_GIT_RANGE="${base}..${head}" bash scripts/denylist-check.sh "$TMP/list8" src/ok.txt 2>&1)"
rc=$?
set -e
report "PR that touches the allow-list still exits 0 when no hit" "$rc" 0
if ! grep -q 'modifies scripts/denylist-allow-shas.txt' <<<"$out"; then
  fail=$((fail + 1))
  echo "FAIL  missing PR allow-list change warning"
else
  pass=$((pass + 1))
  echo "PASS  PR allow-list change warns"
fi

# --- 9. Clean history with no allow-list and no hits is OK. ---
r="$TMP/t-clean"
setup_repo "$r"
write_list "$W" "$TMP/list9"
set +e
out="$(cd "$r" && DENYLIST_GIT_RANGE=HEAD bash scripts/denylist-check.sh "$TMP/list9" src/ok.txt 2>&1)"
rc=$?
set -e
report "clean repo with no allow-list is OK" "$rc" 0

# --- 10. A symlink allow-list fails closed (exit 2). ---
r="$TMP/t-symlink"
setup_repo "$r"
printf '%s\n' "$(git -C "$r" rev-parse HEAD)" > "$TMP/symlink-target-allow.txt"
ln -s "$TMP/symlink-target-allow.txt" "$r/scripts/denylist-allow-shas.txt"
write_list "$W2" "$TMP/list10"
set +e
out="$(cd "$r" && DENYLIST_GIT_RANGE=HEAD bash scripts/denylist-check.sh "$TMP/list10" src/ok.txt 2>&1)"
rc=$?
set -e
report "symlink allow-list fails closed" "$rc" 2

# --- 11. A posed DENYLIST_ALLOW_SHAS value is ignored: a new witness commit still fails. ---
r="$TMP/t-env-ignored"
setup_repo "$r"
git -C "$r" commit -q --allow-empty -m "hit ${W}"
bait_sha="$(git -C "$r" rev-parse HEAD)"
rm -f "$r/scripts/denylist-allow-shas.txt"
printf '%s\n' "$bait_sha" > "$TMP/bait-allow-shas.txt"
write_list "$W" "$TMP/list11"
set +e
out="$(cd "$r" && DENYLIST_ALLOW_SHAS="$TMP/bait-allow-shas.txt" DENYLIST_GIT_RANGE=HEAD bash scripts/denylist-check.sh "$TMP/list11" src/ok.txt 2>&1)"
rc=$?
set -e
report "posed DENYLIST_ALLOW_SHAS is ignored; new hit still fails" "$rc" 1
if ! grep -q 'commit metadata' <<<"$out"; then
  fail=$((fail + 1))
  echo "FAIL  env-ignore case did not flag metadata (override may have been honoured)"
elif grep -q 'skipped 1 allowed commit' <<<"$out"; then
  fail=$((fail + 1))
  echo "FAIL  env-ignore case skipped a commit (override was honoured)"
else
  pass=$((pass + 1))
  echo "PASS  env-ignore case flagged metadata and skipped nothing"
fi

echo
echo "Results: ${pass} passed, ${fail} failed"
if (( fail > 0 )); then
  exit 1
fi
exit 0
