#!/bin/bash
# USB ホットプラグ試験のモニタ。USB ディスクが現れたら ro でマウントして、32MB のファイルの md5 を照合し、umount する。消えたら記録する。
LOG=/data/usbtest/hp.log; WANT=$(cat /data/usbtest/ref.md5); MP=/mnt/usb; n=0; prev=""
log() { echo "$(date +%T) $*" >> $LOG; }
log "monitor start"
while :; do
  dev=""
  for b in /sys/block/sd*; do [ -e "$b" ] && [ "$(cat $b/removable 2>/dev/null)" = 1 ] && dev=/dev/$(basename $b); done
  if [ -n "$dev" ] && [ "$dev" != "$prev" ]; then
    n=$((n+1)); t0=$(date +%s.%N); log "[$n] 検出 $dev"
    for i in $(seq 1 100); do [ -b ${dev}1 ] && break; sleep 0.1; done
    if mount -o ro,noatime ${dev}1 $MP 2>>$LOG; then
      got=$(md5sum < $MP/ref.bin 2>/dev/null)
      [ "$got" = "$WANT" ] && r=OK || r="FAIL($got)"
      umount $MP 2>>$LOG
      log "[$n] md5=$r 所要 $(python3 -c "print('%.1f' % ($(date +%s.%N)-$t0))") 秒"
    else log "[$n] mount 失敗"; fi
  fi
  if [ -z "$dev" ] && [ -n "$prev" ]; then log "消えた $prev"; mountpoint -q $MP && { log "マウント残り→強制umount"; umount -l $MP; }; fi
  prev=$dev; sleep 0.3
done
