#!/usr/bin/env python3
"""完全自作セグメント(KNL/RFS/DLM)の生成・検証ライブラリ。

設計: docs/claude/2026-11-12-debian-dlm-from-scratch-design.md §5
実測フォーマット(公式 KRST3101_0260_SECURE.dlm の3セグメントで確認済み):

  ヘッダ64バイト(平文。格納時は Blowfish-CBC 暗号化、IV=0):
    +0x00  4B  マジック("KNL\\0" / "RFS\\0" / "DLM\\0")
    +0x04  4B  セグメント全長(ヘッダ込み、BE)
    +0x08  2B  バージョン major(BE16)、+0x0A 2B sub(BE16)、+0x0C 1B = 0
    +0x0D  1B  gzip フラグ(0x10 = 本体が gzip。KNL のみ 0x10)
    +0x0E  1B  本体暗号化フラグ(1 = Blowfish-CBC。KNL のみ 1)
    +0x0F  1B  = 0
    +0x10  4B  hwtype = 0x03010000(BE)
    +0x14 32B  日付文字列(ctime 形式、NUL 終端+ゼロ詰め)
    +0x34  8B  ゼロ
    +0x3C  4B  CRC32(BE)。範囲は「このフィールドをゼロにした平文ヘッダ64B ‖
               格納形の本体バイト列」(zlib.crc32)

  本体:
    KNL: gzip(ペイロード) を8の倍数にゼロ詰めしてから Blowfish-CBC 暗号化
         (4段目ブートの処理は scripts/build_knl.py の parse_segment が正)
    RFS: gzip 済み newc cpio を平文のまま格納(公式 RFS も同形:
         セグメントの gzip フラグは 0 で、カーネルが initramfs の
         マジックを見て展開する)
    DLM: rootfs の tar.gz を平文のまま格納(flag=0。自作 DLM は v3.61 以来
         すべて flag=0 で適用段・miniroot 読取の受理実績がある)

公式セグメントのヘッダは一切テンプレートに使わない。全フィールドを
上記の確定事実から生成する(hwtype・マジック・鍵パラメータ等の
フォーマット定数は相互運用のための事実であり、Sony の著作物の
バイト列のコピーではない。設計文書 §8.3 の整理どおり)。

版数は3セグメントともパッケージ版数にそろえる。公式は KNL=1.72 /
RFS=1.50 / DLM=2.60 とセグメントごとに別値だが、適用段の版数ゲートは
DLM ヘッダを見ると静的に読め、成功分岐が KNL ヘッダも見る可能性が
残る(feasibility §3.3)ため、全セグメント同値が最も安全な自前値。
"""
import gzip
import io
import struct
import sys
import time
import zlib
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent.parent))
from dlm_crypto import NasneBlowfish  # noqa: E402

HDR_LEN = 64
HWTYPE = 0x03010000
KNL_SLOT_MAX = 0x280000  # 2,621,440
RFS_SLOT_MAX = 0x380000  # 3,670,016
GUNZIP_MAX = 0x800000    # 4段目の展開上限 8MB

_WDAY = ["Mon", "Tue", "Wed", "Thu", "Fri", "Sat", "Sun"]
_MON = ["Jan", "Feb", "Mar", "Apr", "May", "Jun",
        "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"]


def ctime_str(epoch: float | None = None) -> str:
    """公式の日付文字列と同じ ctime 形式(例: 'Mon Jun 17 18:31:10 2013')。

    地方時ではなく UTC で組み立てる(チェックは文字列の自己整合性のみで、
    時刻そのものの意味は無いため)。"""
    t = time.gmtime(epoch if epoch is not None else time.time())
    return "%s %s %2d %02d:%02d:%02d %04d" % (
        _WDAY[t.tm_wday], _MON[t.tm_mon - 1], t.tm_mday,
        t.tm_hour, t.tm_min, t.tm_sec, t.tm_year)


def _plain_header(magic: bytes, total_size: int, vmajor: int, vsub: int,
                  gz_flag: int, enc_flag: int, date: str) -> bytearray:
    """CRC フィールドをゼロにした平文ヘッダを組み立てる。"""
    assert len(magic) == 3
    h = bytearray(HDR_LEN)
    h[0:3] = magic
    h[4:8] = struct.pack(">I", total_size)
    h[8:10] = struct.pack(">H", vmajor)
    h[10:12] = struct.pack(">H", vsub)
    # +0x0C = 0, +0x0F = 0, +0x34.. = 0(bytearray の初期値)
    h[0x0D] = gz_flag
    h[0x0E] = enc_flag
    h[0x10:0x14] = struct.pack(">I", HWTYPE)
    d = date.encode("ascii")[:31]
    h[0x14:0x14 + len(d)] = d
    return h


def _finish_header(h: bytearray, stored_body: bytes) -> bytes:
    """CRC を計算して格納し、ヘッダを暗号化して本体と連結する。"""
    crc = zlib.crc32(bytes(h))
    crc = zlib.crc32(stored_body, crc) & 0xFFFFFFFF
    h[0x3C:0x40] = struct.pack(">I", crc)
    return NasneBlowfish().chain_encrypt(bytes(h)) + stored_body


