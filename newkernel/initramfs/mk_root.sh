#!/usr/bin/env bash
# initramfs のディレクトリ(busybox + /init スクリプト)を作る。busybox は Debian 12 の busybox-static(mipsel)。
#   使い方: mk_root.sh <出力ディレクトリ> [boot|conv|c]   boot=busybox なしの本番用 init(init_boot.c)、conv=変換用(init_boot_conv.c。root.img が無ければ外部 miniroot-init→sys2 の順に試す。完全自作 debian.dlm 用)、c=最小の確認用 init(init.c)、省略=busybox+init.sh(デバッグ用)
set -euo pipefail
HERE="$(cd "$(dirname "$0")" && pwd)"
OUT="${1:?出力ディレクトリ}"
if [ "${2:-}" = "conv" ]; then   # 変換用: init_boot_conv.c(設計 §7)。dev/proc/sys/p3/newroot と、外部 miniroot の置き場 sbin を用意する
  rm -rf "$OUT"; mkdir -p "$OUT"/{dev,proc,sys,p3,newroot,sbin}
  mipsel-linux-gnu-gcc -nostdlib -static -fno-pic -mno-abicalls -mips32r2 -Os -fno-builtin -e __start -o "$OUT/init" "$HERE/init_boot_conv.c"
  # 自前 miniroot の本体(nminit)を組込みで /sbin/miniroot-init に置く(R8 の解、docs/claude/2026-12-18-bknl-rescue-replacement-plan.md)。
  # E34 でローダーは 6.12 へ外部 initrd(rd_*)を渡さないため、外部経由ではなく組込みにして、分岐 1.5 から exec させる。
  # MINIROOT_INIT=<nminit のパス>(scripts/miniroot/build.sh の出力)。指定なしなら入れない(従来どおり)
  if [ -n "${MINIROOT_INIT:-}" ]; then
    install -m 755 "$MINIROOT_INIT" "$OUT/sbin/miniroot-init"
  fi
  echo "initramfs(conv): $OUT ($(du -sh "$OUT" | cut -f1))"; exit 0
fi
if [ "${2:-}" = "boot" ]; then   # 本番用: busybox なしの小さな init(約4KB)だけ
  rm -rf "$OUT"; mkdir -p "$OUT"/{dev,proc,sys,p3,newroot}
  mipsel-linux-gnu-gcc -nostdlib -static -fno-pic -mno-abicalls -mips32r2 -Os -fno-builtin -e __start -o "$OUT/init" "$HERE/init_boot.c"
  echo "initramfs(boot): $OUT ($(du -sh "$OUT" | cut -f1))"; exit 0
fi
BB="${BUSYBOX:-$HERE/../dl/bb/bin/busybox}"
if [ ! -x "$BB" ]; then
  mkdir -p "$HERE/../dl/bb" && cd "$HERE/../dl/bb"
  curl -fsSLO "https://deb.debian.org/debian/pool/main/b/busybox/busybox-static_1.35.0-4+deb12u1+b1_mipsel.deb"
  ar x busybox-static_*_mipsel.deb && tar xf data.tar.xz ./bin/busybox
fi
rm -rf "$OUT"; mkdir -p "$OUT"/{bin,sbin,dev,proc,sys,tmp,p3,newroot,usr/bin,usr/sbin,etc}
install -m755 "$BB" "$OUT/bin/busybox"
# アプリレットの symlink(qemu-user で busybox 自身に一覧を出させる)
# qemu-mipsel-static が無い環境 (Ubuntu 26.04 では qemu-user-static パッケージ自体が
# 無くなった) では qemu-mipsel (qemu-user / qemu-user-binfmt) にフォールバックする (Issue #18)。
QEMU_MIPS=$(command -v qemu-mipsel-static || command -v qemu-mipsel || true)
[ -n "$QEMU_MIPS" ] || { echo "qemu-mipsel-static (または qemu-mipsel) が必要です: apt-get install qemu-user-static (新しいディストリビューションでは qemu-user / qemu-user-binfmt)" >&2; exit 1; }
for a in $("$QEMU_MIPS" "$BB" --list-full 2>/dev/null); do
  [ -e "$OUT/$a" ] || { mkdir -p "$OUT/$(dirname "$a")"; ln -s /bin/busybox "$OUT/$a"; }
done
mipsel-linux-gnu-gcc -nostdlib -static -fno-pic -mno-abicalls -mips32r2 -Os -fno-builtin -e __start -o "$OUT/bin/mapsum" "$HERE/mapsum.c"   # 診断用
if [ "${2:-}" = "c" ]; then
  mipsel-linux-gnu-gcc -nostdlib -static -fno-pic -mno-abicalls -mips32r2 -O2 -fno-builtin -e __start -o "$OUT/init" "$HERE/init.c"
else
  install -m755 "$HERE/init.sh" "$OUT/init"
fi
ls "$OUT" | head -20 >/dev/null
echo "initramfs: $OUT ($(du -sh "$OUT" | cut -f1))"
