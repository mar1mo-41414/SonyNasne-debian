#!/usr/bin/env bash
# 配布用の Debian 12 (bookworm, mipsel) の rootfs を、systemd を PID1 にして作る(2026-12-18 方針)。
#   中身: Debian の最小構成 + systemd + sshd + ネットワーク(ifupdown/dhclient)、nasne を動かす最小限の部品(nasne-system:
#   MCU ウォッチドッグ確認・LED・状態ページ・電源ボタン・電源断・時刻同期、nasne-xcode4drv:ドライバ、nasne-tools:ledctl 等)。
#   TV 関連(nasne-recpt1、tvheadend、Mirakurun、EPGStation など)は同梱しない。利用者が apt で入れる。
#   使い方: sudo scripts/newkernel/build_rootfs12_systemd.sh <出力ディレクトリ> <debs ディレクトリ> [カーネルモジュールのステージ(usr/lib/modules を含む)]
#     debs ディレクトリに nasne-system / nasne-xcode4drv / nasne-tools / nasnebian-keyring の .deb を置く
#     (packaging/ から scripts/newkernel/pkg/build_debs.sh で作る。公開済みの apt のものでもよいが、xcode4drv は
#      このカーネルのビルドと対でなければならない)。
#   公開鍵は入れない(利用者の鍵は、インストーラーが stamp された鍵から /root/.ssh/authorized_keys へ置く)。
#   完了の印(/etc/nasne-rootfs-ready)も入れない(インストーラーが p3 へ書き終えた最後に置く)。
# 注意: bookworm の mipsel はセキュリティ更新の対象外(docs/19 §6)。
set -euo pipefail
OUT="${1:?使い方: $0 <出力ディレクトリ> <debs ディレクトリ> [モジュールのステージ]}"
DEBS="${2:?debs ディレクトリ}"
MODS="${3:-}"
MIRROR="${MIRROR:-http://deb.debian.org/debian}"
[ "$(id -u)" -eq 0 ] || { echo "root が必要です" >&2; exit 1; }
command -v debootstrap >/dev/null || { echo "debootstrap が必要です" >&2; exit 1; }
QEMU_MIPS=$(command -v qemu-mipsel-static || command -v qemu-mipsel || true)
[ -n "$QEMU_MIPS" ] || { echo "qemu-mipsel-static (または qemu-mipsel) が必要です" >&2; exit 1; }
for p in nasne-system nasne-xcode4drv nasne-tools nasnebian-keyring; do
  ls "$DEBS"/${p}_*.deb >/dev/null 2>&1 || { echo "$DEBS に ${p}_*.deb がありません" >&2; exit 1; }
done
umount_all() { for m in dev/pts dev proc sys; do while mountpoint -q "$OUT/$m"; do umount "$OUT/$m" || break; done; done; }
trap umount_all EXIT

INCLUDE=systemd,systemd-sysv,udev,dbus,openssh-server,ifupdown,isc-dhcp-client,iproute2,iputils-ping,procps,kmod,ethtool,less,vim-tiny,ca-certificates,hdparm,smartmontools,fake-hwclock,ntpsec-ntpdate,perl-base,gnupg,apt-utils,netbase,tzdata

if [ -z "${SKIP_DEBOOTSTRAP:-}" ]; then      # SKIP_DEBOOTSTRAP=1: 既にある $OUT のツリーに、設定以降をやり直す(開発用)
echo "=== 1st stage ==="
debootstrap --foreign --arch=mipsel --variant=minbase --include="$INCLUDE" bookworm "$OUT" "$MIRROR"
cp "$QEMU_MIPS" "$OUT/usr/bin/qemu-mipsel-static"
echo "=== 2nd stage ==="
chroot "$OUT" /debootstrap/debootstrap --second-stage
else
cp "$QEMU_MIPS" "$OUT/usr/bin/qemu-mipsel-static"
fi
mount -t proc proc "$OUT/proc"; mount -t sysfs sysfs "$OUT/sys"; mount --bind /dev "$OUT/dev"

