#!/usr/bin/env python3
"""newc cpio アーカイブを作る(ルート権限なしでデバイスノードも作れる)。

spec(gen_init_cpio 風、1行1エントリ):
  dir   <name> <mode8> <uid> <gid>
  nod   <name> <mode8> <uid> <gid> <c|b> <major> <minor>
  file  <name> <srcpath> <mode8> <uid> <gid>
  slink <name> <target> <mode8> <uid> <gid>

mtime は全部 0(再現性)。出力は生 cpio。gzip は呼び出し側で行う。
"""
import sys

S_IFMT = {"dir": 0o040000, "file": 0o100000, "slink": 0o120000,
          "c": 0o020000, "b": 0o060000}


def entry(ino, mode, uid, gid, nlink, mtime, data, devmaj, devmin,
          rdevmaj, rdevmin, name):
    namesize = len(name) + 1
    fields = [ino, mode, uid, gid, nlink, mtime, len(data), devmaj, devmin,
              rdevmaj, rdevmin, namesize, 0]
    hdr = b"070701" + b"".join(b"%08X" % f for f in fields)
    out = hdr + name.encode() + b"\0"
    out += b"\0" * ((4 - len(out) % 4) % 4)
    out += data
    out += b"\0" * ((4 - len(data) % 4) % 4)
    return out


def main():
    spec_path, out_path = sys.argv[1], sys.argv[2]
    archive = b""
    ino = 1
    for line in open(spec_path):
        line = line.strip()
        if not line or line.startswith("#"):
            continue
        parts = line.split()
        kind = parts[0]
        if kind == "dir":
            name, mode, uid, gid = parts[1], int(parts[2], 8), int(parts[3]), int(parts[4])
            archive += entry(ino, S_IFMT["dir"] | mode, uid, gid, 2, 0, b"", 0, 0, 0, 0, name)
        elif kind == "nod":
            name, mode, uid, gid = parts[1], int(parts[2], 8), int(parts[3]), int(parts[4])
            typ, maj, minv = parts[5], int(parts[6]), int(parts[7])
            archive += entry(ino, S_IFMT[typ] | mode, uid, gid, 1, 0, b"", 0, 0, maj, minv, name)
        elif kind == "file":
            name, src, mode, uid, gid = parts[1], parts[2], int(parts[3], 8), int(parts[4]), int(parts[5])
            data = open(src, "rb").read()
            archive += entry(ino, S_IFMT["file"] | mode, uid, gid, 1, 0, data, 0, 0, 0, 0, name)
        elif kind == "slink":
            name, target, mode, uid, gid = parts[1], parts[2], int(parts[3], 8), int(parts[4]), int(parts[5])
            archive += entry(ino, S_IFMT["slink"] | mode, uid, gid, 1, 0, target.encode(), 0, 0, 0, 0, name)
        else:
            raise SystemExit(f"unknown spec line: {line}")
        ino += 1
    archive += entry(ino, 0, 0, 0, 1, 0, b"", 0, 0, 0, 0, "TRAILER!!!")
    archive += b"\0" * ((512 - len(archive) % 512) % 512)
    open(out_path, "wb").write(archive)
    print(f"cpio: {len(archive)} bytes")


if __name__ == "__main__":
    main()
