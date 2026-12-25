#!/usr/bin/env python3
"""公式 v2.60 のパッケージ(KRST3101_0260_SECURE.dlm = KNL ‖ RFS ‖ DLM の SPI セグメント形式)から、
「変換が書き換えた SPI の 3 箇所」の元の内容を導く。SPI のバックアップが無いときの、公式へ戻す道具の入口。

導ける理由(実機の SPI ダンプ 4 つ、変換済みの 2 台で確認。docs/29):
  - A スロット(KNL、0x100000): 公式 v2.60 の更新が書くのは、パッケージの KNL セグメントそのもの(ヘッダごとバイト一致)。
    変換は先頭 64KB だけを書き換える。よって、先頭 64KB はパッケージの KNL の先頭 64KB で戻せる。
  - RFS(0x600000): パッケージの RFS セグメントと SPI の RFS は、ヘッダごと完全一致(全版で同一)。変換は先頭 64KB だけを書き換える。
  - B スロット(BKNL、0x380000): 未改造の 4 台で全部同一で、「パッケージの KNL セグメントの、名前を BKNL にして CRC32 を
    計算し直したもの」とバイト一致(末尾の約 260 バイトの非 FF の詰め物は除く。ローダーは総長で読むので影響しない)。
    変換は B スロットの全体を救援カーネルに置き換える。

変換後の SPI が「想定の状態」かの確認用に、A・RFS の先頭 64KB 以降(a_rest・rfs_rest)も返す。これが一致しない SPI には、書かない。

読むだけのモジュール(何も書かない)。
"""
import os, sys, zlib

HERE = os.path.dirname(os.path.abspath(__file__))
SCRIPTS = os.path.dirname(HERE)
sys.path.insert(0, SCRIPTS)
from dlm_crypto import NasneBlowfish  # noqa: E402

A_OFF, B_OFF, RFS_OFF = 0x100000, 0x380000, 0x600000
HEAD = 0x10000          # 変換が書き換える先頭の長さ(A・RFS)
B_SLOT_LEN = 0x280000   # B スロットの大きさ(0x380000〜0x600000)


def split_segments(pkg):
    """パッケージを、先頭 64 バイトのヘッダ(Blowfish)の総長で、名前つきセグメントに分ける。戻り値: {名前: bytes}"""
    segs, pos = {}, 0
    while pos < len(pkg):
        h = NasneBlowfish().chain_decrypt(pkg[pos:pos + 64])
        name = bytes(h[:4]).rstrip(b"\0").decode("latin1")
        size = int.from_bytes(h[4:8], "big")
        if size < 64 or pos + size > len(pkg):
            raise ValueError(f"セグメントの総長が不正: 位置 {pos:#x} 名前 {name!r} 総長 {size:#x}")
        segs[name] = pkg[pos:pos + size]
        pos += size
    return segs


def bknl_from_knl(knl):
    """KNL セグメントから、B スロット用の BKNL セグメントを作る(名前を BKNL にして、CRC32 を計算し直す。本体は同じ)。"""
    bf = NasneBlowfish()
    hdr = bytearray(bf.chain_decrypt(knl[:64]))
    size = int.from_bytes(hdr[4:8], "big")
    if size != len(knl):
        raise ValueError("KNL セグメントの総長がヘッダと合わない")
    hdr[0:4] = b"BKNL"
    hdr[60:64] = b"\0\0\0\0"
    crc = zlib.crc32(bytes(hdr) + knl[64:]) & 0xFFFFFFFF
    hdr[60:64] = crc.to_bytes(4, "big")
    return bf.chain_encrypt(bytes(hdr)) + knl[64:]


def derive(pkg):
    """公式パッケージ(33004400/ の 00220033 ‖ 00440055 ‖ 00550066)から、戻す 3 箇所と、想定の状態の確認用の本体を返す。"""
    segs = split_segments(pkg)
    knl, rfs = segs.get("KNL"), segs.get("RFS")
    if knl is None or rfs is None:
        raise ValueError("パッケージに KNL・RFS のセグメントが無い")
    if not (HEAD < len(knl) <= B_SLOT_LEN) or len(rfs) <= HEAD:
        raise ValueError("KNL・RFS のセグメントの大きさが想定外")
    b = bknl_from_knl(knl)
    return {
        "a_head.bin": knl[:HEAD],            # 0x100000 に書く
        "rfs_head.bin": rfs[:HEAD],          # 0x600000 に書く
        "b_slot.bin": b + b"\xff" * (B_SLOT_LEN - len(b)),   # 0x380000 に書く(2.5MB)
        "a_rest.bin": knl[HEAD:],            # 確認用: 今の SPI の 0x110000 からの内容と一致するはず
        "rfs_rest.bin": rfs[HEAD:],          # 確認用: 今の SPI の 0x610000 からの内容と一致するはず
    }


if __name__ == "__main__":
    import hashlib
    d = derive(open(sys.argv[1], "rb").read())
    for k, v in d.items():
        print(f"{k:14} {len(v):8} バイト  sha256 {hashlib.sha256(v).hexdigest()[:16]}…")
