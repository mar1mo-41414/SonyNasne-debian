#!/usr/bin/env python3
"""TS ファイルの音声・PMT・EIT を調べる小さな解析ツール(nasne-recpt1 の第 2 音声の件、Issue #33 用)。

  eit   <ts>   EIT(PID 0x12 / 0x4E・0x50-0x5F)から、サービスごとの番組と音声コンポーネント(0xC4)の数を一覧する。
               音声が増える境目(前の番組より音声コンポーネントが多い番組の開始)に ★ を付ける。
  audio <ts> [--sid N]
               受信した TS(nasne-recpt1 の出力)の PMT の変遷(版・音声 PID)と、PID ごとのパケット数の時間推移、
               映像の途切れ(0.3 秒以上)、CC の飛び、PCR の飛びを出す。時刻は PCR(27MHz)から。

標準ライブラリのみ。例:
  python3 -I scripts/ts_audio_check.py eit cap.ts
  python3 -I scripts/ts_audio_check.py audio rec.ts
"""
import sys
import bisect
import datetime
from collections import defaultdict


def packets(path):
    with open(path, "rb") as f:
        data = f.read()
    off = 0
    # 同期: 先頭の 0x47 を探す
    while off < len(data) and data[off] != 0x47:
        off += 1
    n = (len(data) - off) // 188
    for i in range(n):
        yield data[off + i * 188: off + i * 188 + 188]


def sections(path, want_pids):
    """want_pids の PID から、完成した PSI セクションを (pid, bytes) で返す。"""
    buf = {}
    for q in packets(path):
        if q[0] != 0x47 or (q[1] & 0x80):
            continue
        pid = ((q[1] & 0x1F) << 8) | q[2]
        if pid not in want_pids:
            continue
        af = (q[3] >> 4) & 3
        if not af & 1:
            continue
        p = 4
        if af & 2:
            p = 5 + q[4]
        pl = q[p:]
        if q[1] & 0x40:
            ptr = pl[0]
            # ptr バイトは前のセクションの続き
            if pid in buf and ptr:
                buf[pid] += pl[1:1 + ptr]
                for s in _emit(buf, pid):
                    yield pid, s
            buf[pid] = bytearray(pl[1 + ptr:])
        elif pid in buf:
            buf[pid] += pl
        else:
            continue
        for s in _emit(buf, pid):
            yield pid, s


def _emit(buf, pid):
    out = []
    b = buf.get(pid)
    while b is not None and len(b) >= 3 and b[0] != 0xFF:
        ln = (((b[1] & 0xF) << 8) | b[2]) + 3
        if len(b) < ln:
            break
        out.append(bytes(b[:ln]))
        del b[:ln]
    if b is not None and (len(b) == 0 or (len(b) >= 1 and b[0] == 0xFF)):
        buf[pid] = bytearray()
    return out


def mjd_to_dt(mjd, bcd):
    def b(x):
        return (x >> 4) * 10 + (x & 15)
    # MJD → 日付
    yp = int((mjd - 15078.2) / 365.25)
    mp = int((mjd - 14956.1 - int(yp * 365.25)) / 30.6001)
    d = mjd - 14956 - int(yp * 365.25) - int(mp * 30.6001)
    k = 1 if mp in (14, 15) else 0
    y = yp + k + 1900
    m = mp - 1 - k * 12
    return datetime.datetime(y, m, d, b(bcd >> 16), b((bcd >> 8) & 0xFF), b(bcd & 0xFF))


