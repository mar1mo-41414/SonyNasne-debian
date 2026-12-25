#!/bin/bash
# nasne-mirakc の .deb とソースパッケージ(.dsc)を作る。PC(x86_64 の Linux)に Docker があればよい。
# nasne 上ではビルドしない。約 10 分(初回は依存クレートの取得で、もう少しかかる)。
#
#   ./build.sh [作業ディレクトリ]      # 既定: ./work
#   → <作業>/nasne-mirakc_<版>_mipsel.deb、nasne-mirakc_<版>.dsc、.orig.tar.xz、.debian.tar.xz ができる
#
# 流れ: 上流の mirakc と mirakc-arib(サブモジュール込み)を取得 → .git を除いて orig tarball にする →
#       debian/ を重ねる → Docker の中で dpkg-buildpackage(debian/rules が、クロスビルドの全部をやる)。
# 上流の版は MIRAKC_TAG / ARIB_TAG で指定する(既定は、上流が安定版の Docker イメージで組にして使っているもの)。
set -euo pipefail
HERE=$(cd "$(dirname "$0")" && pwd)
W=$(realpath -m "${1:-$HERE/work}")
MIRAKC_TAG=${MIRAKC_TAG:-3.4.97}
ARIB_TAG=${ARIB_TAG:-0.24.5}
RUST_TOOLCHAIN=${RUST_TOOLCHAIN:-nightly-2026-12-24}
VER=$(sed -n '1s/^nasne-mirakc (\(.*\)-[^-]*) .*/\1/p' "$HERE/debian/changelog")
[ "$VER" = "$MIRAKC_TAG" ] || { echo "debian/changelog の上流版($VER)と MIRAKC_TAG($MIRAKC_TAG)が違います" >&2; exit 1; }
ORIG="$W/nasne-mirakc_$VER.orig.tar.xz"
SRC="$W/nasne-mirakc-$VER"
mkdir -p "$W/cargo-home"

if [ ! -f "$ORIG" ]; then
  T=$(mktemp -d "$W/fetch.XXXXXX")
  git -c advice.detachedHead=false clone -q --depth 1 --branch "$MIRAKC_TAG" https://github.com/mirakc/mirakc.git "$T/mirakc"
  git -c advice.detachedHead=false clone -q --depth 1 --branch "$ARIB_TAG" --recursive --shallow-submodules https://github.com/mirakc/mirakc-arib.git "$T/mirakc-arib"
  MT=$(git -C "$T/mirakc" log -1 --format=%ct)
  find "$T" -name .git -prune -exec rm -rf {} +
  # rapidjson の bin/jsonchecker(試験データ)だけが JSON ライセンス(「悪事に使うな」条項。GPL・MIT と両立しない)。
  # ライブラリ(ヘッダ)の MIT の対象ではなく、ビルドにも使わない。rapidjson の license.txt も「これを除けば足りる」と書いているので、ソースから除く。
  rm -rf "$T/mirakc-arib/vendor/rapidjson/bin/jsonchecker"
  tar --sort=name --owner=0 --group=0 --numeric-owner --mtime="@$MT" \
      --transform "s,^\./,nasne-mirakc-$VER/," -C "$T" -cJf "$ORIG" ./mirakc ./mirakc-arib
  rm -rf "$T"
fi

rm -rf "$SRC"
mkdir -p "$SRC"
tar -xJf "$ORIG" -C "$SRC" --strip-components=1
cp -r "$HERE/debian" "$SRC/debian"

docker build -q -t nasne-mirakc-pkg:1 --build-arg RUST_TOOLCHAIN="$RUST_TOOLCHAIN" "$HERE" >/dev/null
docker run --rm --user "$(id -u):$(id -g)" -e HOME=/tmp -e CARGO_HOME=/cargo-home \
  -e RUST_TOOLCHAIN="$RUST_TOOLCHAIN" \
  -v "$W:/w" -v "$W/cargo-home:/cargo-home" -w "/w/nasne-mirakc-$VER" \
  nasne-mirakc-pkg:1 dpkg-buildpackage -a mipsel -d -us -uc

ls -la "$W"/nasne-mirakc_* 2>/dev/null
