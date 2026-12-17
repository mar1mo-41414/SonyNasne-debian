#!/usr/bin/env bash
# 自前インストーラ rootfs の tar.gz を作る。
#   使い方: build_installer.sh [出力ディレクトリ(既定 ./out)]
#   素材: busybox = newkernel/dl/ の busybox-static .deb(Debian 公式)
#         公開鍵  = nasnebian/ の同梱コピー(自前プロジェクトの公開鍵。
#                   出所は apt リポの nasnebian-keyring パッケージ、
#                   フィンガープリント 2FA91DF71D6F81E6D9C7448094D26C03355A59FF)
set -euo pipefail
HERE="$(cd "$(dirname "$0")" && pwd)"
REPO="$(cd "$HERE/../.." && pwd)"
OUT="${1:-$HERE/out}"; mkdir -p "$OUT"
DEB="$(ls "$REPO"/newkernel/dl/busybox-static_*_mipsel.deb | head -1)"
[ -n "$DEB" ] || { echo "busybox-static .deb が newkernel/dl/ にない" >&2; exit 1; }
rm -rf "$OUT/bbx"; mkdir -p "$OUT/bbx"
( cd "$OUT/bbx" && ar x "$DEB" && tar -xf data.tar.xz ./bin/busybox )
cp "$OUT/bbx/bin/busybox" "$OUT/busybox"
if command -v qemu-mipsel-static >/dev/null 2>&1; then
  qemu-mipsel-static "$OUT/busybox" --list > "$OUT/applets.txt"
else
  cat > "$OUT/applets.txt" <<'EOF'
sh
mount
umount
mkdir
mknod
ifconfig
ip
route
udhcpc
wget
sha256sum
wc
cut
cat
cp
mv
rm
gzip
sync
reboot
sleep
date
echo
printf
losetup
ln
ls
EOF
fi
# mtdtool(libc 不使用の静的バイナリ。許可範囲は固定で、BKNL 0x380000-0x5fffff などだけ書ける)
mipsel-linux-gnu-gcc -nostdlib -static -fno-pic -mno-abicalls -mips32r2 -O2 -ffreestanding \
  -fno-tree-loop-distribute-patterns -fno-stack-protector -e __start \
  -o "$OUT/mtdtool" "$REPO/scripts/userspace_tools/mtdtool.c"
python3 "$HERE/build_installer.py" --mtdtool "$OUT/mtdtool" --rootfs "$HERE/rootfs" \
  --busybox "$OUT/busybox" --keyring "$HERE/nasnebian/nasnebian-archive-keyring.gpg" \
  --applets "$OUT/applets.txt" --out "$OUT/installer.tar.gz"
