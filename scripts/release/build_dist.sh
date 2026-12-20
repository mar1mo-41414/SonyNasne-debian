#!/usr/bin/env bash
# 配布物(debian.dlm とその付属ペイロード、apt 用 .deb)を、開発環境の設定(local.env の ip=/netconsole=)を使わずにビルドする。
# 公開(GitHub Releases・apt リポジトリへの追加)は行わない。ビルドまで。
#
#   使い方: scripts/release/build_dist.sh <出力ディレクトリ> [--vmajor 3] [--vsub 0]
#   環境変数:
#     SPI_TEMPLATE  (必須。BKNL 救援セグメントの雛形) 自分の本体から取った公式 v2.60 の SPI ダンプ。配布物には入らない
#     SUDO          debootstrap と loop マウントに使う sudo(既定 "sudo")。パスワードが要る環境では "sudo -S" に標準入力を渡す
#     SKIP          カンマ区切りで工程を飛ばす: loader,miniroot,installer,kernel,ko,bknl,debs,rootfs,krst
#   できるもの(出力ディレクトリ):
#     debian.dlm              公式アップデート経路で投げる KRST(スタンプ前。push ツールが push 時にスタンプする)
#     vmlinux.bin             変換・本番カーネル(HDD の sys1 /boot へ置かれる)
#     bknl.bin                救援モード(BKNL)セグメント
#     root12.img.gz           Debian 12 の ext4 イメージ(p3 へ直接書き込む)
#     debs/*.deb              nasne-system / nasne-xcode4drv / nasne-tools(apt 公開用。ビルドのみ)
#     modules/                カーネルモジュール(root12.img に同梱済み。参考)
#     SHA256SUMS, BUILDINFO.txt
#   依存: mipsel-linux-gnu-gcc、python3、qemu-user-static、debootstrap、dpkg-dev、debhelper、zopfli、sudo
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/../.." && pwd)"
OUT="${1:?使い方: $0 <出力ディレクトリ> [--vmajor N] [--vsub N]}"; shift
VMAJ=3; VSUB=0
while [ $# -gt 0 ]; do
  case "$1" in
    --vmajor) VMAJ="$2"; shift 2 ;;
    --vsub) VSUB="$2"; shift 2 ;;
    *) echo "不明な引数: $1" >&2; exit 1 ;;
  esac
done
mkdir -p "$OUT"; OUT="$(cd "$OUT" && pwd)"
SUDO="${SUDO:-sudo}"
SKIP=",${SKIP:-},"
want() { case "$SKIP" in *",$1,"*) return 1 ;; *) return 0 ;; esac; }
SPI_TEMPLATE="${SPI_TEMPLATE:-}"   # 公式 v2.60 の SPI ダンプ(自分の本体から取ったもの。配布しない)。BKNL 救援セグメントの雛形に使う
B="$OUT/build"; mkdir -p "$B" "$OUT/debs"
step() { echo; echo "================ $* ($(date +%H:%M:%S))"; }
# 配布物に、作った人・作った機械の名前を焼かない(カーネルのバナー、モジュールなど)。時刻は実行時のまま。
export KBUILD_BUILD_USER="${KBUILD_BUILD_USER:-nasne-build}"
export KBUILD_BUILD_HOST="${KBUILD_BUILD_HOST:-nasne-build}"

if want loader; then
  step "チェーンローダー(xcloader)"
  bash "$ROOT/scripts/chainloader/build.sh" "$B/loader" > "$B/loader.log" 2>&1 || { tail -20 "$B/loader.log"; exit 1; }
fi
if want miniroot; then
  step "自前 miniroot(nminit)"
  bash "$ROOT/scripts/miniroot/build.sh" "$B/miniroot" > "$B/miniroot.log" 2>&1 || { tail -20 "$B/miniroot.log"; exit 1; }
fi
if want installer; then
  step "インストーラー rootfs"
  bash "$ROOT/scripts/installer/build_installer.sh" "$B/installer" > "$B/installer.log" 2>&1 || { tail -20 "$B/installer.log"; exit 1; }
fi
if want kernel; then
  step "カーネル(配布ビルド: local.env を使わない。クリーンな .config から)"
  rm -rf "$B/initramfs" "$B/kernel"
  MINIROOT_INIT="$B/miniroot/nminit" bash "$ROOT/newkernel/initramfs/mk_root.sh" "$B/initramfs" conv >/dev/null
  NASNE_NO_LOCAL_ENV=1 INITRAMFS="$B/initramfs" OUT_DIR="$B/kernel" bash "$ROOT/newkernel/build.sh" > "$B/kernel.log" 2>&1 \
    || { tail -30 "$B/kernel.log"; exit 1; }
  cp "$B/kernel/vmlinux.bin" "$OUT/vmlinux.bin"
  # カーネル引数に開発環境の設定が焼かれていないこと
  # カーネル引数は DTB の bootargs に入る(newkernel/build.sh の @EXTRA_BOOTARGS@)。配布物には「rdinit=… print-fatal-signals=1」だけが
  # 入っているはず。ip= や netconsole= が付いていたら、local.env の自分の環境が混ざっている。
  # (strings | grep -q は pipefail で素通りするので、いったん変数に取る)
  BOOTARGS="$(strings -a "$OUT/vmlinux.bin" | grep -m1 'rdinit=/init' || true)"
  [ -n "$BOOTARGS" ] || { echo "エラー: カーネルの bootargs が見つかりません" >&2; exit 1; }
  case "$BOOTARGS" in
    *netconsole=*|*" ip="*) echo "エラー: カーネル引数に ip= か netconsole= が焼き込まれています(local.env が効いた?): $BOOTARGS" >&2; exit 1 ;;
  esac
  echo "カーネルの組み込み引数: '$BOOTARGS'"
