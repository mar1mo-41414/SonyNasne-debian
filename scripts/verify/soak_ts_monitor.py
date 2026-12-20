#!/usr/bin/env python3
"""nasne-recpt1 の HTTP 配信を長時間受け続け、TS の破損を受信しながら検査する(Issue #34 の再現確認用)。

#34 の症状は「約2〜3分おきに、映像・音声・字幕が同時に約400ms(約800KB)壊れる。連続性カウンタ(CC)は乱れない」。
そのため CC だけでは検出できない。ここでは次を見る:
  - 映像 PID の MPEG-2 開始コード(00 00 01 xx)の間隔: 正常は数十KB以下。しきい値(既定 100KB)を超えたら破損とみなす
  - 全 PID の CC エラー、同期バイト(0x47)の外れ、TEI
  - 受信が途切れた時間(読み込みが止まった最大秒数)
異常があった区間の前後のファイルだけを残す(正常な区間は検査後に捨てる)。
使い方: soak_ts_monitor.py <URL> <出力ディレクトリ> [--hours H] [--seg-sec 600] [--vpid 0x111] [--gap 100000] [--req-sec 3600]
  URL は例: http://<nasne>:8301/tuner/30?sid=0xdc18  (sec= は --req-sec で付ける)
"""
import argparse, os, sys, time, urllib.request, collections

ap = argparse.ArgumentParser()
ap.add_argument("url"); ap.add_argument("outdir")
ap.add_argument("--hours", type=float, default=8); ap.add_argument("--seg-sec", type=int, default=600)
ap.add_argument("--vpid", type=lambda x: int(x, 0), default=0x111)
ap.add_argument("--gap", type=int, default=100000); ap.add_argument("--req-sec", type=int, default=3600)
a = ap.parse_args()
os.makedirs(a.outdir, exist_ok=True)
log = open(os.path.join(a.outdir, "monitor.log"), "a", buffering=1)

def L(msg):
    s = time.strftime("%Y-%m-%d %H:%M:%S ") + msg
    print(s, flush=True); log.write(s + "\n")

last_cc = {}
since_sc = 0           # 最後の開始コードからのバイト数
tail = b""             # 開始コードがパケット境界をまたぐ場合の持ち越し
stat = collections.Counter()
anomalies = []         # (経過秒, 種類, 詳細)
seg_anom = False; prev_seg_path = None; prev_seg_anom = False
seg_path = None; seg_f = None; seg_start = 0.0
t0 = time.time(); end = t0 + a.hours * 3600
last_rx = time.time(); max_stall = 0.0
buf = b""

def open_seg():
    global seg_path, seg_f, seg_start, seg_anom
    seg_path = os.path.join(a.outdir, time.strftime("seg_%m%d_%H%M%S.ts"))
    seg_f = open(seg_path, "wb"); seg_start = time.time(); seg_anom = False

def close_seg():
    """異常があった区間と、その直前の区間を残し、それ以外は捨てる。"""
    global prev_seg_path, prev_seg_anom
    seg_f.close()
    if seg_anom:
        if prev_seg_path and os.path.exists(prev_seg_path): pass  # 直前の区間は残っている(後述)
        prev_seg_path, prev_seg_anom = seg_path, True
        return
    if prev_seg_path and not prev_seg_anom and os.path.exists(prev_seg_path):
        os.remove(prev_seg_path)           # 直前も正常だった: 直前を捨てる(今の区間は次の区間が異常のときのため残す)
    elif prev_seg_path and prev_seg_anom:
        pass                                # 異常の直後の区間: 残す
    prev_seg_path, prev_seg_anom = seg_path, False

def note(kind, detail):
    global seg_anom
    seg_anom = True
    el = time.time() - t0
    anomalies.append((el, kind, detail)); stat[kind] += 1
    L(f"ANOMALY +{el:.0f}s {kind}: {detail}")

def proc(pkt):
    global since_sc, tail
    if pkt[0] != 0x47:
        stat["sync_bad"] += 1; return
    pid = ((pkt[1] & 0x1f) << 8) | pkt[2]
    if pkt[1] & 0x80: stat["tei"] += 1
    afc = (pkt[3] >> 4) & 3; cc = pkt[3] & 15
    stat["pkts"] += 1
    if pid != 0x1fff and (afc & 1):
        if pid in last_cc and ((last_cc[pid] + 1) & 15) != cc and last_cc[pid] != cc:
            stat["cc_err"] += 1; stat["cc_err_pid_%x" % pid] += 1
        last_cc[pid] = cc
    if pid == a.vpid and (afc & 1):
        off = 4 + (1 + pkt[4] if afc & 2 else 0)
        data = tail + pkt[off:]
        idx = data.rfind(b"\x00\x00\x01")
        if idx < 0:
            since_sc += len(pkt) - off
        else:
            # 直前の開始コードからこの開始コードまでの間隔(最後の開始コード位置まで)
            first = data.find(b"\x00\x00\x01")
            gap = since_sc + max(0, first - len(tail))
            if gap > a.gap: note("video_startcode_gap", f"{gap} bytes without a start code")
            stat["startcodes"] += 1
            since_sc = len(data) - idx - 3
        tail = data[-2:]

def stream_once():
    global buf, last_rx, max_stall, seg_f
    url = a.url + ("&" if "?" in a.url else "?") + f"sec={a.req_sec}"
    L(f"connect {url}")
    r = urllib.request.urlopen(url, timeout=30)
    last_cc.clear(); first = True       # 再接続をまたいだ CC は比較しない(接続直後の停止も異常に数えない)
    while time.time() < end:
        try:
            d = r.read(188 * 512)
        except Exception as e:
            note("read_error", repr(e)); return
        now = time.time()
        if not d:
            L("stream ended"); return
        st = now - last_rx
        if first: first = False; st = 0.0
        if st > max_stall: max_stall = st
        if st > 2.0: note("stall", f"{st:.1f}s without data")
        last_rx = now
        seg_f.write(d)
        buf += d
        n = len(buf) // 188
        # 先頭が同期していなければ 0x47 まで進める
        if n and buf[0] != 0x47:
            k = buf.find(b"\x47"); buf = buf[k:] if k >= 0 else b""; stat["resync"] += 1; continue
        for i in range(n): proc(buf[i * 188:(i + 1) * 188])
        buf = buf[n * 188:]
        if now - seg_start >= a.seg_sec:
            close_seg(); open_seg()
            el = now - t0
            L(f"+{el/60:.0f}min pkts={stat['pkts']} cc_err={stat['cc_err']} startcode_gaps={stat['video_startcode_gap']} "
              f"stalls={stat['stall']} max_stall={max_stall:.1f}s")

open_seg()
L(f"start: url={a.url} hours={a.hours} vpid={a.vpid:#x} gap>{a.gap}B")
fails = 0
while time.time() < end:
    try:
        stream_once(); fails = 0
    except Exception as e:
        fails += 1; note("connect_error", repr(e)); time.sleep(min(30, 5 * fails))
    if fails > 20: L("too many failures"); break
close_seg()
L("== summary ==")
L(f"duration {(time.time()-t0)/3600:.2f} h, packets {stat['pkts']}, startcodes {stat['startcodes']}, cc_err {stat['cc_err']}, "
  f"sync_bad {stat['sync_bad']}, tei {stat['tei']}, startcode_gaps {stat['video_startcode_gap']}, stalls {stat['stall']}, max_stall {max_stall:.1f}s")
for k, v in sorted(stat.items()):
    if k.startswith("cc_err_pid_"): L(f"  {k} = {v}")
for el, kind, det in anomalies[:200]: L(f"  +{el:.0f}s {kind} {det}")