echo "=== 設定 ==="
echo nasne > "$OUT/etc/hostname"
printf '127.0.0.1\tlocalhost\n127.0.1.1\tnasne\n' > "$OUT/etc/hosts"
cat > "$OUT/etc/network/interfaces" <<'EON'
auto lo
iface lo inet loopback
auto eth0
iface eth0 inet dhcp
EON
# fstab。ルートは p3(/dev/sda3、ext4)そのもの(initramfs が直接マウントする。2026-12-18 方針)。fsck の順番は 0(ルートは
# ジャーナルの再生だけで足りる。起動時に e2fsck は走らせない)。/tmp は tmpfs
printf '/dev/sda3 / ext4 defaults,noatime,errors=remount-ro 0 0\nproc /proc proc defaults 0 0\nsysfs /sys sysfs defaults 0 0\ntmpfs /tmp tmpfs defaults,size=64m 0 0\n' > "$OUT/etc/fstab"
mkdir -p "$OUT/data"      # 録画などの置き場(p3 全体がルートなので、ここは普通のディレクトリ)
# 初回起動で、ファイルシステムを p3 いっぱいまで広げる(配布イメージは 1GiB。ext4 はマウントしたまま拡張できる)
install -D -m 755 /dev/stdin "$OUT/usr/local/sbin/nasne-growfs" <<'EOG'
#!/bin/sh
# 初回起動のルートファイルシステム拡張。ルートが /dev/sda3 のときだけ、p3 いっぱいまで広げ、予約ブロックを 1% に下げる
MARK=/var/lib/nasne/rootfs-grown
[ -e "$MARK" ] && exit 0
SRC=$(findmnt -no SOURCE /)
[ "$SRC" = /dev/sda3 ] || { echo "root is $SRC, not /dev/sda3: nothing to grow"; exit 0; }
resize2fs /dev/sda3 || exit 1
tune2fs -m 1 /dev/sda3 >/dev/null 2>&1
mkdir -p /var/lib/nasne; date > "$MARK"
EOG
cat > "$OUT/etc/systemd/system/nasne-growfs.service" <<'EOU'
[Unit]
Description=Grow the root filesystem to fill the partition (first boot only)
ConditionPathExists=!/var/lib/nasne/rootfs-grown
After=systemd-remount-fs.service local-fs.target

[Service]
Type=oneshot
ExecStart=/usr/local/sbin/nasne-growfs
RemainAfterExit=yes

[Install]
WantedBy=multi-user.target
EOU
chroot "$OUT" systemctl enable nasne-growfs.service >/dev/null 2>&1 || true
# ジャーナルは RAM(HDD への書き込みを増やさない。必要なら /var/log/journal を作れば永続化される)
mkdir -p "$OUT/etc/systemd/journald.conf.d"
printf '[Journal]\nStorage=volatile\nRuntimeMaxUse=16M\n' > "$OUT/etc/systemd/journald.conf.d/nasne.conf"
# コンソールが無い(画面・シリアルなし)ので getty は起動しない
chroot "$OUT" systemctl mask getty@.service serial-getty@.service getty-static.service >/dev/null 2>&1 || true
# ネットワーク待ちは ifupdown(networking.service)に任せる。networkd/resolved は使わない
chroot "$OUT" systemctl disable systemd-networkd.service systemd-networkd-wait-online.service systemd-resolved.service >/dev/null 2>&1 || true
# 画面が無いので graphical ではなく multi-user を既定にする。LVM が無いので e2scrub は不要(起動が約 8 秒伸びる)
chroot "$OUT" systemctl set-default multi-user.target >/dev/null 2>&1
chroot "$OUT" systemctl mask e2scrub_reap.service e2scrub_all.timer e2scrub_all.service >/dev/null 2>&1 || true
# 日本向けの機器なので既定のタイムゾーンは JST(時計の同期は nasne-system の nasne-time-sync)
ln -sf /usr/share/zoneinfo/Asia/Tokyo "$OUT/etc/localtime"; echo Asia/Tokyo > "$OUT/etc/timezone"
# sshd: root は鍵のみ(パスワードは設定しない)
chroot "$OUT" systemctl enable ssh.service >/dev/null 2>&1 || true
# root のパスワードはロックしたまま(鍵はインストーラーが置く)
mkdir -p "$OUT/root/.ssh"; chmod 700 "$OUT/root/.ssh"

