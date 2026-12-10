#!/usr/bin/env python3
"""公式FW(KRST3101_xxxx_SECURE.dlm)の分解と、rootfs `.dlm`のヘッダ書き換え(CRC再計算)ツール。

公式パッケージは3つのセグメントの連結: KNL(SPIのKNLに書く) ‖ RFS(miniroot) ‖ DLM(rootfs、HDD sys1の00550066.dlm)。
各セグメントは先頭64Bが独自Blowfishで暗号化されたヘッダ(`[4:8]`=セグメント総長BE)。HDDのバンクdir(11002200等)の
00220033.dlm=KNL、00440055.dlm=RFS、00550066.dlm=DLM に1対1で対応し、md5まで一致する。

  ofw_tool.py split <package.dlm> <outdir>             KNL.bin / RFS.bin / DLM.bin に分解して情報表示
  ofw_tool.py patch <rootfs.dlm> <out.dlm> [--major N] ヘッダ+8(BE16、メジャーバージョン)を書き換え、CRC32を再計算
                                                       (--major省略時は変更なし=再計算のみ。元と一致すれば自己検証になる)
"""
import argparse
import os
import struct
import sys
import zlib

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from dlm_crypto import NasneBlowfish  # noqa: E402

HEADER_SIZE = 64
CRC_OFF = 0x3C


def header_of(seg: bytes) -> bytearray:
    return bytearray(NasneBlowfish().chain_decrypt(seg[:HEADER_SIZE]))


def crc_of(hdr: bytes, body: bytes) -> int:
    h = bytearray(hdr)
    h[CRC_OFF:CRC_OFF + 4] = b"\0\0\0\0"
    return zlib.crc32(body, zlib.crc32(bytes(h))) & 0xFFFFFFFF


def split(data: bytes):
    """全セグメントの長さ・CRCを検証してから、名前・生バイト列・ヘッダを返す。"""
    if not data:
        raise ValueError("パッケージが空です")
    pos, out = 0, []
    while pos < len(data):
        remaining = len(data) - pos
        if remaining < HEADER_SIZE:
            raise ValueError(f"セグメントヘッダが短い (offset={pos:#x}, 残り={remaining}バイト)")
        h = header_of(data[pos:pos + HEADER_SIZE])
        size = int.from_bytes(h[4:8], "big")
        if not HEADER_SIZE <= size <= remaining:
            raise ValueError(f"セグメント長が範囲外 (offset={pos:#x}, size={size:#x}, 残り={remaining:#x})")
        magic = bytes(h[:4]).rstrip(b"\0")
        if not magic.isalnum():
            raise ValueError(f"セグメント名が不正 (offset={pos:#x}, magic={magic!r})")
        name = magic.decode("ascii")
        if any(name == prev for prev, _, _ in out):
            raise ValueError(f"セグメント名が重複 (offset={pos:#x}, name={name})")
        seg = data[pos:pos + size]
        stored = int.from_bytes(h[CRC_OFF:CRC_OFF + 4], "big")
        if crc_of(h, seg[HEADER_SIZE:]) != stored:
            raise ValueError(f"{name}: CRC32不一致 (offset={pos:#x})")
        out.append((name, seg, h))
        pos += size
    return out


def patch(seg: bytes, major=None) -> bytes:
    """ヘッダ+8を書き換えてCRCを再計算する。元のCRCが合わないセグメントは、壊れた中身に正しいCRCを
    付け直して正規に見せてしまうため扱わない。"""
    if len(seg) < HEADER_SIZE:
        raise ValueError(f"セグメントがヘッダ長より短い ({len(seg)}バイト)")
    h = header_of(seg)
    size = int.from_bytes(h[4:8], "big")
    if size != len(seg):
        raise ValueError(f"セグメント長が合わない {size:#x} != {len(seg):#x}")
    body = seg[HEADER_SIZE:]
    stored = int.from_bytes(h[CRC_OFF:CRC_OFF + 4], "big")
    if crc_of(h, body) != stored:
        raise ValueError("元のセグメントのCRC32が一致しない(壊れている/別のファイル)")
    if major is not None:
        if not 0 <= major <= 0xFFFF:
            raise ValueError(f"--major は 0〜65535 で指定してください ({major})")
        h[8:10] = struct.pack(">H", major)
    h[CRC_OFF:CRC_OFF + 4] = struct.pack(">I", crc_of(h, body))
    return NasneBlowfish().chain_encrypt(bytes(h)) + body


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = ap.add_subparsers(dest="cmd", required=True)
    s = sub.add_parser("split"); s.add_argument("pkg"); s.add_argument("outdir")
    p = sub.add_parser("patch"); p.add_argument("src"); p.add_argument("dst"); p.add_argument("--major", type=int)
    a = ap.parse_args()
    if a.cmd == "split":
        try:
            with open(a.pkg, "rb") as f:
                segments = split(f.read())
        except ValueError as exc:
            raise SystemExit(f"エラー: {exc}") from None
        os.makedirs(a.outdir, exist_ok=True)
        for name, seg, h in segments:
            with open(os.path.join(a.outdir, name + ".bin"), "wb") as f:
                f.write(seg)
            date = bytes(h[20:52]).rstrip(b"\0").decode(errors="backslashreplace")
            print(f"{name:4s} size={len(seg):#x} +8(major)={int.from_bytes(h[8:10],'big')} flag={h[14]} "
                  f"hwtype={bytes(h[16:20]).hex()} date={date!r} crc=OK")
    else:
        with open(a.src, "rb") as f:
            seg = f.read()
        try:
            out = patch(seg, a.major)
        except ValueError as exc:
            raise SystemExit(f"エラー: {exc}") from None
        with open(a.dst, "wb") as f:
            f.write(out)
        h = header_of(out)
        print(f"{a.dst}: size={len(out):#x} +8(major)={int.from_bytes(h[8:10],'big')} "
              f"identical-to-src={out == seg}")


if __name__ == "__main__":
    main()