def cmd_eit(path):
    events = {}  # (sid, event_id) → dict
    for pid, s in sections(path, {0x12}):
        tid = s[0]
        if not (tid == 0x4E or 0x50 <= tid <= 0x5F):
            continue
        if len(s) < 18:
            continue
        sid = (s[3] << 8) | s[4]
        o = 14
        end = len(s) - 4
        while o + 12 <= end:
            eid = (s[o] << 8) | s[o + 1]
            mjd = (s[o + 2] << 8) | s[o + 3]
            bcd = (s[o + 4] << 16) | (s[o + 5] << 8) | s[o + 6]
            dur = (s[o + 7] << 16) | (s[o + 8] << 8) | s[o + 9]
            dl = ((s[o + 10] & 0xF) << 8) | s[o + 11]
            d = o + 12
            de = d + dl
            audio = []
            title = ""
            while d + 2 <= de and d + 2 <= end:
                tag, ln = s[d], s[d + 1]
                body = s[d + 2: d + 2 + ln]
                if tag == 0xC4 and len(body) >= 6:
                    audio.append((body[1], body[2], body[0] & 0xF))  # component_tag, stream_content?, component_type
                if tag == 0x4D and len(body) >= 5:
                    nl = body[3]
                    title = body[4:4 + nl].decode("latin-1", "replace")
                d += 2 + ln
            o = de
            try:
                if mjd != 0xFFFF:
                    st = mjd_to_dt(mjd, bcd)
                else:
                    continue
                dd = (dur >> 16 & 0xFF, dur >> 8 & 0xFF, dur & 0xFF)
                dsec = sum(int(f"{x:02x}") * m for x, m in zip(dd, (3600, 60, 1)))
            except Exception:
                continue
            events[(sid, eid)] = {"start": st, "dur": dsec, "audio": audio}
    by_sid = defaultdict(list)
    for (sid, eid), e in events.items():
        by_sid[sid].append((e["start"], eid, e))
    now = datetime.datetime.now()
    for sid in sorted(by_sid):
        evs = sorted(by_sid[sid], key=lambda x: x[0])
        print(f"== サービス 0x{sid:04x}  ({len(evs)} 番組)")
        prev = None
        for st, eid, e in evs:
            na = len(e["audio"])
            mark = ""
            if prev is not None and na > prev:
                mark = "  ★ 音声が増える"
            tags = ",".join(f"{a[0]:#04x}" for a in e["audio"])
            if st >= now - datetime.timedelta(minutes=5):
                print(f"  {st:%m-%d %H:%M} {e['dur']//60:4d}分  音声 {na} 本 [{tags}]{mark}")
            prev = na
    return 0


