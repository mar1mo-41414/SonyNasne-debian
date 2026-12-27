#!/bin/bash
# return_ofw.sh の「NV(旧 HDD 無しの換装)」の段階(入力の検査 + 2b の書き込み)を、偽の mtdtool(ファイルを NV に見立てる)で試験する。
# 実機と同じ busybox の ash で動かす。return_ofw.sh から該当の部分を切り出して実行するので、スクリプトの編集がそのまま試験される。
# 使い方: bash scripts/ofwreturn/test_return_nv.sh
set -u
HERE=$(cd "$(dirname "$0")" && pwd)
SH=${SH:-$(command -v busybox >/dev/null && echo "busybox sh" || echo sh)}
SCRIPT="$HERE/return_ofw.sh"
W=$(mktemp -d); trap 'rm -rf "$W"' EXIT
NVSZ=3080192
pass=0; fail=0
ok()  { pass=$((pass+1)); }
ng()  { fail=$((fail+1)); echo "NG: $*"; }

# 切り出し: 共通の関数(log / sha_of / have_state / set_state)、NV の検査、2b の書き込み
sed -n '/^log() {/,/^set_state()/p' "$SCRIPT" > "$W/funcs.sh"
sed -n '/^# NV(旧 HDD 無しの換装): 同梱の/,/^fi$/p' "$SCRIPT" > "$W/check.sh"
sed -n '/^# ---------- 2b\. NV/,/^# ---------- 3\. SPI/p' "$SCRIPT" | sed '$d' > "$W/write.sh"
[ -s "$W/check.sh" ] && [ -s "$W/write.sh" ] || { echo "NG: スクリプトから該当の部分を切り出せない"; exit 1; }

# 偽の mtdtool: dump <dev> <off> <len> <out> / flash <dev> <off> <file>(dev はファイル。flash は 64KB 切り上げで消去(0xff)して書く)。FAULT=1 のとき、途中(2 ブロック目)で止まる
cat > "$W/mtdtool" <<'FAKE'
#!/bin/sh
case "$1" in
dump) dd if="$2" of="$5" bs=65536 skip=$(( $3 / 65536 )) count=$(( $4 / 65536 )) 2>/dev/null; echo "dumped";;
flash) sz=$(stat -c %s "$4"); blocks=$(( (sz + 65535) / 65536 ))
  if [ -n "$FAULT" ]; then
     # 電源断の模擬: 先頭 2 ブロックだけ書いて失敗(残りは消去済みの 0xff)
     head -c $(( 65536 * 2 )) "$4" | dd of="$2" bs=65536 conv=notrunc 2>/dev/null
     head -c $(( 65536 * (blocks - 2) )) /dev/zero | tr '\0' '\377' | dd of="$2" bs=65536 seek=2 conv=notrunc 2>/dev/null
     exit 7
  fi
  dd if="$4" of="$2" bs=65536 conv=notrunc 2>/dev/null; echo "flashed";;
esac
FAKE
chmod +x "$W/mtdtool"

mkimg() {  # mkimg <出力> <種> : NV に見立てたランダムなイメージ
  head -c $NVSZ /dev/zero | tr '\0' "$2" > "$1"
}
mkimg "$W/orig.bin" 'A'; mkimg "$W/new.bin" 'B'; mkimg "$W/other.bin" 'C'
sha() { sha256sum "$1" | cut -d' ' -f1; }
ORIG=$(sha "$W/orig.bin"); NEW=$(sha "$W/new.bin")

# シナリオを 1 つ実行する。引数: 名前 / NV の初期イメージ / 事前に置く(1)か / 事前の状態(nv を済みにするか 0/1) / バックアップを事前に置くか(0/1) / FAULT
run() {
  local name=$1 nvimg=$2 haveback=$4 donestate=$3 fault=$5
  local d="$W/$name"; mkdir -p "$d/D/spi_backup" "$d/RET"
  cp "$nvimg" "$d/nv.dev"
  cp "$W/new.bin" "$d/RET/nv_new.bin"
  printf '%s nv_new.bin\n' "$NEW" > "$d/RET/SUMS"
  [ "$haveback" = 1 ] && cp "$W/orig.bin" "$d/D/spi_backup/nv_before_hddfix.bin"
  [ "$donestate" = 1 ] && echo nv > "$d/D/.ofw-return-state"
  cat > "$d/run.sh" <<RUN
D="$d/D"; RET="$d/RET"; MTDTOOL="$W/mtdtool"; MTD_NV_DEV="$d/nv.dev"
STATE="\$D/.ofw-return-state"; LOGF="\$D/ofw-return.log"
NV_ORIG_SHA256="$ORIG"; NV_NEW_SHA256="$NEW"
FAULT="$fault"; export FAULT
. "$W/funcs.sh"
fail() { echo "FAIL: \$*"; exit 9; }
. "$W/check.sh"
. "$W/write.sh"
echo "END"
RUN
  $SH "$d/run.sh" > "$d/out.txt" 2>&1
  echo $? > "$d/rc"
}
rcof() { cat "$W/$1/rc"; }
nvsha() { sha "$W/$1/nv.dev"; }

