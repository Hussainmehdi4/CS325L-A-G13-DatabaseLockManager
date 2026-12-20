#!/usr/bin/env bash
# Generate per-member and combined xv6 patches from a git start commit.
# Usage: bash scripts/make_patches.sh <start-commit-hash>
set -euo pipefail

if [ $# -lt 1 ]; then
  echo "Usage: $0 <xv6-original-source-commit>" >&2
  exit 1
fi

START="$1"
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
OUT="$ROOT/patches"
mkdir -p "$OUT"

cd "$ROOT"
git format-patch "$START"..HEAD --author="Hussain Mehdi" --stdout -- xv6/ > "$OUT/member1.patch"
git format-patch "$START"..HEAD --author="Muhammad Ehtisham" --stdout -- xv6/ > "$OUT/member2.patch"
git format-patch "$START"..HEAD --author="Nouman Akhtar" --stdout -- xv6/ > "$OUT/member3.patch"
git diff "$START" HEAD -- xv6/ > "$OUT/combined.patch"

echo "Generated patches in $OUT:"
ls -lh "$OUT"/*.patch
