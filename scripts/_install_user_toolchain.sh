#!/usr/bin/env bash
# User-local install of riscv64-linux-gnu-gcc and qemu-system-riscv64 (no sudo).
set -euo pipefail
DEST="${HOME}/.local/xv6-prefix"
STAGE="/tmp/xv6-debs"
rm -rf "$STAGE"
mkdir -p "$STAGE" "$DEST"
cd "$STAGE"

mapfile -t pkgs < <(apt-cache depends --recurse --no-recommends --no-suggests \
  --no-conflicts --no-breaks --no-replaces --no-enhances \
  gcc-riscv64-linux-gnu qemu-system-misc \
  | grep -E '^[a-zA-Z0-9]' | sed 's/:amd64//;s/:any//' | sort -u)

need=()
for p in "${pkgs[@]}"; do
  if ! dpkg -s "$p" >/dev/null 2>&1; then
    need+=("$p")
  fi
done
echo "MISSING ${#need[@]} packages:"
printf '  %s\n' "${need[@]}"

if [ "${#need[@]}" -eq 0 ]; then
  echo "Nothing to download"
  exit 0
fi

apt-get download "${need[@]}"
for deb in *.deb; do
  echo "extract $deb"
  dpkg-deb -x "$deb" "$DEST"
done

echo "---- bins ----"
ls -1 "$DEST/usr/bin"/riscv64-linux-gnu-gcc "$DEST/usr/bin"/qemu-system-riscv64 2>&1 || true
find "$DEST" -name 'qemu-system-riscv64' -o -name 'riscv64-linux-gnu-gcc' | head
