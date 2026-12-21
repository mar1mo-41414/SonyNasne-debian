#!/usr/bin/env python3
"""p3(XFS)の「空の初期状態」を、PC の mkfs.xfs で作り、書かれた部分だけを小さなパッチにする。

なぜ必要か: nasne 自身の上の mkfs.xfs は、実デバイスに対して「Metadata corruption detected(xfs_agf/xfs_agi)」で失敗した
(同じコマンドが、ファイルの上では何 GB でも成功する)。nasne 側では mkfs.xfs を使わず、PC で作った結果を dd で当てる。
元の手順(docs/04)が、p3 を PC の mkfs.xfs で作っていたのと同じ考え方。

出力(--out のディレクトリ):
  manifest : 1行1操作。ブロックは 4096 バイト単位
             Z <seek> <count>                   … /dev/zero を <seek> から <count> ブロック(ログ領域のゼロ埋め)
             D <seek> <skip> <count> <sha256>   … blob の <skip> ブロック目から <count> ブロックを <seek> へ。sha256 は書いた後の読み戻し検査用
  blob     : 非ゼロのブロックの並び
先に Z(ログ領域のゼロ埋め)、あとに D(ログ領域の先頭ブロックもここに入る)の順で並べる。
使い方: p3patch.py --size <p3 のバイト数> --out <dir> [--uuid <uuid>]
"""
import argparse, hashlib, os, struct, subprocess, sys, tempfile, uuid as uuidmod

BS = 4096
MKFS = ["mkfs.xfs", "-q", "-f", "-m", "crc=0", "-d", "agcount=4", "-i", "size=256,attr=2,projid32bit=0",
        "-L", "user", "-n", "ftype=0", "-s", "size=512"]


def build(size, out, uuid=None):
    if size % BS:
        sys.exit("エラー: p3 のサイズが 4096 の倍数ではない")
    os.makedirs(out, exist_ok=True)
    # 作業ファイルは p3 と同じ大きさのスパースファイル。tmpfs(/tmp)ではなく、普通のファイルシステム(/var/tmp)に置く
    with tempfile.TemporaryDirectory(dir="/var/tmp" if os.path.isdir("/var/tmp") else None) as tmp:
        img = os.path.join(tmp, "p3.raw")
        with open(img, "wb") as f:
            f.truncate(size)
        cmd = MKFS + ["-m", "uuid=" + (uuid or str(uuidmod.uuid4())), img]
        r = subprocess.run(cmd, capture_output=True, text=True)
        if r.returncode != 0:
            sys.exit("エラー: mkfs.xfs(PC)が失敗: " + r.stderr)
        fd = os.open(img, os.O_RDONLY)
        sb = os.pread(fd, 512, 0)
        magic, bs, dblocks = struct.unpack(">4sIQ", sb[:16])
        if magic != b"XFSB" or bs != BS:
            sys.exit("エラー: 作った XFS の superblock が想定と違う")
        logstart, = struct.unpack(">Q", sb[48:56])
        agblocks, agcount = struct.unpack(">II", sb[84:92])
        logblocks, = struct.unpack(">I", sb[96:100])
        agblklog = sb[124]
        lb = (logstart >> agblklog) * agblocks + (logstart & ((1 << agblklog) - 1))
        ops, blob, nblob = [("Z", lb, logblocks)], bytearray(), 0
        pos, fsz = 0, os.fstat(fd).st_size
        while pos < fsz:
            try:
                d = os.lseek(fd, pos, os.SEEK_DATA)
            except OSError:
                break
            h = os.lseek(fd, d, os.SEEK_HOLE)
            data = os.pread(fd, h - d, d)
            i = 0
            n = len(data) // BS
            while i < n:
                if data[i*BS:(i+1)*BS] == b"\0" * BS:
                    i += 1; continue
                j = i
                while j < n and data[j*BS:(j+1)*BS] != b"\0" * BS:
                    j += 1
                chunk = data[i*BS:j*BS]
                ops.append(("D", d // BS + i, nblob, (j - i), hashlib.sha256(chunk).hexdigest()))
                blob += chunk; nblob += j - i
                i = j
            pos = h
        with open(os.path.join(out, "manifest"), "w") as f:
            for o in ops:
                f.write(" ".join(str(x) for x in o) + "\n")
        with open(os.path.join(out, "blob"), "wb") as f:
            f.write(bytes(blob))
    return {"size": size, "ops": len(ops), "blob_blocks": nblob, "log_block": lb, "log_blocks": logblocks}


if __name__ == "__main__":
    ap = argparse.ArgumentParser()
    ap.add_argument("--size", type=int, required=True)
    ap.add_argument("--out", required=True)
    ap.add_argument("--uuid")
    a = ap.parse_args()
    print(build(a.size, a.out, a.uuid))
