#!/usr/bin/env python3
"""nasne の NV(SPI の JFFS2、3,080,192 B)を読む、依存ライブラリ無しの最小の JFFS2 リーダー。

jefferson(pip)を使わずに、NV の中のファイルを取り出す。nasne 上(Debian 12 の標準の python3 だけ)でも動く。
読むだけ(書き込みはしない)。書き込み側(JFFS2 の作り直し)は mkfs.jffs2(apt の mtd-utils)を使う。

対応: ノード = dirent(0xE001)と inode(0xE002)。データの圧縮 = 無し(0)、ゼロ(1)、rtime(2)、zlib(6)。
      lzo など、ほかの圧縮のノードに当たったら、黙って読み飛ばさずにエラーにする。
      ハードリンク・特殊ファイル(デバイス・FIFO)・xattr は扱わない(NV には無い。見つけたら無視)。
読み方(JFFS2 の仕様どおり): 同じ inode のデータノードは version の小さい順に重ねる(後の version が勝つ)。
      サイズは version が最大のノードの isize。dirent は(親 ino, 名前)ごとに version が最大のものが有効で、ino=0 なら削除。
      壊れたノード(CRC 不一致)と消去済み(0xFF)・パディングは飛ばす。

使い方:
  python3 scripts/nvjffs.py ls <NV または SPI 全体(16MiB)>
  python3 scripts/nvjffs.py extract <NV または SPI 全体> <出力ディレクトリ>
"""
import os
import struct
import sys
import zlib

MAGIC = 0x1985
T_DIRENT, T_INODE = 0xE001, 0xE002
NV_OFFSET, NV_SIZE = 0xD00000, 47 * 65536
ERASE = 0x10000

def _crc_jffs2(data):
    """JFFS2 の crc32(0, data) = 初期値 0・最終反転なしの CRC-32。zlib.crc32(data, v) は内部で ~v を初期値にして最後に反転するので、
    v=0xffffffff を渡して結果をもう一度反転すると同じ値になる"""
    return (~zlib.crc32(data, 0xffffffff)) & 0xffffffff


def _rtime_decompress(src, dstlen):
    positions = [0] * 256
    out = bytearray()
    pos = 0
    while len(out) < dstlen:
        if pos >= len(src):
            raise ValueError("rtime: 入力が足りない")
        value = src[pos]; pos += 1
        out.append(value)
        if pos >= len(src):
            raise ValueError("rtime: 入力が足りない(repeat)")
        repeat = src[pos]; pos += 1
        backoffs = positions[value]
        positions[value] = len(out)
        if repeat:
            for _ in range(repeat):
                if len(out) >= dstlen:
                    break
                out.append(out[backoffs])
                backoffs += 1
    return bytes(out[:dstlen])


def _decompress(compr, data, dsize):
    if compr == 0:
        return data[:dsize]
    if compr == 1:
        return b"\0" * dsize
    if compr == 2:
        return _rtime_decompress(data, dsize)
    if compr == 6:
        out = zlib.decompress(data)
        if len(out) != dsize:
            raise ValueError(f"zlib: 展開後のサイズが違う({len(out)} / {dsize})")
        return out
    raise ValueError(f"未対応の圧縮 {compr}(lzo など)。jefferson を使ってください")


def nv_of(data):
    """入力が SPI 全体(16MiB)なら NV の範囲を、NV だけ(3,080,192 B)ならそのまま返す"""
    if len(data) == 16 * 1024 * 1024:
        return data[NV_OFFSET:NV_OFFSET + NV_SIZE]
    if len(data) == NV_SIZE:
        return data
    raise ValueError(f"入力のサイズ {len(data)} が SPI 全体(16MiB)でも NV だけ({NV_SIZE})でもない")


