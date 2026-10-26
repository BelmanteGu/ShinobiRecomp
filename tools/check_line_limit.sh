#!/usr/bin/env bash
# Fails if any git-tracked text file has more than MAX_LINES lines (rule 2, docs/RULES.md).
# Files in tools/linecap_exempt.txt are known debt (docs/FRAMEWORK-BASE.md) and are skipped.
# Usage: tools/check_line_limit.sh [max_lines]   (default 700)
set -euo pipefail

MAX_LINES="${1:-700}"
cd "$(git rev-parse --show-toplevel)"

fail=0
while IFS= read -r f; do
  [ -f "$f" ] || continue
  # skip binaries
  if ! grep -Iq . "$f" 2>/dev/null; then continue; fi
  if [ -f tools/linecap_exempt.txt ] && grep -qxF "$f" tools/linecap_exempt.txt; then continue; fi
  n=$(wc -l < "$f" | tr -d ' ')
  if [ "$n" -gt "$MAX_LINES" ]; then
    echo "TOO LONG: $f has $n lines (max $MAX_LINES)"
    fail=1
  fi
done < <(git ls-files --cached --others --exclude-standard)

if [ "$fail" -eq 0 ]; then
  echo "OK: no file above $MAX_LINES lines"
fi
exit "$fail"