def build_knl_segment(payload: bytes, vmajor: int, vsub: int,
                      date: str) -> bytes:
    """KNL セグメント。payload は4段目が gunzip して物理 0x10000000 へ
    展開する生イメージ(チェーンローダー方式では xcloader.knl.bin)。"""
    if len(payload) > GUNZIP_MAX:
        raise ValueError(f"KNL ペイロード展開後 {len(payload)} バイト > 8MB 上限")
    buf = io.BytesIO()
    with gzip.GzipFile(fileobj=buf, mode="wb", compresslevel=9, mtime=0) as g:
        g.write(payload)
    gz = buf.getvalue()
    gz += b"\0" * ((-len(gz)) % 8)  # ローダは8の倍数分のみ復号する
    body = NasneBlowfish().chain_encrypt(gz)
    total = HDR_LEN + len(body)
    if total > KNL_SLOT_MAX:
        raise ValueError(f"KNL セグメント {total} バイト > スロット上限 {KNL_SLOT_MAX}")
    h = _plain_header(b"KNL", total, vmajor, vsub, 0x10, 1, date)
    return _finish_header(h, body)


def build_rfs_segment(cpio_gz: bytes, vmajor: int, vsub: int,
                      date: str) -> bytes:
    """RFS セグメント。本体は gzip 済み newc cpio(平文格納)。"""
    if cpio_gz[:2] != b"\x1f\x8b":
        raise ValueError("RFS 本体は gzip 済み cpio でなければならない")
    total = HDR_LEN + len(cpio_gz)
    if total > RFS_SLOT_MAX:
        raise ValueError(f"RFS セグメント {total} バイト > スロット上限 {RFS_SLOT_MAX}")
    h = _plain_header(b"RFS", total, vmajor, vsub, 0x00, 0, date)
    return _finish_header(h, cpio_gz)


def build_dlm_segment(rootfs_targz: bytes, vmajor: int, vsub: int,
                      date: str) -> bytes:
    """DLM セグメント。本体は rootfs の tar.gz(平文格納、flag=0)。"""
    if rootfs_targz[:2] != b"\x1f\x8b":
        raise ValueError("DLM 本体は tar.gz でなければならない")
    total = HDR_LEN + len(rootfs_targz)
    h = _plain_header(b"DLM", total, vmajor, vsub, 0x00, 0, date)
    return _finish_header(h, rootfs_targz)


def parse_own_segment(seg: bytes) -> dict:
    """自作セグメント1個の検証(適用段・ローダ側チェックの再現)。

    戻り値: dict(ok, reason, magic, version, date, payload …)。
    KNL は本体の復号+gunzip まで行い payload を返す。"""
    bf = NasneBlowfish()
    if len(seg) < HDR_LEN:
        return {"ok": False, "reason": "64バイト未満"}
    hdr = bytearray(bf.chain_decrypt(seg[:HDR_LEN]))
    magic = bytes(hdr[0:3]).decode("ascii", "replace")
    size = struct.unpack(">I", hdr[4:8])[0]
    r = {"magic": magic, "size": size,
         "version": (struct.unpack(">H", hdr[8:10])[0],
                     struct.unpack(">H", hdr[10:12])[0]),
         "gz_flag": hdr[0x0D], "enc_flag": hdr[0x0E],
         "hwtype": struct.unpack(">I", hdr[0x10:0x14])[0],
         "date": bytes(hdr[0x14:0x34]).rstrip(b"\0").decode("ascii", "replace"),
         "ok": False, "reason": ""}
    if size != len(seg):
        r["reason"] = f"サイズフィールド {size} != 実長 {len(seg)}"
        return r
    if r["hwtype"] != HWTYPE:
        r["reason"] = f"hwtype {r['hwtype']:#x} != {HWTYPE:#x}"
        return r
    stored = struct.unpack(">I", hdr[0x3C:0x40])[0]
    hdr[0x3C:0x40] = b"\0\0\0\0"
    calc = zlib.crc32(bytes(hdr))
    calc = zlib.crc32(seg[HDR_LEN:], calc) & 0xFFFFFFFF
    r["crc_stored"] = stored
    r["crc_calc"] = calc
    if calc != stored:
        r["reason"] = f"CRC 不一致 stored={stored:#010x} calc={calc:#010x}"
        return r
    body = seg[HDR_LEN:]
    if hdr[0x0E] == 1:
        n = len(body) // 8 * 8
        body = bf.chain_decrypt(body[:n]) + body[n:]
    if hdr[0x0D] == 0x10:
        d = zlib.decompressobj(-zlib.MAX_WBITS)
        hl = 10  # gzip 最小ヘッダ。FEXTRA 等は自前生成では使わない
        try:
            payload = d.decompress(body[hl:])
        except Exception as e:  # noqa: BLE001
            r["reason"] = f"gunzip 失敗: {e}"
            return r
        r["payload"] = payload
    else:
        r["payload"] = body
    r["ok"] = True
    return r
