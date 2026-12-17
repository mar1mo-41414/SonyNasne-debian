#!/bin/bash
# 救援ブート S1 用 dropbear (dropbearmulti) のビルド。
# musl 静的リンクにする理由: glibc 静的だと 1.1MB を超えて KNL スロットに収まらない
# (実測は docs/claude/2026-11-22-rescue-boot-s1.md)。
# 使い方: ./build_dropbear_rescue.sh <作業ディレクトリ>
#   作業ディレクトリにツールチェーンとソースを取り、dropbearmulti-rescue を作る。
set -eu
HERE="$(cd "$(dirname "$0")" && pwd)"
WORK="${1:?usage: build_dropbear_rescue.sh <workdir>}"
mkdir -p "$WORK"
cd "$WORK"

DB_VER=2025.88
DB_TGZ="dropbear-${DB_VER}.tar.bz2"
DB_URL="https://matt.ucc.asn.au/dropbear/releases/${DB_TGZ}"
DB_SHA256=783f50ea27b17c16da89578fafdb6decfa44bb8f6590e5698a4e4d3672dc53d4   # 配布元 SHA256SUM.asc と一致(2026-12-18 確認。旧記載は誤記)
MUSL_TGZ=mipsel-linux-musl-cross.tgz
MUSL_URL="https://musl.cc/${MUSL_TGZ}"
MUSL_SHA256=82626533bf7e677c225e7cbedf1d5b0d6bc60c3daaf28249e54f0eb805d89b13

[ -f "$DB_TGZ" ] || curl -fsSL -o "$DB_TGZ" "$DB_URL"
echo "$DB_SHA256  $DB_TGZ" | sha256sum -c -
[ -f "$MUSL_TGZ" ] || curl -fsSL -o "$MUSL_TGZ" "$MUSL_URL"
echo "$MUSL_SHA256  $MUSL_TGZ" | sha256sum -c -
[ -d mipsel-linux-musl-cross ] || tar xzf "$MUSL_TGZ"
[ -d "dropbear-${DB_VER}" ] || tar xjf "$DB_TGZ"
cd "dropbear-${DB_VER}"
# 予備パスワード(2026-12-18): crypt() を使わず、救援 init が RAM に書く機体固有値(MAC の 12 桁 16 進)と照合する差し替えパッチ。
# 新しい展開ツリーにだけ当てる(適用済みなら飛ばす)
if ! grep -q RESCUE_PW_FILE src/svr-authpasswd.c; then
  patch -p1 < "$HERE/dropbear-rescue-pw.patch"
fi

cat > localoptions.h <<'EOF'
/* rescue build: pubkey + 予備パスワード(MAC 由来、パッチ済み)、ed25519 host/user keys、curve25519 kex only */
#define DROPBEAR_SVR_PASSWORD_AUTH 1
#define DROPBEAR_SVR_PUBKEY_AUTH 1
#define DROPBEAR_RSA 0
#define DROPBEAR_DSS 0
#define DROPBEAR_ECDSA 0
#define DROPBEAR_ED25519 1
#define DROPBEAR_ED448 0
#define DROPBEAR_CURVE25519 1
#define DROPBEAR_ECDH 0
#define DROPBEAR_DH_GROUP1 0
#define DROPBEAR_DH_GROUP14 0
#define DROPBEAR_DH_GROUP16 0
#define DROPBEAR_DH_GROUP14_SHA256 0
#define DROPBEAR_3DES 0
#define DROPBEAR_BLOWFISH 0
#define DROPBEAR_TWOFISH 0
#define DROPBEAR_AES_CBC 0
#define DROPBEAR_ENABLE_CTR_MODE 0
#define DROPBEAR_ENABLE_GCM_MODE 0
#define DROPBEAR_ENABLE_CBC_MODE 0
#define DROPBEAR_SVR_LOCALTCPFWD 0
#define DROPBEAR_SVR_REMOTETCPFWD 0
#define DROPBEAR_SVR_LOCALSTREAMFWD 0
#define DROPBEAR_SHA1_HMAC 0
#define DROPBEAR_MD5_HMAC 0
#define DROPBEAR_SVR_AGENTFWD 0
#define DROPBEAR_X11FWD 0
#define DROPBEAR_SMALL_CODE 1
#define DROPBEAR_SNTRUP761 0
#define DROPBEAR_MLKEM768 0
EOF

export PATH="$WORK/mipsel-linux-musl-cross/bin:$PATH"
export CC=mipsel-linux-musl-gcc
export CFLAGS="-Os -ffunction-sections -fdata-sections"
./configure --host=mipsel-linux-musl \
  --disable-zlib --disable-utmp --disable-utmpx --disable-wtmp --disable-wtmpx \
  --disable-pututline --disable-pututxline --disable-syslog
make MULTI=1 PROGRAMS="dropbear dropbearkey" LDFLAGS="-static -Wl,--gc-sections"
mipsel-linux-musl-strip -o "$WORK/dropbearmulti-rescue" dropbearmulti
ls -l "$WORK/dropbearmulti-rescue"
sha256sum "$WORK/dropbearmulti-rescue"
