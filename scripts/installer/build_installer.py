#!/usr/bin/env python3
"""自前インストーラ rootfs の tar.gz を決定的に作る。

入力: --rootfs(雛形ツリー) --busybox(mipsel busybox バイナリ)
      --keyring(Nasnebian 公開鍵) --applets(アプレット名の一覧ファイル)
出力: --out の tar.gz(mtime=0、uid/gid=0、名前順、GNU 形式)

デバイスノードは TarInfo で直接作る(ルート権限不要)。
"""
import argparse
import gzip
import io
import os
import sys
import tarfile

DIRS = [
    ("dev", 0o755), ("proc", 0o755), ("sys", 0o755), ("disk0", 0o755),
    ("p3", 0o755), ("mnt", 0o755), ("mnt/rootimg", 0o755),
    ("tmp", 0o1777), ("bin", 0o755), ("sbin", 0o755),
]
NODES = [
    # name, mode, major, minor (char devices unless noted)
    ("dev/console", 0o600, 5, 1), ("dev/null", 0o666, 1, 3),
    ("dev/zero", 0o666, 1, 5), ("dev/full", 0o666, 1, 7),
    ("dev/kmsg", 0o640, 1, 11), ("dev/urandom", 0o666, 1, 9),
]
BLOCKS = [
    ("dev/sda", 0o660, 8, 0), ("dev/sda1", 0o660, 8, 1),
    ("dev/sda2", 0o660, 8, 2), ("dev/sda3", 0o660, 8, 3),
    ("dev/loop0", 0o660, 7, 0),
]


def info(name, type_, mode, size=0, linkname="", devmaj=0, devmin=0):
    ti = tarfile.TarInfo(name)
    ti.type = type_
    ti.mode = mode
    ti.size = size
    ti.mtime = 0
    ti.uid = ti.gid = 0
    ti.uname = ti.gname = ""
    ti.linkname = linkname
    ti.devmajor = devmaj
    ti.devminor = devmin
    return ti


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--rootfs", required=True)
    ap.add_argument("--busybox", required=True)
    ap.add_argument("--keyring", required=True)
    ap.add_argument("--applets", required=True)
    ap.add_argument("--out", required=True)
    ap.add_argument("--mtdtool", default=None, help="mtdtool 静的バイナリ(BKNL 救援セグメントの書込み用。/sbin/mtdtool に置く)")
    a = ap.parse_args()

    entries = []  # (name, TarInfo, data|None)

    def add(name, ti, data=None):
        entries.append((name, ti, data))

    for name, mode in DIRS:
        add(name, info(name, tarfile.DIRTYPE, mode))
    for name, mode, maj, minv in NODES:
        add(name, info(name, tarfile.CHRTYPE, mode, devmaj=maj, devmin=minv))
    for name, mode, maj, minv in BLOCKS:
        add(name, info(name, tarfile.BLKTYPE, mode, devmaj=maj, devmin=minv))

    # 雛形ツリー(rootfs/)
    for base, _dirs, files in os.walk(a.rootfs):
        for fn in files:
            full = os.path.join(base, fn)
            rel = os.path.relpath(full, a.rootfs)
            data = open(full, "rb").read()
            executable = os.access(full, os.X_OK) or fn.endswith(".sh") or \
                rel in ("init", "installer.sh")
            add(rel, info(rel, tarfile.REGTYPE, 0o755 if executable else 0o644,
                          size=len(data)), data)
            if rel == "init":  # /sbin/init にも同じものを置く
                add("sbin/init", info("sbin/init", tarfile.REGTYPE, 0o755,
                                      size=len(data)), data)

    bb = open(a.busybox, "rb").read()
    add("bin/busybox", info("bin/busybox", tarfile.REGTYPE, 0o755, size=len(bb)), bb)
    applets = [l.strip() for l in open(a.applets) if l.strip()]
    for name in applets:
        if name == "busybox":
            continue
        add(f"bin/{name}", info(f"bin/{name}", tarfile.SYMTYPE, 0o777,
                                linkname="busybox"))

    if a.mtdtool:
        mt = open(a.mtdtool, "rb").read()
        add("sbin/mtdtool", info("sbin/mtdtool", tarfile.REGTYPE, 0o755, size=len(mt)), mt)

    kg = open(a.keyring, "rb").read()
    add("nasnebian/nasnebian-archive-keyring.gpg",
        info("nasnebian/nasnebian-archive-keyring.gpg", tarfile.REGTYPE, 0o644,
             size=len(kg)), kg)

    entries.sort(key=lambda e: e[0])
    raw = io.BytesIO()
    with tarfile.open(fileobj=raw, mode="w", format=tarfile.GNU_FORMAT) as tf:
        for _name, ti, data in entries:
            tf.addfile(ti, io.BytesIO(data) if data is not None else None)
    out = gzip.compress(raw.getvalue(), compresslevel=9, mtime=0)
    open(a.out, "wb").write(out)
    import hashlib
    print(f"installer.tar.gz: {len(out)} bytes, {len(entries)} entries, "
          f"sha256 {hashlib.sha256(out).hexdigest()}")


if __name__ == "__main__":
    main()
