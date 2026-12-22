#!/usr/bin/env bash
# Generate per-member and combined xv6 patches.
# Git mode: bash scripts/make_patches.sh <start-commit-hash>
# Fallback (no xv6 start commit in this repo): bash scripts/make_patches.sh
#   Diffs xv6/ against a clean tree (default ~/.cache/xv6-clean, override with XV6_CLEAN).
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
OUT="$ROOT/patches"
mkdir -p "$OUT"

use_git=0
if [ $# -ge 1 ] && git -C "$ROOT" rev-parse --verify "${1}^{commit}" >/dev/null 2>&1; then
  use_git=1
fi

if [ "$use_git" -eq 1 ]; then
  START="$1"
  cd "$ROOT"
  git format-patch "$START"..HEAD --author="Hussain Mehdi" --stdout -- xv6/ > "$OUT/member1.patch"
  git format-patch "$START"..HEAD --author="Muhammad Ehtisham" --stdout -- xv6/ > "$OUT/member2.patch"
  git format-patch "$START"..HEAD --author="Nouman Akhtar" --stdout -- xv6/ > "$OUT/member3.patch"
  git diff "$START" HEAD -- xv6/ > "$OUT/combined.patch"
  echo "Generated patches in $OUT (git $START):"
  ls -lh "$OUT"/*.patch
  exit 0
fi

if [ $# -ge 1 ]; then
  echo "Start commit $1 is not in this repo; using clean-tree fallback." >&2
fi

CLEAN="${XV6_CLEAN:-$HOME/.cache/xv6-clean}"
if [ ! -d "$CLEAN/kernel" ]; then
  echo "Clean xv6 tree not found: $CLEAN" >&2
  exit 1
fi

python3 - "$ROOT" "$CLEAN" "$OUT" << 'PY'
import difflib, os, re, shutil, subprocess, sys, tempfile
from pathlib import Path

root = Path(sys.argv[1])
clean = Path(sys.argv[2])
out_dir = Path(sys.argv[3])
ours = root / "xv6"

NEW_FILES = {
    "kernel/dblock.c": 1,
    "user/locktest.c": 1,
    "user/quantumtest.c": 2,
    "kernel/pstat.h": 3,
    "user/procstattest.c": 3,
}

def infer_unmarked(line):
    if "dblock.o" in line or "_locktest" in line:
        return 1
    if "_quantumtest" in line:
        return 2
    if "_procstattest" in line:
        return 3
    raise SystemExit(f"unmarked line with no member: {line!r}")

def tag_block(lines):
    tags = [None] * len(lines)
    current = None
    for i, line in enumerate(lines):
        m = re.search(r"G13-M([123])", line)
        if m:
            current = int(m.group(1))
            tags[i] = current
        elif "cpu_ticks" in line:
            tags[i] = 3
        elif current is not None:
            tags[i] = current
    known = [t for t in tags if t is not None]
    if not known:
        return [infer_unmarked(line) for line in lines]
    lead = min(known)
    seen = False
    for i, t in enumerate(tags):
        if t is None and not seen:
            tags[i] = lead
        elif t is None:
            raise SystemExit(f"untagged line after a marker: {lines[i]!r}")
        else:
            seen = True
    return tags

def apply_upto(old_text, new_text, max_member):
    old_lines = old_text.splitlines(keepends=True)
    new_lines = new_text.splitlines(keepends=True)
    out = []
    sm = difflib.SequenceMatcher(a=old_lines, b=new_lines)
    for op, i1, i2, j1, j2 in sm.get_opcodes():
        if op == "equal":
            out.extend(old_lines[i1:i2])
        elif op == "insert":
            block = new_lines[j1:j2]
            tags = tag_block(block)
            out.extend(line for line, t in zip(block, tags) if t <= max_member)
        elif op == "delete":
            raise SystemExit("unexpected pure deletion while splitting xv6 diff")
        elif op == "replace":
            block = new_lines[j1:j2]
            tags = tag_block(block)
            chosen = [line for line, t in zip(block, tags) if t <= max_member]
            if not chosen:
                out.extend(old_lines[i1:i2])
            else:
                out.extend(chosen)
    text = "".join(out)
    if max_member == 3 and text != new_text:
        raise SystemExit("member split does not rebuild a file exactly")
    return text

def list_files(tree):
    files = []
    for dirpath, dirnames, filenames in os.walk(tree):
        dirnames[:] = [d for d in dirnames if d != ".git"]
        for name in filenames:
            files.append(Path(dirpath, name).relative_to(tree).as_posix())
    return set(files)

clean_files = list_files(clean)
our_files = list_files(ours)
only_ours = sorted(our_files - clean_files)
only_clean = sorted(clean_files - our_files)
if only_clean:
    raise SystemExit(f"files missing from xv6/: {only_clean}")
unknown = [p for p in only_ours if p not in NEW_FILES]
if unknown:
    raise SystemExit(f"new xv6 files without a member: {unknown}")

changed = []
for rel in sorted(clean_files & our_files):
    if (clean / rel).read_bytes() != (ours / rel).read_bytes():
        changed.append(rel)

work = Path(tempfile.mkdtemp(prefix="xv6-split-"))
trees = {}
try:
    for member in (0, 1, 2, 3):
        dest = work / f"m{member}"
        shutil.copytree(clean, dest, ignore=shutil.ignore_patterns(".git"))
        trees[member] = dest
        if member == 0:
            continue
        for rel in changed:
            old = (clean / rel).read_text()
            new = (ours / rel).read_text()
            (dest / rel).write_text(apply_upto(old, new, member))
        for rel, owner in NEW_FILES.items():
            if owner <= member:
                target = dest / rel
                target.parent.mkdir(parents=True, exist_ok=True)
                shutil.copy2(ours / rel, target)
    final = trees[3]
    subprocess.run(["diff", "-rq", str(final), str(ours)], check=True)

    def write_diff(dir_a, dir_b, dest):
        proc = subprocess.run(
            ["diff", "-ruN", str(dir_a), str(dir_b)],
            capture_output=True, text=True,
        )
        if proc.returncode not in (0, 1):
            sys.stderr.write(proc.stderr)
            raise SystemExit(f"diff failed ({proc.returncode})")
        a_prefix = str(dir_a).rstrip("/") + "/"
        b_prefix = str(dir_b).rstrip("/") + "/"
        lines = []
        for line in proc.stdout.splitlines(keepends=True):
            if line.startswith(("diff -ruN ", "--- ", "+++ ")):
                line = line.replace(a_prefix, "a/").replace(b_prefix, "b/")
            lines.append(line)
        text = "".join(lines)
        dest.write_text(text)
        if not text.strip():
            raise SystemExit(f"empty patch: {dest.name}")

    write_diff(trees[0], trees[1], out_dir / "member1.patch")
    write_diff(trees[1], trees[2], out_dir / "member2.patch")
    write_diff(trees[2], trees[3], out_dir / "member3.patch")
finally:
    shutil.rmtree(work)

print("Generated member patches from clean tree", clean)
PY

echo "Generated patches in $OUT (clean-tree fallback):"
ls -lh "$OUT"/member1.patch "$OUT"/member2.patch "$OUT"/member3.patch "$OUT"/combined.patch