def parse(nv):
    """ノードを読んで、{ino: {...}} の形で有効な内容を返す。(dirents, inodes)"""
    dirents = {}      # (pino, name) → (version, ino, type)
    inodes = {}       # ino → {"mode": , "nodes": [(version, offset, dsize, isize, compr, data)], "isize": (version, isize)}
    n = len(nv)
    bad = 0
    for blk in range(0, n, ERASE):
        off = blk
        end = blk + ERASE
        while off + 12 <= end:
            magic, nodetype, totlen, hdr_crc = struct.unpack_from("<HHII", nv, off)
            if magic != MAGIC:
                off += 4
                continue
            if _crc_jffs2(nv[off:off + 8]) != hdr_crc or totlen < 12 or off + totlen > end:
                bad += 1
                off += 4
                continue
            body = nv[off:off + totlen]
            if nodetype == T_DIRENT:
                pino, version, ino, mctime, nsize, dtype = struct.unpack_from("<IIIIBB", body, 12)
                node_crc, name_crc = struct.unpack_from("<II", body, 32)
                name = body[40:40 + nsize]
                # node_crc は先頭 32 バイト(node_crc と name_crc の直前まで)の CRC。name_crc は名前の CRC
                if len(name) != nsize or _crc_jffs2(body[:32]) != node_crc or _crc_jffs2(name) != name_crc:
                    bad += 1
                    off += (totlen + 3) & ~3
                    continue
                key = (pino, name)
                if key not in dirents or dirents[key][0] < version:
                    dirents[key] = (version, ino, dtype)
            elif nodetype == T_INODE:
                (ino, version, mode, uid, gid, isize, atime, mtime, ctime, doff, csize, dsize,
                 compr, ucompr, flags, data_crc, node_crc) = struct.unpack_from("<IIIHHIIIIIIIBBHII", body, 12)
                if _crc_jffs2(body[:60]) != node_crc:
                    bad += 1
                    off += (totlen + 3) & ~3
                    continue
                data = body[68:68 + csize]
                if _crc_jffs2(data) != data_crc:
                    bad += 1
                    off += (totlen + 3) & ~3
                    continue
                e = inodes.setdefault(ino, {"mode": mode, "nodes": [], "isize": (0, 0)})
                if version >= e["isize"][0]:
                    e["isize"] = (version, isize)
                    e["mode"] = mode
                e["nodes"].append((version, doff, dsize, compr, data))
            off += (totlen + 3) & ~3
    return dirents, inodes, bad


def file_bytes(entry):
    """inode のデータノードを version 順に重ねて、ファイルの中身を作る"""
    isize = entry["isize"][1]
    buf = bytearray(isize)
    for version, doff, dsize, compr, data in sorted(entry["nodes"], key=lambda x: x[0]):
        if compr not in (0, 1, 2, 6):
            raise ValueError(f"未対応の圧縮 {compr}")
        raw = _decompress(compr, data, dsize)
        end = doff + len(raw)
        if end > len(buf):
            buf.extend(b"\0" * (end - len(buf)))
        buf[doff:end] = raw
    return bytes(buf[:isize])


S_IFMT, S_IFDIR, S_IFREG = 0o170000, 0o040000, 0o100000


def tree(nv):
    """{パス: bytes(ファイル) または None(ディレクトリ)} と、壊れたノード数"""
    dirents, inodes, bad = parse(nv)
    children = {}
    for (pino, name), (version, ino, dtype) in dirents.items():
        if ino == 0:
            continue
        children.setdefault(pino, []).append((name.decode("latin1"), ino))
    out = {}

    def walk(pino, prefix):
        for name, ino in sorted(children.get(pino, [])):
            path = prefix + name
            e = inodes.get(ino)
            if e is None:
                continue
            kind = e["mode"] & S_IFMT
            if kind == S_IFDIR:
                out[path] = None
                walk(ino, path + "/")
            elif kind == S_IFREG:
                out[path] = file_bytes(e)

    walk(1, "")
    return out, bad


def extract(nv, outdir):
    t, bad = tree(nv)
    for path, data in t.items():
        full = os.path.join(outdir, path)
        if data is None:
            os.makedirs(full, exist_ok=True)
        else:
            os.makedirs(os.path.dirname(full), exist_ok=True)
            with open(full, "wb") as f:
                f.write(data)
    return t, bad


def main():
    if len(sys.argv) < 3 or sys.argv[1] not in ("ls", "extract"):
        sys.exit(__doc__)
    nv = nv_of(open(sys.argv[2], "rb").read())
    if sys.argv[1] == "ls":
        t, bad = tree(nv)
        for p, d in t.items():
            print(("d " if d is None else "f ") + f"{0 if d is None else len(d):>8}  {p}")
        print(f"壊れたノード(CRC 不一致): {bad}")
    else:
        if len(sys.argv) != 4:
            sys.exit(__doc__)
        os.makedirs(sys.argv[3], exist_ok=True)
        t, bad = extract(nv, sys.argv[3])
        print(f"{len(t)} 項目を {sys.argv[3]} に取り出しました(壊れたノード {bad})")


if __name__ == "__main__":
    main()