# 1. 正常: 元の NV → 新しい NV。バックアップが元の NV、状態が nv、NV が新しい
run s1 "$W/orig.bin" 0 0 ""
[ "$(rcof s1)" = 0 ] && [ "$(nvsha s1)" = "$NEW" ] && ok || ng "s1: 書き込み(rc=$(rcof s1))"
[ "$(sha "$W/s1/D/spi_backup/nv_before_hddfix.bin")" = "$ORIG" ] && ok || ng "s1: 元の NV のバックアップ"
grep -qx nv "$W/s1/D/.ofw-return-state" && ok || ng "s1: 状態 nv"
# 2. 再実行(状態あり): 何も書かない(NV が別の内容でも触らない)
run s2 "$W/other.bin" 1 0 ""
[ "$(rcof s2)" = 0 ] && [ "$(nvsha s2)" = "$(sha "$W/other.bin")" ] && grep -q "済み(スキップ)" "$W/s2/D/ofw-return.log" && ok || ng "s2: 済みなのに触った(rc=$(rcof s2))"
# 3. 書き込みの途中で電源断 → 次の起動(バックアップあり・NV は中途半端)で、最初から書き直して完了
run s3a "$W/orig.bin" 0 0 1
[ "$(rcof s3a)" = 9 ] && [ "$(nvsha s3a)" != "$NEW" ] && ok || ng "s3a: 途中で止まる模擬(rc=$(rcof s3a))"
cp "$W/s3a/nv.dev" "$W/half.bin"; cp "$W/s3a/D/spi_backup/nv_before_hddfix.bin" "$W/half_bk.bin"
run s3b "$W/half.bin" 0 1 ""
[ "$(rcof s3b)" = 0 ] && [ "$(nvsha s3b)" = "$NEW" ] && ok || ng "s3b: 再開して書き直し(rc=$(rcof s3b)): $(tail -2 "$W/s3b/out.txt" | tr '\n' ' ')"
# 4. 準備のあとで NV が変わっていた(バックアップも無い)→ 何も書かずに止まる
run s4 "$W/other.bin" 0 0 ""
[ "$(rcof s4)" = 9 ] && [ "$(nvsha s4)" = "$(sha "$W/other.bin")" ] && grep -q "準備したときの NV" "$W/s4/out.txt" && ok || ng "s4: 想定外の NV を書き換えた/止まらなかった(rc=$(rcof s4))"
# 5. 既に新しい NV が書かれている(状態だけ無い)→ 書き直さず、状態だけ付ける
run s5 "$W/new.bin" 0 0 ""
[ "$(rcof s5)" = 0 ] && [ "$(nvsha s5)" = "$NEW" ] && grep -qx nv "$W/s5/D/.ofw-return-state" && ! [ -f "$W/s5/D/spi_backup/nv_before_hddfix.bin" ] && ok || ng "s5: (rc=$(rcof s5))"
# 6. 同梱物 nv_new.bin が改ざんされている(SHA-256 不一致)→ 何も書かずに止まる
run s6 "$W/orig.bin" 0 0 ""   # 先に正常な構成を作ってから差し替える
cp "$W/other.bin" "$W/s6/RET/nv_new.bin"; cp "$W/orig.bin" "$W/s6/nv.dev"; rm -f "$W/s6/D/.ofw-return-state" "$W/s6/D/spi_backup/nv_before_hddfix.bin"
$SH "$W/s6/run.sh" > "$W/s6/out.txt" 2>&1; echo $? > "$W/s6/rc"
[ "$(rcof s6)" = 9 ] && [ "$(nvsha s6)" = "$ORIG" ] && grep -q "nv_new.bin の SHA-256 が違う" "$W/s6/out.txt" && ok || ng "s6: 改ざんを検出できない(rc=$(rcof s6))"
# 7. NV_NEW_SHA256 が無い(NV を扱わない通常の戻し)→ 何もしない
d="$W/s7"; mkdir -p "$d/D" "$d/RET"; cp "$W/other.bin" "$d/nv.dev"
cat > "$d/run.sh" <<RUN
D="$d/D"; RET="$d/RET"; MTDTOOL="$W/mtdtool"; MTD_NV_DEV="$d/nv.dev"; STATE="\$D/.s"; LOGF="\$D/l"
NV_NEW_SHA256=""; NV_ORIG_SHA256=""
. "$W/funcs.sh"; fail() { echo "FAIL: \$*"; exit 9; }
. "$W/check.sh"; . "$W/write.sh"; echo "NV_FIX=\$NV_FIX"
RUN
$SH "$d/run.sh" > "$d/out.txt" 2>&1; echo $? > "$d/rc"
[ "$(rcof s7)" = 0 ] && grep -qx "NV_FIX=0" "$d/out.txt" && [ "$(nvsha s7)" = "$(sha "$W/other.bin")" ] && ok || ng "s7: NV を扱わないはずが動いた"

echo "結果: ${pass} 項目 OK、${fail} 項目 NG($SH)"
[ "$fail" = 0 ]