echo "=== apt(Nasnebian)と nasne の部品 ==="
mkdir -p "$OUT/usr/share/keyrings" "$OUT/etc/apt/sources.list.d" "$OUT/etc/apt/apt.conf.d" "$OUT/tmp/debs"
cp "$DEBS"/nasnebian-keyring_*.deb "$DEBS"/nasne-system_*.deb "$DEBS"/nasne-xcode4drv_*.deb "$DEBS"/nasne-tools_*.deb "$OUT/tmp/debs/"
# nasne-kernel(カーネルの更新用)と nasne-recpt1(地デジ・BS/CS の配信)も最初から入れる(apt upgrade の対象にするため。chroot では何もしない)
for p in nasne-kernel nasne-recpt1; do cp "$DEBS"/${p}_*.deb "$OUT/tmp/debs/" 2>/dev/null || true; done
echo 'deb [signed-by=/usr/share/keyrings/nasnebian-archive-keyring.gpg] https://apt.markun.f5.si nasne-bookworm main' > "$OUT/etc/apt/sources.list.d/nasnebian.list"
echo 'APT::Architectures { "mipsel"; };' > "$OUT/etc/apt/apt.conf.d/99nasnebian-architectures"
# 先に鍵を入れる(これが無いと Nasnebian の InRelease を検証できない)。依存(perl 等)は Debian のミラーから、nasne のものはローカルの deb から
chroot "$OUT" sh -c 'dpkg -i /tmp/debs/nasnebian-keyring_*.deb'
chroot "$OUT" env DEBIAN_FRONTEND=noninteractive apt-get update -o Acquire::Check-Valid-Until=false >/dev/null
chroot "$OUT" sh -c 'DEBIAN_FRONTEND=noninteractive apt-get install -y --no-install-recommends /tmp/debs/nasne-xcode4drv_*.deb /tmp/debs/nasne-tools_*.deb /tmp/debs/nasne-system_*.deb $(ls /tmp/debs/nasne-kernel_*.deb /tmp/debs/nasne-recpt1_*.deb 2>/dev/null | tr "\n" " ")'
rm -rf "$OUT/tmp/debs"

# カーネルのモジュール(USB 等)。Debian 12 の / は usrmerge: /lib は /usr/lib へのリンクなので usr/lib/modules へ置く
if [ -n "$MODS" ]; then
  [ -d "$MODS/usr/lib/modules" ] || { echo "$MODS/usr/lib/modules がありません" >&2; exit 1; }
  mkdir -p "$OUT/usr/lib/modules"; cp -a "$MODS/usr/lib/modules/." "$OUT/usr/lib/modules/"
  chroot "$OUT" sh -c 'for r in /usr/lib/modules/*; do depmod -a "$(basename "$r")" 2>/dev/null || true; done'
fi

echo "=== 掃除 ==="
chroot "$OUT" apt-get clean
rm -rf "$OUT"/var/lib/apt/lists/* "$OUT"/var/cache/apt/*.bin "$OUT"/var/log/apt/* "$OUT"/var/log/alternatives.log "$OUT"/var/log/dpkg.log "$OUT"/var/log/bootstrap.log
# machine-id は機体ごとに初回起動で作らせる(空ファイル = systemd の first boot)。dbus 側は /etc/machine-id へのリンクにする
# (これを残すと、ビルド時の値が全機体で同じになる。2026-12-18 実機で確認して直した)
rm -f "$OUT"/etc/machine-id "$OUT"/var/lib/dbus/machine-id; : > "$OUT/etc/machine-id"
mkdir -p "$OUT/var/lib/dbus"; ln -s /etc/machine-id "$OUT/var/lib/dbus/machine-id"
rm -f "$OUT"/etc/ssh/ssh_host_*                                   # ホスト鍵も機体ごと(下のサービスで初回に作る)
mkdir -p "$OUT/etc/systemd/system/ssh.service.d"
printf '[Service]\nExecStartPre=\nExecStartPre=/usr/bin/ssh-keygen -A\nExecStartPre=/usr/sbin/sshd -t\n' > "$OUT/etc/systemd/system/ssh.service.d/hostkeys.conf"
umount_all
rm -f "$OUT/usr/bin/qemu-mipsel-static"
du -sh "$OUT"
