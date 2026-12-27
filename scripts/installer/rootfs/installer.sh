#!/bin/sh
# nasne 完全自作インストーラ(配布 debian.dlm の DLM セグメントの中身)。
#
# 実行文脈: 6.12 変換カーネルの移行ブートで sys2 に switch_root された直後、
# または自前 miniroot(nminit)が sys2 へ switch_root した直後。PID1 として動く。
#
# 仕事:
#  1. sys1(sda1)をマウントする(p3 は、Debian を書き込むまでマウントしない)
#  2. /etc/nasne-payload.conf(push 時に nasne_push 側でスタンプされる
#     BASE_URL と SHA-256 群)を読む
#  3. ネットワークを上げる(DHCP。失敗時はスタンプの静的値)
#  3b. ネットログ: このインストーラーの出力とカーネルのログを、push した PC(BASE_URL のホスト)へ
#      動的 netconsole(UDP 6666)で送る。止まった理由を、ssh や救援モード無しで PC で読めるようにする
#  4. 本体カーネル(vmlinux.bin)を $BASE_URL から取得して検証し、
#     sys1 の /boot/ へ置く(ローダーは次回からこれを読む)
#  2b. 救援モード用の公開鍵(スタンプされていれば)を sys1 の /nasne-rescue/authorized_keys へ置く
#  4b. BKNL(SPI のカーネル B スロット)へ救援カーネルを書く(公式カーネルを置き換える。
#      取得 → SHA-256 検証 → mtdtool flash(消去・書込み・読み戻し検証)。A スロット(ローダー)は触らない)
#  5. Debian 本体(root12.img.gz = ext4 のファイルシステムイメージ)を取得して検証し、**p3(sda3)へ直接書き込む**
#     (2026-12-18 方針: p3 全体を Debian のルートにする。公式の録画データは消える)。消すのは、p3 が公式の XFS(または空)で、
#     かつ push 時に消去が明示承認(ERASE_P3_CONFIRMED=1)されているときだけ。p3 が ext 系で読めないときは、絶対に上書きしない
#     (起動時の一時的な失敗でここへ落ちても、録画や Debian を消さないための安全策)。
#  6. 書き込んだ p3 に Nasnebian の apt 設定(sources+公開鍵+Architectures)と、root の ssh 公開鍵(スタンプされていれば)を
#     初期配置し、最後に完了の印(/etc/nasne-rootfs-ready。起動側はこれが無い p3 を Debian として起動しない)を置く
#  7. 変換完了を sys1 の /.nasne-conv に記録し、再起動する
#
# 冪等: 何度実行しても同じ結果になる。各取得物は SHA-256 が一致すれば
# 取り直さない。失敗時は /disk0/.nasne-install-status に段階を残し、
# 再起動ループにはせず停止する(ロールバック判定は miniroot 側の領分)。

PATH=/bin:/sbin:/usr/bin:/usr/sbin
export PATH

# 標準出力/標準エラーは init が kmsg へ付け替えている(付け替えが無い単独実行でも echo だけは動く)
log() {
	echo "nasne-installer: $*"
}

status() {
	if [ -d /disk0 ]; then
		echo "$*" > /disk0/.nasne-install-status 2>/dev/null
		sync
	fi
	log "status: $*"
}

fail() {
	status "failed: $*"
	log "FAILED: $* — stopping (power-cycle or loader fallback will handle it)"
	while true; do sleep 3600; done
}

sha_of() {
	sha256sum "$1" 2>/dev/null | cut -d" " -f1
}

# --- 1. マウント ---
mkdir -p /disk0 /p3 /mnt/rootimg /payload /tmp /proc /sys /dev
mount -t proc proc /proc 2>/dev/null
mount -t sysfs sysfs /sys 2>/dev/null
mount -t devtmpfs devtmpfs /dev 2>/dev/null
# 静的ノードの保険(devtmpfs が無いカーネル向け)
[ -e /dev/sda1 ] || mknod /dev/sda1 b 8 1
[ -e /dev/sda3 ] || mknod /dev/sda3 b 8 3
[ -e /dev/loop0 ] || mknod /dev/loop0 b 7 0
[ -e /dev/mtd0 ] || mknod /dev/mtd0 c 90 0