fi
if want ko; then
  step "xcode4drv.ko(配布カーネルと対)とモジュール"
  XC_RELEASE=1 bash "$ROOT/newkernel/xc4drv/build.sh" "$B/kernel" > "$B/ko.log" 2>&1 || { tail -20 "$B/ko.log"; exit 1; }
  cp "$ROOT/newkernel/out/xcode4drv.ko" "$B/xcode4drv.ko"
  rm -rf "$B/modstage"
  make -C "$ROOT/newkernel/linux-6.12.112" O="$B/kernel" ARCH=mips CROSS_COMPILE=mipsel-linux-gnu- \
    INSTALL_MOD_PATH="$B/modstage" INSTALL_MOD_STRIP=1 modules_install >/dev/null 2>&1
  REL="$(ls "$B/modstage/lib/modules")"
  rm -f "$B/modstage/lib/modules/$REL/build" "$B/modstage/lib/modules/$REL/source"
  mkdir -p "$B/modstage/usr/lib"; mv "$B/modstage/lib/modules" "$B/modstage/usr/lib/modules"; rmdir "$B/modstage/lib"
fi
if want bknl; then
  step "BKNL 救援モード(配布ビルド)"
  [ -f "$SPI_TEMPLATE" ] || { echo "SPI_TEMPLATE に、公式 v2.60 の SPI ダンプ(自分の本体から取ったもの)を指定してください" >&2; exit 1; }
  bash "$ROOT/newkernel/rescue/build_dropbear_rescue.sh" "$B/dropbear" > "$B/dropbear.log" 2>&1 || { tail -20 "$B/dropbear.log"; exit 1; }
  bash "$ROOT/newkernel/rescue/build_bknl_rescue.sh" "$B/bknl" "$B/dropbear/dropbearmulti-rescue" "$SPI_TEMPLATE" > "$B/bknl.log" 2>&1 \
    || { tail -20 "$B/bknl.log"; exit 1; }
  cp "$B/bknl/BKNL_rescue.bin" "$OUT/bknl.bin"
fi
if want debs; then
  step "apt 用パッケージ(.deb。ビルドのみ、公開しない)"
  bash "$ROOT/scripts/newkernel/pkg/build_debs.sh" "$OUT/debs" "$B/xcode4drv.ko" "$OUT/vmlinux.bin" > "$B/debs.log" 2>&1 || { tail -20 "$B/debs.log"; exit 1; }
  # keyring(公開鍵のみのパッケージ)は apt 公開済みのものを使う(rootfs の構築に要る)
  [ -f "$OUT/debs/nasnebian-keyring_1.0_all.deb" ] || curl -fsSL -o "$OUT/debs/nasnebian-keyring_1.0_all.deb" \
    https://apt.markun.f5.si/pool/main/n/nasnebian-keyring/nasnebian-keyring_1.0_all.deb
fi
if want rootfs; then
  step "Debian 12 イメージ(debootstrap。十数分)"
  $SUDO rm -rf "$B/rootfs"
  $SUDO bash "$ROOT/scripts/newkernel/build_rootfs12_systemd.sh" "$B/rootfs" "$OUT/debs" "$B/modstage" > "$B/rootfs.log" 2>&1 \
    || { tail -30 "$B/rootfs.log"; exit 1; }
  $SUDO bash "$ROOT/scripts/newkernel/make_rootfs12_image.sh" "$B/rootfs" "$B/root12.img" 1024 >> "$B/rootfs.log" 2>&1
  $SUDO chown "$(id -u):$(id -g)" "$B/root12.img"
  gzip -9 -c "$B/root12.img" > "$OUT/root12.img.gz"
fi
if want krst; then
  step "KRST(debian.dlm) の組立"
  python3 "$ROOT/scripts/fromscratch/build_krst.py" --knl "$B/loader/xcloader.knl.bin" --rfs "$B/miniroot/miniroot.cpio.gz" \
    --dlm "$B/installer/installer.tar.gz" --vmajor "$VMAJ" --vsub "$VSUB" --out "$OUT/debian.dlm" --manifest "$OUT/debian.dlm.manifest.json"
  python3 "$ROOT/scripts/fromscratch/verify_krst.py" "$OUT/debian.dlm" 2>&1 | tail -5 || true
fi

step "チェックサムとビルド情報"
( cd "$OUT" && sha256sum debian.dlm vmlinux.bin bknl.bin root12.img.gz debs/*.deb 2>/dev/null > SHA256SUMS; cat SHA256SUMS )
{
  echo "built: $(date -u +%Y-%m-%dT%H:%M:%SZ)"
  echo "repo commit: $(git -C "$ROOT" rev-parse HEAD) $(git -C "$ROOT" diff --quiet && echo clean || echo DIRTY)"
  echo "KRST version: $VMAJ.$(printf %02d "$VSUB")"
  echo "kernel release: $(strings -a "$OUT/vmlinux.bin" 2>/dev/null | grep -m1 -o 'Linux version [^ ]*' || true)"
} > "$OUT/BUILDINFO.txt"
cat "$OUT/BUILDINFO.txt"
