#!/usr/bin/env python3
"""official_spi.py の試験(オフライン。何も書かない)。
  1. 未改造の SPI ダンプ(個体・版が違う)の B スロット(先頭から BKNL の総長まで)・RFS 先頭が、パッケージからの導出と完全一致する
  2. 変換済みの SPI(あれば)で、A・RFS の先頭 64KB 以降が導出の a_rest・rfs_rest と一致する(= 戻せる状態)
  3. 変換済みの SPI に導出した 3 箇所を当てたものが、ローダーと同じ検証(CRC32)に A・B・RFS とも通り、
     3 箇所以外は 1 バイトも変わらない
使い方: test_official_spi.py <KRST3101_0260_SECURE.dlm> <未改造ダンプ...> [--converted <変換済みの SPI(mtd0)>]
"""
import sys, os, hashlib
HERE = os.path.dirname(os.path.abspath(__file__)); sys.path.insert(0, HERE); sys.path.insert(0, os.path.dirname(HERE))
import official_spi as O, build_knl as bk

def main():
    args = sys.argv[1:]
    conv = None
    if "--converted" in args:
        i = args.index("--converted"); conv = args[i + 1]; del args[i:i + 2]
    pkg = open(args[0], "rb").read(); dumps = args[1:]
    d = O.derive(pkg); ok = True
    sha = lambda b: hashlib.sha256(b).hexdigest()[:12]
    for p in dumps:
        s = open(p, "rb").read()
        blen = len(O.bknl_from_knl(O.split_segments(pkg)["KNL"]))
        res = (s[O.B_OFF:O.B_OFF + blen] == d["b_slot.bin"][:blen], s[O.RFS_OFF:O.RFS_OFF + O.HEAD] == d["rfs_head.bin"])
        print(f"[1] {os.path.basename(p)[:50]:50} B一致={res[0]} RFS先頭一致={res[1]}")
        ok &= all(res)
    if conv:
        s = bytearray(open(conv, "rb").read())
        na, nr = len(d["a_rest.bin"]), len(d["rfs_rest.bin"])
        r2 = (bytes(s[O.A_OFF + O.HEAD:O.A_OFF + O.HEAD + na]) == d["a_rest.bin"], bytes(s[O.RFS_OFF + O.HEAD:O.RFS_OFF + O.HEAD + nr]) == d["rfs_rest.bin"])
        print(f"[2] 変換済み {os.path.basename(conv)}: A の先頭64KB以降一致={r2[0]} RFS の先頭64KB以降一致={r2[1]}")
        ok &= all(r2)
        out = bytearray(s)
        out[O.A_OFF:O.A_OFF + O.HEAD] = d["a_head.bin"]
        out[O.B_OFF:O.B_OFF + O.B_SLOT_LEN] = d["b_slot.bin"]
        out[O.RFS_OFF:O.RFS_OFF + O.HEAD] = d["rfs_head.bin"]
        changed = [i for i in range(0, len(s), 0x10000) if s[i:i + 0x10000] != out[i:i + 0x10000]]
        inside = set(range(O.A_OFF, O.A_OFF + O.HEAD, 0x10000)) | set(range(O.B_OFF, O.B_OFF + O.B_SLOT_LEN, 0x10000)) | set(range(O.RFS_OFF, O.RFS_OFF + O.HEAD, 0x10000))
        print(f"[3] 当てて変わった 64KB ブロック {len(changed)} 個、3 箇所の外に変化: {[hex(i) for i in changed if i not in inside]}")
        ok &= all(i in inside for i in changed)
        for name, off, n in (("KNL", O.A_OFF, 0x280000), ("BKNL", O.B_OFF, 0x280000), ("RFS", O.RFS_OFF, 0x380000)):
            r = bk.parse_segment(bytes(out[off:off + n]))
            print(f"[3] {name:5} ローダー検証={'OK' if r['ok'] else 'NG ' + r['reason']} 総長={r['size']:#x} 名前={r['magic']!r}")
            ok &= r["ok"]
    print("結果:", "すべて OK" if ok else "NG")
    return 0 if ok else 1

if __name__ == "__main__":
    sys.exit(main())