mount -t ext3 /dev/sda1 /disk0 2>/dev/null || \
mount -t ext4 /dev/sda1 /disk0 2>/dev/null || \
	fail "cannot mount sys1 (sda1)"
status "started"

# --- 2. スタンプ読み込み ---
BASE_URL=""
KERNEL_SHA256=""
BKNL_SHA256=""
RESCUE_AUTHORIZED_KEYS_B64=""
ROOTIMG_SHA256=""
ERASE_P3_CONFIRMED=""
STATIC_IP=""
STATIC_MASK=""
STATIC_GW=""
[ -f /etc/nasne-payload.conf ] && . /etc/nasne-payload.conf
if [ -z "$BASE_URL" ]; then
	fail "payload not stamped (BASE_URL empty) - use the push tool to stamp and push"
fi
log "payload base: $BASE_URL"

# --- 2b. 救援モード用の公開鍵(失敗しうる処理の前に置く。IP Reset 押下で入る救援が sys1 から読む) ---
if [ -n "$RESCUE_AUTHORIZED_KEYS_B64" ]; then
	mkdir -p /disk0/nasne-rescue
	if echo "$RESCUE_AUTHORIZED_KEYS_B64" | base64 -d > /disk0/nasne-rescue/authorized_keys.tmp 2>/dev/null && \
	   [ -s /disk0/nasne-rescue/authorized_keys.tmp ]; then
		mv /disk0/nasne-rescue/authorized_keys.tmp /disk0/nasne-rescue/authorized_keys
		chmod 600 /disk0/nasne-rescue/authorized_keys
		log "rescue authorized_keys installed"
	else
		rm -f /disk0/nasne-rescue/authorized_keys.tmp
		log "WARNING: rescue authorized_keys could not be decoded"
	fi
else
	log "no rescue authorized_keys stamped (rescue mode will not accept logins)"
fi

# --- 3. ネットワーク ---
ifconfig eth0 up 2>/dev/null || ip link set eth0 up 2>/dev/null
NETOK=0
if udhcpc -i eth0 -n -q -t 10 -s /usr/share/udhcpc/default.script 2>/dev/null; then
	NETOK=1
elif [ -n "$STATIC_IP" ]; then
	log "DHCP failed, using static $STATIC_IP"
	ifconfig eth0 "$STATIC_IP" netmask "$STATIC_MASK" up
	[ -n "$STATIC_GW" ] && route add default gw "$STATIC_GW" dev eth0
	NETOK=1
fi
[ "$NETOK" = 1 ] || fail "network setup failed (no DHCP, no static fallback)"
status "network up"

# --- 3b. ネットログ(動的 netconsole) ---
# 送り先は、push のときにスタンプされた BASE_URL のホスト(IPv4 のときだけ。ホスト名は netconsole が使えないので送らない)。
# 受け取りは PC で `python3 scripts/newkernel/netlog.py`(または `socat -u UDP-RECV:6666 STDOUT`)。
# 宛先 MAC は、PC が同じ LAN にいれば ARP で引いた PC の MAC(ユニキャスト。メッシュ Wi-Fi などでブロードキャストが落ちる環境でも届き、
# LAN 全体にも流れない)。引けなければブロードキャスト(同じ LAN の PC にだけ届く)。
# 送れなくても(PC のファイアウォール等)、インストールには影響しない。
# ネットワークが上がる前に出した分は、有効にした直後に再送する(行頭に (replay) を付ける)。
NETLOG_HOST=$(echo "$BASE_URL" | sed -n 's#^http://\([0-9][0-9]*\.[0-9][0-9]*\.[0-9][0-9]*\.[0-9][0-9]*\)[:/]*.*#\1#p')
if [ -n "$NETLOG_HOST" ]; then
	mount -t configfs none /sys/kernel/config 2>/dev/null
	NLT=/sys/kernel/config/netconsole/nasne-installer
	NLMAC=""
	ping -c 1 -W 1 "$NETLOG_HOST" >/dev/null 2>&1	# ARP を引かせる(ICMP に返事が無くても、ARP は解決される)
	while read -r _ip _hw _fl _mac _mask _dev; do
		[ "$_ip" = "$NETLOG_HOST" ] && [ "$_mac" != "00:00:00:00:00:00" ] && NLMAC="$_mac"
	done < /proc/net/arp
	NLMODE=broadcast
	if mkdir "$NLT" 2>/dev/null && echo eth0 > "$NLT/dev_name" 2>/dev/null && \
	   echo "$NETLOG_HOST" > "$NLT/remote_ip" 2>/dev/null && \
	   { [ -z "$NLMAC" ] || ! echo "$NLMAC" > "$NLT/remote_mac" 2>/dev/null || { NLMODE=unicast; true; }; } && \
	   echo 1 > "$NLT/enabled" 2>/dev/null; then
		log "netconsole: sending logs to $NETLOG_HOST:6666 (udp, $NLMODE)"
		dmesg 2>/dev/null | sed -n 's/^\(<[0-9]*>\)\{0,1\}\[[^]]*\] \(nasne-installer: .*\)$/(replay) \2/p' | \
			while IFS= read -r _l; do echo "$_l"; done
	else
		log "netconsole could not be enabled (continuing without it)"
		rmdir "$NLT" 2>/dev/null
	fi
