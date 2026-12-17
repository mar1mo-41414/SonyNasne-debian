#!/usr/bin/env python3
"""KNL セグメントを build_knl.build_segment と同じ手順で作るが、deflate 本体
だけ zopfli 製に差し替えたもの。枠組み (64 バイトヘッダ、テンプレートの
gzip ヘッダ流用、CRC32/ISIZE トレーラ、8 バイト詰め、Blowfish-CBC、
ヘッダ CRC) は build_knl.py と同一で、展開結果はバイト単位で一致する。
zopfli の分だけセグメントが小さくなる (実測は docs/claude/2026-11-22-rescue-boot-s1.md)。

使い方:
  zopfli_segment.py <spi.bin> <out_segment.bin> --kernel vmlinux.knl.bin
                    [--slot KNL] [--raw] [--zopfli /path/to/zopfli] [--iters 15]
"""
import argparse
import struct
import subprocess
import sys
import zlib
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "scripts"))
import build_knl as bk  # noqa: E402


def build_segment_zopfli(template_seg: bytes, kernel_path: str, name: str,
                         zopfli: str, iters: int) -> bytes:
    bf = bk.NasneBlowfish()
    hdr = bytearray(bf.chain_decrypt(template_seg[:64]))
    assert hdr[14] == 1 and hdr[13] == 0x10, "雛形がKNL形式(Blowfish+gzip)ではない"
    orig = bk.parse_segment(template_seg)
    assert orig["ok"], orig["reason"]
    hlen = bk.gz_header_len(orig["body"])
    kernel = Path(kernel_path).read_bytes()

    deflate = subprocess.run(
        [zopfli, "--deflate", f"--i{iters}", "-c", kernel_path],
        check=True, capture_output=True).stdout
    # 生 deflate であること (payload と一致する展開になること) を確認する
    d = zlib.decompressobj(-15)
    if d.decompress(deflate) + d.flush() != kernel:
        raise SystemExit("zopfli の出力が生 deflate として payload と一致しない")

    gz = orig["body"][:hlen] + deflate
    gz += struct.pack("<II", zlib.crc32(kernel) & 0xFFFFFFFF, len(kernel) & 0xFFFFFFFF)
    gz += b"\0" * ((-len(gz)) % 8)
    body = bf.chain_encrypt(gz)
    size = 64 + len(body)
    if size > bk.SLOT_SIZE:
        raise SystemExit(f"セグメント {size:#x} がパーティション {bk.SLOT_SIZE:#x} を超える")
    hdr[:4] = name.encode().ljust(4, b"\0")
    hdr[4:8] = size.to_bytes(4, "big")
    hdr[60:64] = b"\0\0\0\0"
    crc = zlib.crc32(bytes(hdr) + body) & 0xFFFFFFFF
    hdr[60:64] = crc.to_bytes(4, "big")
    return bf.chain_encrypt(bytes(hdr)) + body


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__,
                                 formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("spi")
    ap.add_argument("out")
    ap.add_argument("--kernel", required=True)
    ap.add_argument("--slot", default="KNL", choices=["KNL", "BKNL"])
    ap.add_argument("--raw", action="store_true")
    ap.add_argument("--zopfli", default="zopfli")
    ap.add_argument("--iters", type=int, default=15)
    a = ap.parse_args()

    spi = Path(a.spi).read_bytes()
    seg = bk.read_slot(spi, a.slot, raw=a.raw)
    new_seg = build_segment_zopfli(seg, a.kernel, a.slot, a.zopfli, a.iters)
    chk = bk.parse_segment(new_seg)
    assert chk["ok"] and chk["kernel"] == Path(a.kernel).read_bytes(), \
        "再構築セグメントの自己検証に失敗: " + chk["reason"]
    Path(a.out).write_bytes(new_seg)
    print(f"{a.slot} セグメント {len(new_seg):#x} バイトを書き出し"
          f"(自己検証OK, CRC32 {chk['crc_calc']:#010x}, zopfli i{a.iters})")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
