#!/usr/bin/env bash
# packaging/ のソースから、Nasnebian の mipsel パッケージ(.deb)を作る。公開(apt リポジトリへの追加)は別作業。
#   使い方: scripts/newkernel/pkg/build_debs.sh <出力ディレクトリ> [xcode4drv.ko のパス(既定 newkernel/out/xcode4drv.ko)]
#   nasne-xcode4drv は、カーネル(newkernel/build.sh)と対でビルドした .ko を入れる。
#   nasne-kernel は第 3 引数の vmlinux.bin(省略時は作らない)を入れる。
#   nasne-tools は、ledctl・i2cx・mtdtool を debian/rules でクロスビルドする(freestanding)。
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/../../.." && pwd)"
OUTD="$(mkdir -p "${1:?出力ディレクトリ}" && cd "$1" && pwd)"
KO="${2:-$ROOT/newkernel/out/xcode4drv.ko}"
KB="${3:-}"
WORK="$(mktemp -d)"; trap 'rm -rf "$WORK"' EXIT
[ -f "$KO" ] || { echo "$KO がありません(newkernel/xc4drv/build.sh)" >&2; exit 1; }
command -v dpkg-buildpackage >/dev/null || { echo "dpkg-dev, debhelper が必要です" >&2; exit 1; }

build() {   # build <パッケージ名> : packaging/<名前> を作業コピーしてビルド
  local p="$1"
  rm -rf "$WORK/$p"; cp -a "$ROOT/packaging/$p" "$WORK/$p"
  case "$p" in
    nasne-xcode4drv) cp "$KO" "$WORK/$p/xcode4drv.ko" ;;
    nasne-kernel) cp "$KB" "$WORK/$p/vmlinux.bin" ;;
    nasne-system) cp "$ROOT/scripts/watchdog/nasne-powerbtn" "$WORK/$p/nasne-powerbtn.init" ;;
    nasne-recpt1)   # ソースは packaging/nasne-recpt1/ のコピーが正。開発の作業コピー(scripts/userspace_tools/)と食い違っていたら知らせる
      if [ -f "$ROOT/scripts/userspace_tools/nasne_recpt1.c" ] && ! cmp -s "$ROOT/scripts/userspace_tools/nasne_recpt1.c" "$ROOT/packaging/nasne-recpt1/nasne_recpt1.c"; then
        echo "注意: scripts/userspace_tools/nasne_recpt1.c と packaging/nasne-recpt1/nasne_recpt1.c が違います(パッケージは後者でビルド)" >&2
      fi ;;   # packaging と同じ内容を保つ
  esac
  ( cd "$WORK/$p" && dpkg-buildpackage -a mipsel -d -b -uc -us >/dev/null 2>&1 ) || { echo "$p のビルドに失敗" >&2; ( cd "$WORK/$p" && dpkg-buildpackage -a mipsel -d -b -uc -us 2>&1 | tail -15 ) >&2; exit 1; }
  mv "$WORK"/${p}_*.deb "$OUTD/"
}
build nasne-system
build nasne-tools
build nasne-recpt1
build nasne-xcode4drv
[ -n "$KB" ] && { [ -f "$KB" ] || { echo "$KB がありません" >&2; exit 1; }; build nasne-kernel; }
ls -l "$OUTD"/*.deb