else
	log "netconsole: BASE_URL host is not an IPv4 address; not sending logs"
fi

# --- 4. 本体カーネル ---
mkdir -p /disk0/boot
if [ -n "$KERNEL_SHA256" ] && [ "$(sha_of /disk0/boot/vmlinux.bin)" = "$KERNEL_SHA256" ]; then
	log "kernel already present and verified"
else
	log "fetching kernel"
	wget -O /disk0/boot/vmlinux.bin.tmp "$BASE_URL/vmlinux.bin" || \
		fail "kernel download failed"
	if [ -n "$KERNEL_SHA256" ] && [ "$(sha_of /disk0/boot/vmlinux.bin.tmp)" != "$KERNEL_SHA256" ]; then
		fail "kernel SHA-256 mismatch"
	fi
	mv /disk0/boot/vmlinux.bin.tmp /disk0/boot/vmlinux.bin
fi
echo "kernel=vmlinux.bin" > /disk0/boot/nasne-boot.conf
status "kernel ready"

# --- 4b. BKNL 救援カーネル ---
# 公式カーネルのまま残っている BKNL を、救援モード(IP Reset 押下で入る 6.12)へ置き換える。
# A スロット(ローダー)は公式の更新で書込み済み。ここで失敗しても A は無傷で、通常起動はできる。
if [ -n "$BKNL_SHA256" ]; then
	BKNL_F=/disk0/boot/bknl.bin
	BKNL_SZ=0
	if [ "$(sha_of "$BKNL_F")" != "$BKNL_SHA256" ]; then
		log "fetching BKNL rescue segment"
		wget -O "$BKNL_F.tmp" "$BASE_URL/bknl.bin" || fail "BKNL download failed"
		[ "$(sha_of "$BKNL_F.tmp")" = "$BKNL_SHA256" ] || fail "BKNL SHA-256 mismatch"
		mv "$BKNL_F.tmp" "$BKNL_F"
	fi
	BKNL_SZ=$(wc -c < "$BKNL_F")
	if mtdtool verify /dev/mtd0 0x380000 "$BKNL_F" >/dev/null 2>&1; then
		log "BKNL already holds the rescue segment"
	else
		log "writing BKNL rescue segment ($BKNL_SZ bytes)"
		mtdtool flash /dev/mtd0 0x380000 "$BKNL_F" || fail "BKNL write failed"
		mtdtool verify /dev/mtd0 0x380000 "$BKNL_F" || fail "BKNL verify failed"
	fi
	status "bknl ready"
else
	log "BKNL_SHA256 not stamped: leaving BKNL as is"
fi

# --- 5. Debian 本体(p3 へ直接書き込む) ---
# p3 の種類を、先頭と ext 系のスーパーブロックのマジックで判定する(マウントしない)
hex_at() {	# hex_at <skip バイト> <長さ>
	dd if=/dev/sda3 bs=1 skip="$1" count="$2" 2>/dev/null | od -An -tx1 | tr -d ' \n'
}
P3_KIND=other
case "$(hex_at 0 4)" in
	58465342) P3_KIND=xfs ;;
	00000000) [ -z "$(dd if=/dev/sda3 bs=4096 count=8 2>/dev/null | tr -d '\000' | head -c 1)" ] && P3_KIND=empty ;;
