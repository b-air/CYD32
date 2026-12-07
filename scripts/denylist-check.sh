#!/usr/bin/env bash
# SPDX-License-Identifier: AGPL-3.0-only
# SPDX-FileCopyrightText: 2026 CYD32 contributors
# Checks files against a PRIVATE deny-list (one fixed string per line, case-insensitive).
#   denylist-check.sh <denylist-file> [files...]   (default: all tracked files)
# Prints only the names of offending files and a count, never the matched words.
#
# Optional scripts/denylist-allow-shas.txt (same directory as this script): full
# 40-character SHAs whose *commit metadata* is skipped. CI (G5) runs this script
# from the trusted base checkout, so the PR tree cannot widen the allow-list.
set -uo pipefail
list="${1:?denylist file}"; shift
[[ -s "$list" ]] || { echo "denylist: empty or missing list"; exit 2; }
if [[ $# -eq 0 ]]; then mapfile -t files < <(git ls-files); else files=("$@"); fi

# Patterns file without blank lines (also used with here-strings, not pipes).
patterns="$(mktemp)"
trap 'rm -f "$patterns"' EXIT
grep -v '^\s*$' "$list" > "$patterns" || { echo "denylist: empty or missing list"; exit 2; }
[[ -s "$patterns" ]] || { echo "denylist: empty or missing list"; exit 2; }

here="$(CDPATH='' cd -- "$(dirname "$0")" && pwd)"
allow_file="$here/denylist-allow-shas.txt"

warn() {
  echo "denylist: warning: $*" >&2
  if [[ "${GITHUB_ACTIONS:-}" == true ]]; then
    echo "::warning::denylist: $*"
  fi
}

# Load allow-list SHAs into the 'allow' associative array. Invalid format is fatal.
declare -A allow=()
load_allow_list() {
  local file="$1" line sha lineno=0
  # A symlink (broken or not) is invalid: fail closed. Missing file is fine.
  if [[ -L "$file" ]]; then
    echo "denylist: allow-list must be a readable regular file (not a symlink): $file" >&2
    exit 2
  fi
  [[ -e "$file" ]] || return 0
  if [[ ! -f "$file" || ! -r "$file" ]]; then
    echo "denylist: allow-list must be a readable regular file (not a symlink): $file" >&2
    exit 2
  fi
  while IFS= read -r line || [[ -n "$line" ]]; do
    lineno=$((lineno + 1))
    line="${line%$'\r'}"
    if [[ "$line" =~ ^[[:space:]]*$ || "$line" =~ ^[[:space:]]*# ]]; then
      continue
    fi
    if [[ "$line" =~ ^[[:space:]]*([0-9a-fA-F]{40})([[:space:]]+#.*)?[[:space:]]*$ ]]; then
      sha="${BASH_REMATCH[1],,}"
      if [[ -n "${allow[$sha]:-}" ]]; then
        echo "denylist: invalid allow-list: duplicate SHA at line ${lineno}" >&2
        exit 2
      fi
      allow["$sha"]=1
    else
      # Do not echo the line: it might be a mistaken secret or deny-list value.
      echo "denylist: invalid allow-list format at line ${lineno} (need one full 40-character hex SHA)" >&2
      exit 2
    fi
  done < "$file"
}

load_allow_list "$allow_file"

bad=()
for f in "${files[@]}"; do
  [[ -f "$f" ]] || continue
  if grep -qiFI -f "$patterns" -- "$f" 2>/dev/null; then bad+=("$f"); fi
  # PNG metadata (tEXt/zTXt/iTXt/eXIf), decompressed
  case "$f" in *.png|*.PNG)
    # Here-string avoids a SIGPIPE fail-open from grep -q on a pipe.
    if grep -qiF -f "$patterns" <<<"$(python3 "$here/png_text.py" "$f")"; then bad+=("(png metadata) $f"); fi;;
  esac
  # also check the path itself
  if grep -qiF -f "$patterns" <<<"$f"; then bad+=("(path) $f"); fi
done

# commit metadata of the checked range (author/committer/message), if requested
if [[ -n "${DENYLIST_GIT_RANGE:-}" ]]; then
  if ! git log --format='%H' "$DENYLIST_GIT_RANGE" >/dev/null; then
    echo "denylist: git log failed for range ${DENYLIST_GIT_RANGE}" >&2
    exit 2
  fi

  # A PR that changes the allow-list must be obvious. CI still uses the trusted
  # (base) copy of the file, so new SHAs take effect only after merge.
  if [[ "$DENYLIST_GIT_RANGE" == *..* ]]; then
    range_base="${DENYLIST_GIT_RANGE%%..*}"
    range_head="${DENYLIST_GIT_RANGE##*..}"
    changed="$(git diff --name-only "$range_base" "$range_head" -- scripts/denylist-allow-shas.txt 2>/dev/null || true)"
    if [[ -n "$changed" ]]; then
      warn "pull request modifies scripts/denylist-allow-shas.txt; review required (CI uses the trusted base copy, so additions take effect only after merge)"
    fi
  fi

  for sha in "${!allow[@]}"; do
    if ! git cat-file -e "${sha}^{commit}" 2>/dev/null; then
      warn "allowed SHA ${sha} does not exist as a commit in this repository"
      continue
    fi
    if ! git merge-base --is-ancestor "$sha" HEAD; then
      warn "allowed SHA ${sha} is not an ancestor of HEAD"
    fi
  done

  skipped=0
  meta_hit=0
  while IFS= read -r sha || [[ -n "${sha:-}" ]]; do
    [[ -n "$sha" ]] || continue
    if [[ -n "${allow[$sha]:-}" ]]; then
      skipped=$((skipped + 1))
      continue
    fi
    if ! meta=$(git log -1 --format='%an%n%ae%n%cn%n%ce%n%B' "$sha"); then
      echo "denylist: git log failed for commit ${sha}" >&2
      exit 2
    fi
    # Here-string (not a pipe) so grep -q cannot lose a hit to SIGPIPE/pipefail.
    if grep -qiF -f "$patterns" <<<"$meta"; then
      meta_hit=1
    fi
  done < <(git log --format='%H' "$DENYLIST_GIT_RANGE")
  if (( meta_hit )); then
    bad+=("(commit metadata in $DENYLIST_GIT_RANGE)")
  fi

  if [[ -e "$allow_file" ]]; then
    echo "denylist: skipped ${skipped} allowed commit(s) in metadata scan"
  fi
fi
if (( ${#bad[@]} )); then
  echo "denylist: ${#bad[@]} hit(s) in:"; printf '  %s\n' "${bad[@]}"; exit 1
fi
echo "denylist: OK (${#files[@]} files)"
