#!/usr/bin/env bash
# xcode4drv.ko(Linux 6.12 向け)を、GPL ソースから作る。ファーム(Sony 由来の配列)はソースの一部で、再配布しないため、リポジトリには入れず、
# 公開されている AVDriver7GSP47.zip(scripts/fetch_gpl_sources.sh で取得)を展開して、パッチ(newkernel/xc4patches/)を当ててビルドする。
#   使い方: newkernel/xc4drv/build.sh [カーネルのビルドディレクトリ(既定 newkernel/out/new)]
#   注意: 配布用は必ず配布カーネルのビルドディレクトリ(例 <出力>/build/kernel)を渡すこと。既定の out/new は開発用カーネルで、そこで作った .ko は配布カーネルで open が EPERM になる(2026-12-22 に踏んだ)
#   前提: newkernel/build.sh でカーネルを作ってあること(MODULES=y、modules_prepare 済み、Module.symvers あり)
#   できるもの: newkernel/out/xcode4drv.ko
#   環境変数: XC_EXTRA(ccflags に足す定義。例 -DDEBUG_LINUX でドライバの診断出力)
#             XC_RELEASE=1(Release の nasne-xcode4drv 現行版=1.3 と同じソースで作る。1.2 を作るなら XC_RELEASE=1.2。newkernel/xc4patches/release/ のパッチと xc_compat-1.3.h を使う)
#             XC_RELEASE=1.1(Release v3.0/v3.0.1 の nasne-xcode4drv 1.1 と同じソース。release/ の 1.1 パッチと xc_compat.h)
set -euo pipefail
HERE="$(cd "$(dirname "$0")/.." && pwd)"; ROOT="$(cd "$HERE/.." && pwd)"
KOUT="${1:-$HERE/out/new}"
KSRC="$HERE/linux-6.12.112"
ZIP="$ROOT/gpl_src/AVDriver7GSP47.zip"
W="$HERE/xc4build"
SUB=xc4drv/xcodedriver_src/Kernel_Src
[ -f "$ZIP" ] || bash "$ROOT/scripts/fetch_gpl_sources.sh" >/dev/null
if [ ! -d "$W/$SUB/kdrv" ]; then
  rm -rf "$W"; mkdir -p "$W"
  ( cd "$W" && unzip -oq "$ZIP" 'xc4drv/xcodedriver_src/*' && cd xc4drv/xcodedriver_src && tar xjf XC4_AVDriver_Src_20140709.tar.bz2 )
  if [ "${XC_RELEASE:-0}" != 0 ]; then
    XCV="$XC_RELEASE"; [ "$XCV" = 1 ] && XCV=1.3
    patch -p1 -s -d "$W/$SUB" < "$HERE/xc4patches/release/xcode4drv-6.12-nasnebian-$XCV.patch"
  else
    patch -p1 -s -d "$W/$SUB" < "$HERE/xc4patches/xcode4drv-6.12.patch"
  fi
fi
COMPAT_DIR="$HERE/xc4drv"
if [ "${XC_RELEASE:-0}" != 0 ]; then
  XCV="$XC_RELEASE"; [ "$XCV" = 1 ] && XCV=1.3
  XCH=xc_compat-$XCV.h; [ "$XCV" = 1.1 ] && XCH=xc_compat.h
  COMPAT_DIR="$W/compat"; rm -rf "$COMPAT_DIR"; mkdir -p "$COMPAT_DIR"
  cp "$HERE"/xc4drv/* "$COMPAT_DIR"/; cp "$HERE/xc4patches/release/$XCH" "$COMPAT_DIR/xc_compat.h"
fi
K="$W/$SUB/kdrv"
sed "s#@XC_COMPAT_DIR@#$COMPAT_DIR#; s#@XC_EXTRA@#${XC_EXTRA:-}#" "$HERE/xc4drv/Kbuild.in" > "$K/Kbuild"
# モジュールのビルドに要る生成物(scripts/module.lds など)。カーネル本体のビルド(vmlinux)だけでは作られない
make -C "$KSRC" O="$KOUT" ARCH=mips CROSS_COMPILE=mipsel-linux-gnu- -j"$(nproc)" modules_prepare >/dev/null
[ -f "$KOUT/Module.symvers" ] || make -C "$KSRC" O="$KOUT" ARCH=mips CROSS_COMPILE=mipsel-linux-gnu- -j"$(nproc)" modules >/dev/null
make -C "$KSRC" O="$KOUT" M="$K" ARCH=mips CROSS_COMPILE=mipsel-linux-gnu- -j"$(nproc)" modules
[ -f "$K/xcode4drv.ko" ] || { echo "xcode4drv.ko ができませんでした(上のエラーを見てください)" >&2; exit 1; }
cp "$K/xcode4drv.ko" "$HERE/out/xcode4drv.ko"
ls -l "$HERE/out/xcode4drv.ko"
