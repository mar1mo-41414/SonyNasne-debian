#!/bin/sh
# mirakc の依存の tower-http 0.7.x は、32bit MIPS に無い AtomicU64(レート制限の時刻用)を使う。
# AtomicU32 に置き換えたコピーを作り、mirakc の [patch.crates-io] で差し替える。
#   使い方: patch-tower-http.sh <mirakc のソース> <作業ディレクトリ>
# レジストリから取り出すので、先に cargo fetch が済んでいること(CARGO_HOME を揃える)。
set -eu
SRC=$1
OUT=$2
n=$(ls -d "${CARGO_HOME:?CARGO_HOME が要る}"/registry/src/*/tower-http-0.7.* 2>/dev/null | wc -l)
[ "$n" -eq 1 ] || { echo "tower-http 0.7.x がレジストリに $n 個(1 個のはず)" >&2; exit 1; }
rm -rf "$OUT/tower-http"
mkdir -p "$OUT/tower-http"
cp -r "$CARGO_HOME"/registry/src/*/tower-http-0.7.*/. "$OUT/tower-http/"
f="$OUT/tower-http/src/macros.rs"
sed -i 's/AtomicU64/AtomicU32/g; s/\.as_secs();$/.as_secs() as u32;/; s/interval\.as_secs())/interval.as_secs() as u32)/' "$f"
grep -q AtomicU32 "$f" || { echo "tower-http の置換が効いていない" >&2; exit 1; }
# [patch.crates-io] が無い版もあるので、無ければ末尾に作る
if ! grep -q '^tower-http = { path' "$SRC/Cargo.toml"; then
  if grep -q '^\[patch.crates-io\]' "$SRC/Cargo.toml"; then
    sed -i "/^\[patch.crates-io\]/a tower-http = { path = \"$OUT/tower-http\" }" "$SRC/Cargo.toml"
  else
    printf '\n[patch.crates-io]\ntower-http = { path = "%s" }\n' "$OUT/tower-http" >> "$SRC/Cargo.toml"
  fi
fi