esac
[ "$(hex_at 1080 2)" = "53ef" ] && P3_KIND=ext
log "p3 filesystem kind: $P3_KIND"

# p3 が書き込み済みで完了の印もあるか(= Debian は導入済み。何も消さない)
P3_READY=0
if [ "$P3_KIND" = ext ] && mount -t ext4 -o ro /dev/sda3 /mnt/rootimg 2>/dev/null; then
	[ -f /mnt/rootimg/etc/nasne-rootfs-ready ] && P3_READY=1
	umount /mnt/rootimg
fi

WROTE=0
# 再起動ループの防止: 前回このインストーラーが「再起動して Debian へ」と終わったのに、また起動側が回復経路(ここ)へ落ちてきたら、
# 何度再起動しても同じなので、止まって診断を残す(Debian は壊さない)
if [ -f /disk0/.nasne-reboot-pending ]; then
	rm -f /disk0/.nasne-reboot-pending
	if [ "$P3_READY" = 1 ]; then
		fail "Debian is installed on p3 but the boot fell back to this installer again; refusing to reboot in a loop (see kernel log)"
	fi
fi
if [ "$P3_READY" = 1 ]; then
	log "p3 already holds the installed Debian (ready marker present): leaving it untouched"
else
	# 上書きしてよいのは: (a) 公式の XFS・空・不明な p3 で消去が承認済み、または (b) 前回このインストーラーが書き込みを始めて中断した ext
	SKIP_WRITE=0
	if [ "$P3_KIND" = ext ]; then
		case "$(cat /disk0/.nasne-p3-state 2>/dev/null)" in
			writing) log "resuming an interrupted write of p3" ;;
			# 書き込みは終わっているが、初期設定の前に再起動した(下の「新しい root をマウントできない」ときの再起動)。書き直さない
			written) log "p3 was written completely; finishing the setup after the reboot"; SKIP_WRITE=1; WROTE=1 ;;
			*) fail "p3 has an ext filesystem that is not a finished install; refusing to overwrite it" ;;
		esac
	else
		[ "$ERASE_P3_CONFIRMED" = 1 ] || \
			fail "p3 holds the official data (recordings) and erasing it was not confirmed at push time (--erase-recordings)"
	fi
	if [ "$SKIP_WRITE" != 1 ]; then
	GZ=/payload/root12.img.gz
	if [ -n "$ROOTIMG_SHA256" ] && [ "$(sha_of "$GZ")" = "$ROOTIMG_SHA256" ]; then
		log "root12.img.gz already downloaded and verified"
	else
		log "fetching root12.img.gz (resumable)"
		wget -c -O "$GZ" "$BASE_URL/root12.img.gz" || fail "root image download failed"
		if [ -n "$ROOTIMG_SHA256" ] && [ "$(sha_of "$GZ")" != "$ROOTIMG_SHA256" ]; then
			fail "root image SHA-256 mismatch"
		fi
	fi
	status "root image verified; erasing p3 and writing Debian"
	# ここから先は p3 を壊す。先に印を残す(中断しても再実行で続けられる)。p3 は使用中でないことを確認
	# p3 が(起動側から引き継いで)マウントされたままだと、下のファイルシステムを書き換えてしまう。確実に外し、外れなければ書き込まない
	for _m in $(grep '^/dev/sda3 ' /proc/mounts | cut -d' ' -f2); do umount "$_m" 2>/dev/null || umount -l "$_m" 2>/dev/null; done
	if grep -q '^/dev/sda3 ' /proc/mounts; then fail "p3 is still mounted; refusing to write over it"; fi
	echo writing > /disk0/.nasne-p3-state; sync
	log "WARNING: erasing p3 (official recordings and settings)"
	dd if=/dev/zero of=/dev/sda3 bs=1M count=1 2>/dev/null || fail "p3 wipe failed"
	sync
	# 検証済みの gz を、ファイルシステムイメージとして p3 の先頭から順に書く(先頭から順に書くので、部分読み込みでも位置はずれない)
	gzip -dc "$GZ" | dd of=/dev/sda3 bs=1M 2>/dev/null || fail "writing the root image to p3 failed"
	sync
	rm -f "$GZ"
	WROTE=1
	echo written > /disk0/.nasne-p3-state; sync
	status "debian written to p3"
	fi
