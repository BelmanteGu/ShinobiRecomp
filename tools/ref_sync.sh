#!/usr/bin/env bash
# Clone or update the read-only reference repos into reference/ (see docs/REFERENCES.md).
# Needs `gh auth login` because the references are private.
set -euo pipefail

cd "$(git rev-parse --show-toplevel)"
REFS=(BelmanteGu/SuperMarioWonderRecomp BelmanteGu/CastlevaniaRecomp peiikai/LASRecomp)

mkdir -p reference
for slug in "${REFS[@]}"; do
  name="${slug#*/}"
  dir="reference/$name"
  if [ -d "$dir/.git" ]; then
    git -C "$dir" fetch -q origin
    git -C "$dir" merge -q --ff-only "origin/$(git -C "$dir" symbolic-ref --short HEAD)"
  else
    gh repo clone "$slug" "$dir" -- -q
  fi
  printf '%-24s %s\n' "$name" "$(git -C "$dir" log -1 --format='%h %cs %s' | cut -c1-80)"
done
