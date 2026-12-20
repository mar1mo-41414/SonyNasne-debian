#!/bin/bash
# 長時間受信試験中の本体の状態を、一定間隔で記録する(ssh で入れる Debian 12 の nasne が対象)。
#   使い方: soak_nasne_health.sh <ホスト> <出力ファイル> [間隔秒=600] [時間=8]
H="${1:?host}"; OUT="${2:?out}"; INT="${3:-600}"; HRS="${4:-8}"
OPT="-o StrictHostKeyChecking=no -o UserKnownHostsFile=/dev/null -o LogLevel=ERROR -o ConnectTimeout=8 -o BatchMode=yes"
end=$(( $(date +%s) + HRS*3600 ))
while [ "$(date +%s)" -lt "$end" ]; do
  echo "== $(date '+%F %T')" >> "$OUT"
  ssh $OPT root@"$H" 'uptime; free -m | sed -n 2p; ps -eo stat,comm | awk "\$1 ~ /^D/" | sort | uniq -c;
    echo "dmesg: i2c/orphan/reap=$(dmesg | grep -c -E "i2c orphan|i2c reap|stuck in PROCESSING")  oops/bug/hung=$(dmesg | grep -c -E "Oops|BUG:|hung task|Call Trace")  timeout=$(dmesg | grep -c -i "timeout")";
    dmesg | tail -3 | cut -c1-160; grep -E "^ *[0-9]+:.*(xcode|ahci|eth)" /proc/interrupts | awk "{print \$1, \$2, \$NF}" | head -6' >> "$OUT" 2>&1 || echo "ssh failed" >> "$OUT"
  sleep "$INT"
done