fi

# --- 6. 書き込んだ p3 の初期設定 ---
if [ "$WROTE" = 1 ]; then
	log "installing Nasnebian apt configuration"
	# 書いた直後のマウントが一度だけ失敗した例がある(原因は未特定。再実行では成功した)。
	# バッファを書き出し、キャッシュを捨てて、数回やり直す。それでも失敗したら、理由を残して止まる
	_mounted=0
	for _try in 1 2 3 4 5; do
		sync
		echo 3 > /proc/sys/vm/drop_caches 2>/dev/null
		if mount -t ext4 /dev/sda3 /mnt/rootimg 2>/tmp/mount.err; then _mounted=1; break; fi
		log "mount of the new root failed (try $_try/5): $(cat /tmp/mount.err 2>/dev/null)"
		sleep 3
	done
	if [ "$_mounted" != 1 ]; then
		# 失敗の理由を HDD に残す(診断用。p3 以外の sys1 へ)
		{ echo "== mount failed =="; cat /tmp/mount.err; echo "== dmesg =="; dmesg 2>/dev/null | tail -25; } > /disk0/.nasne-mount-error.txt 2>&1
		# 公式の XFS をマウントした起動では、書き込んだ直後の ext4 マウントが「使用中」で通らないことがある(2026-12-19 実機で確認)。
		# p3 は書き込み済み(.nasne-p3-state = written)なので、一度だけ再起動して、きれいな状態で初期設定をやり直す
		if [ ! -f /disk0/.nasne-mount-reboot ]; then
			touch /disk0/.nasne-mount-reboot; sync
			log "rebooting once to finish the setup on a clean boot"
			sleep 2; umount /disk0 2>/dev/null; reboot -f
			while true; do sleep 3600; done
		fi
		fail "cannot mount the new root on p3 (details: .nasne-mount-error.txt on sys1)"
	fi
	mkdir -p /mnt/rootimg/etc/apt/sources.list.d \
		 /mnt/rootimg/etc/apt/apt.conf.d \
		 /mnt/rootimg/usr/share/keyrings
	cp /nasnebian/nasnebian.list /mnt/rootimg/etc/apt/sources.list.d/nasnebian.list || \
		fail "apt sources copy failed"
	cp /nasnebian/99nasnebian-architectures /mnt/rootimg/etc/apt/apt.conf.d/99nasnebian-architectures || \
		fail "apt architectures copy failed"
	cp /nasnebian/nasnebian-archive-keyring.gpg /mnt/rootimg/usr/share/keyrings/nasnebian-archive-keyring.gpg || \
		fail "apt keyring copy failed"
	# 配布イメージには公開鍵が入っていない。スタンプされた鍵(救援モードと同じ)を、Debian の root の authorized_keys へ置く
	if [ -s /disk0/nasne-rescue/authorized_keys ]; then
		mkdir -p /mnt/rootimg/root/.ssh
		chmod 700 /mnt/rootimg/root/.ssh
		cp /disk0/nasne-rescue/authorized_keys /mnt/rootimg/root/.ssh/authorized_keys && \
			chmod 600 /mnt/rootimg/root/.ssh/authorized_keys && log "root authorized_keys installed into Debian"
	else
		log "WARNING: no ssh key stamped; Debian root will not accept ssh logins (use rescue mode to add one)"
	fi
	date > /mnt/rootimg/etc/nasne-converted 2>/dev/null
	# 最後に完了の印。起動側(initramfs)はこれが在る p3 だけを Debian として起動する
	date > /mnt/rootimg/etc/nasne-rootfs-ready || fail "cannot write the ready marker"
	sync
	umount /mnt/rootimg
	rm -f /disk0/.nasne-p3-state /disk0/.nasne-mount-reboot
	status "apt config installed"
fi

# --- 7. 完了 ---
printf "state=installed\nattempts=0\n" > /disk0/.nasne-conv
status "done"
sync
echo 1 > /disk0/.nasne-reboot-pending
sync
log "installation complete, rebooting into Debian"
sleep 2
umount /p3 2>/dev/null
umount /disk0 2>/dev/null
reboot -f
while true; do sleep 3600; done