def cmd_audio(path, want_sid=None):
    # PAT → PMT PID
    pmt_pid = None
    pn = None
    for pid, s in sections(path, {0}):
        if s[0] == 0:
            o = 8
            while o + 4 <= len(s) - 4:
                p = (s[o] << 8) | s[o + 1]
                pp = ((s[o + 2] & 0x1F) << 8) | s[o + 3]
                if p != 0 and (want_sid is None or p == want_sid):
                    pn, pmt_pid = p, pp
                    break
                o += 4
        if pmt_pid:
            break
    if not pmt_pid:
        print("PAT が見つからない")
        return 1
    print(f"サービス 0x{pn:04x}  PMT PID 0x{pmt_pid:04x}")

    # PMT の版ごとの音声 PID(出現順)
    pmts = []  # (index, version, pcr_pid, vpid, [apid])
    seen = set()
    idx = 0
    pidset = {pmt_pid}
    # 全パケットのインデックスを PMT に付けるため、もう一度走査する
    cur = {}
    allpk = list(packets(path))
    for i, q in enumerate(allpk):
        if q[0] != 0x47:
            continue
        pid = ((q[1] & 0x1F) << 8) | q[2]
        if pid != pmt_pid:
            continue
        af = (q[3] >> 4) & 3
        if not af & 1:
            continue
        p = 5 + q[4] if af & 2 else 4
        pl = q[p:]
        if q[1] & 0x40:
            cur = {"i": i, "b": bytearray(pl[1 + pl[0]:])}
        elif "b" in cur:
            cur["b"] += pl
        b = cur.get("b")
        if b and len(b) >= 3:
            ln = (((b[1] & 0xF) << 8) | b[2]) + 3
            if len(b) >= ln and b[0] == 2:
                s = bytes(b[:ln])
                ver = (s[5] >> 1) & 0x1F
                pcr_pid = ((s[8] & 0x1F) << 8) | s[9]
                pil = ((s[10] & 0xF) << 8) | s[11]
                o = 12 + pil
                v = 0
                a = []
                es = []
                while o + 5 <= ln - 4:
                    st = s[o]
                    ep = ((s[o + 1] & 0x1F) << 8) | s[o + 2]
                    es.append((st, ep))
                    if st in (2, 0x1B) and not v:
                        v = ep
                    if st in (0x0F, 0x11):
                        a.append(ep)
                    o += 5 + (((s[o + 3] & 0xF) << 8) | s[o + 4])
                key = (ver, tuple(a), v)
                if key not in seen:
                    seen.add(key)
                    pmts.append((cur["i"], ver, pcr_pid, v, a, es))
                cur = {}
    if not pmts:
        print("PMT が見つからない")
        return 1
    pcr_pid = pmts[0][2]
    # 時刻(PCR から)
    t_of = [None] * len(allpk)
    last = None
    for i, q in enumerate(allpk):
        if q[0] != 0x47:
            t_of[i] = last
            continue
        pid = ((q[1] & 0x1F) << 8) | q[2]
        if pid == pcr_pid and (q[3] & 0x20) and q[4] >= 7 and (q[5] & 0x10):
            base = (q[6] << 25) | (q[7] << 17) | (q[8] << 9) | (q[9] << 1) | (q[10] >> 7)
            last = base / 90000.0
        t_of[i] = last
    t0 = next((t for t in t_of if t is not None), 0)

    def T(i):
        t = t_of[i]
        return (t - t0) if t is not None else 0.0

    print("\nPMT の変遷:")
    for (i, ver, pp, v, a, es) in pmts:
        print(f"  t={T(i):7.2f}s  version {ver:2d}  映像 0x{v:04x}  音声 {[hex(x) for x in a]}  全ES {[(hex(s), hex(e)) for s, e in es]}")
    # PID ごとの統計
    cnt = defaultdict(int)
    ptimes = defaultdict(list)
    first = {}
    lastt = {}
    ccerr = defaultdict(int)
    lastcc = {}
    tei = 0
    for i, q in enumerate(allpk):
        if q[0] != 0x47:
            continue
        if q[1] & 0x80:
            tei += 1
        pid = ((q[1] & 0x1F) << 8) | q[2]
        cnt[pid] += 1
        ptimes[pid].append(T(i))
        first.setdefault(pid, T(i))
        lastt[pid] = T(i)
        af = (q[3] >> 4) & 3
        cc = q[3] & 0xF
        if af & 1 and pid != 0x1FFF:
            if pid in lastcc and ((lastcc[pid] + 1) & 0xF) != cc and not (af & 2 and q[4] > 0 and q[5] & 0x80):
                if not (lastcc[pid] == cc and False):
                    ccerr[pid] += 1
            lastcc[pid] = cc
    print(f"\nTEI = {tei}")
    allaud = sorted({x for p in pmts for x in p[4]})
    print("PID ごと(映像・音声・PCR):")
    vp = pmts[0][3]
    for pid in [vp] + allaud:
        if pid in cnt:
            print(f"  0x{pid:04x}  {cnt[pid]:7d} パケット  t={first[pid]:7.2f}〜{lastt[pid]:7.2f}s  CC飛び {ccerr[pid]}")
        else:
            print(f"  0x{pid:04x}        0 パケット")
    # 映像の途切れ
    vts = ptimes[vp]
    gaps = [(vts[k], vts[k + 1] - vts[k]) for k in range(len(vts) - 1) if vts[k + 1] - vts[k] > 0.3]
    print("\n映像(0x%04x)の途切れ(0.3 秒以上): %s" % (vp, "なし" if not gaps else ", ".join(f"t={a:.2f}s で {g:.2f}s" for a, g in gaps)))
    for pid in allaud:
        ats = ptimes[pid]
        g2 = [(ats[k], ats[k + 1] - ats[k]) for k in range(len(ats) - 1) if ats[k + 1] - ats[k] > 0.5]
        print("音声 0x%04x の途切れ(0.5 秒以上): %s" % (pid, "なし" if not g2 else ", ".join(f"t={a:.2f}s で {g:.2f}s" for a, g in g2)))
    # 1 秒ごとの音声パケット数(PMT が変わった前後 20 秒)
    if len(pmts) > 1:
        tc = T(pmts[1][0])
        print(f"\n2 番目の PMT(t={tc:.1f}s)の前後 20 秒の、1 秒ごとのパケット数:")
        hdr = "   t  " + "".join(f" 0x{p:04x}" for p in [vp] + allaud)
        print(hdr)
        for sec in range(int(max(0, tc - 5)), int(tc + 20)):
            row = []
            for pid in [vp] + allaud:
                c = bisect.bisect_left(ptimes[pid], sec + 1) - bisect.bisect_left(ptimes[pid], sec)
                row.append(c)
            print(f"{sec:5d}  " + "".join(f"{c:7d}" for c in row))
    return 0


def main():
    a = sys.argv[1:]
    if len(a) >= 2 and a[0] == "eit":
        return cmd_eit(a[1])
    if len(a) >= 2 and a[0] == "audio":
        sid = None
        if "--sid" in a:
            sid = int(a[a.index("--sid") + 1], 0)
        return cmd_audio(a[1], sid)
    print(__doc__)
    return 2


if __name__ == "__main__":
    sys.exit(main())
