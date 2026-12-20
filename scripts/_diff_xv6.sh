#!/usr/bin/env bash
set -euo pipefail
CLEAN="$HOME/.cache/xv6-clean"
ROOT="/mnt/e/My Data/5th-semester/OS/Lab/Project"
echo "CLEAN_HEAD=$(git -C "$CLEAN" rev-parse HEAD)"
echo "CLEAN_GIT=$(git -C "$CLEAN" rev-parse --is-inside-work-tree)"
if [ -d "$ROOT/xv6/.git" ]; then echo "NESTED_GIT=YES"; else echo "NESTED_GIT=NO"; fi
echo "BUILD_ARTIFACTS:"
find "$ROOT/xv6" \( -name '*.o' -o -name '*.d' -o -name '*.img' -o -name '*.sym' -o -name '*.asm' -o -name fs.img -o -name xv6.img \) | head
TMP=$(mktemp -d)
cp -a "$CLEAN" "$TMP/xv6"
rm -rf "$TMP/xv6/.git"
cd "$TMP/xv6"
patch -p1 < "$ROOT/patches/combined.patch" >/tmp/g13-patch-apply.txt
# Compare patched clean tree to project xv6, ignoring VCS metadata.
diff -ru --exclude=.git --exclude='*.o' --exclude='*.d' --exclude=fs.img --exclude=kernel/kernel \
  "$TMP/xv6" "$ROOT/xv6" > /tmp/g13-xv6-diff.txt || true
echo "DIFF_LINES=$(wc -l < /tmp/g13-xv6-diff.txt)"
echo "---- diff head ----"
head -n 40 /tmp/g13-xv6-diff.txt
echo "---- patch rejects ----"
grep -E 'FAILED|reject' /tmp/g13-patch-apply.txt || echo "patch apply clean"
