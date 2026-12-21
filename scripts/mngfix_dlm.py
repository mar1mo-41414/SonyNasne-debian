#!/usr/bin/env python3
"""公式 v2.60 の rootfs(00550066.dlm)を「1 回の起動で自己修復する版」に改変する(PC 側のみ。実機には触れない)。

仕掛け(docs/04_hdd_recovery_guide.md の「1 回の起動で済む手順」):
  - ヘッダ +8 = 0 → miniroot init が /disk0/00110022.dlm(マネージャ)を、この本体の個体 ID で自動生成する(中身は不完全)
  - opt/dtvtuner/etc/startdtvtuner(procmng を起動する前)にフックを差し込み、同梱の mngfix(scripts/userspace_tools/mngfix.c の
    MIPS 静的バイナリ)で、不完全なマネージャを完全版にする。p3 が未初期化(区画だけあってゼロ)なら、公式の mkfs.xfs で XFS を作り、
    p3 の初期構造(同梱の p3init.tar.gz)と HDD 登録情報(.hai。個体 ID とディスク情報から mngfix が作る)を置く
  rootfs の差分は startdtvtuner の差し替えと、mngfix・p3init.tar.gz の追加だけ(build() が検証する)。

  python3 mngfix_dlm.py --mngfix <mngfix バイナリ> --out 00550066.dlm [--official <KRST3101_0260_SECURE.dlm>]
"""
import argparse
import gzip
import io
import os
import sys
import tarfile
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
sys.path.insert(0, os.path.join(HERE, "stage1"))
import build_dlm  # noqa: E402
import make_stage1_dlm as mk  # noqa: E402
import ofw_tool  # noqa: E402
from dlm_crypto import NasneBlowfish  # noqa: E402

START = "opt/dtvtuner/etc/startdtvtuner"
MNGFIX_IN_TAR = "opt/dtvtuner/bin/mngfix"
P3INIT_IN_TAR = "opt/dtvtuner/etc/p3init.tar.gz"
DEFAULT_HOOK = os.path.join(HERE, "stage1", "mngfix_hook.sh")

# v1.00 が作ったものとバイト一致する、世代カウンタだけのXML(個体IDもHDD IDも含まない)。docs/15_p3_structure_and_hai.md
DB_ROOT_XML = b'<?xml version="1.0" encoding="UTF-8" standalone="yes"?>\n<copy_count_mng><gen>00000002</gen></copy_count_mng>\n'
DB_SIZE = 102400


def p3init_tar_gz() -> bytes:
    """p3 の初期構造(.hai と 00000021/00000005 を除く。この2つは個体ごとに実機で作る)。nasne_hdd_rebuild.py の p3init と同じ中身。"""
    import nasne_db
    db = nasne_db.build(DB_ROOT_XML)
    db += b"\0" * (DB_SIZE - len(db))
    buf = io.BytesIO()
    gz = gzip.GzipFile(fileobj=buf, mode="wb", compresslevel=9, mtime=0)
    tw = tarfile.open(fileobj=gz, mode="w:", format=tarfile.GNU_FORMAT)

    def d(path, mode=0o755):
        ti = tarfile.TarInfo(path); ti.type = tarfile.DIRTYPE; ti.mode = mode
        ti.uid = ti.gid = 0; ti.uname = ti.gname = "root"; ti.mtime = 0
        tw.addfile(ti)

    def f(path, data, mode=0o644):
        ti = tarfile.TarInfo(path); ti.mode = mode; ti.size = len(data)
        ti.uid = ti.gid = 0; ti.uname = ti.gname = "root"; ti.mtime = 0
        tw.addfile(ti, io.BytesIO(data))

    d("00000015")
    for i in range(96):
        d(f"00000015/{i:02d}", 0o341)
    f("00000015/10000000.dat", db)
    f("00000015/10000001.dat", db)
    for p in ("00000021", "00000021/00000001", "00000021/00000002", "00000021/00000003", "opt", "opt/CMA", "opt/CMA/SCE", "opt/CMA/tmp"):
        d(p)
    d("share", 0o775); d("setup", 0o775)
    for p in ("share/VIDEO", "share/MUSIC", "share/PHOTO"):
        d(p)
    f("setup/index.html", b'<html>\n<meta http-equiv="refresh" content="0;url=/nasne_home/index.html">\n</html>\n')
    tw.close(); gz.close()
    return buf.getvalue()


def build(official: str, mngfix: bytes, hook: str = DEFAULT_HOOK, major: int = 0, log=print) -> bytes:
    """公式パッケージ(KRST3101_xxxx_SECURE.dlm)から、自己修復版の 00550066.dlm のバイト列を作る。"""
    if not (mngfix[:4] == b"\x7fELF" and mngfix[5] == 1 and int.from_bytes(mngfix[18:20], "little") == 8):
        raise SystemExit("mngfix が MIPS(リトルエンディアン)の ELF ではない(ソースの mngfix.c ではなく、ビルド済みのバイナリを渡す)")
    hook_text = open(hook, encoding="utf-8").read()
    seg = mk.load_dlm_segment(official)
    raw, _ = mk.dlm_to_tar_bytes(seg)
    members = list(mk.iter_members(raw))
    idx = [i for i, (_, m) in enumerate(members) if m.name.lstrip("./") == START]
    if not idx:
        raise SystemExit(f"公式の rootfs に {START} が無い")
    last = idx[-1]
    log(f"{START}: エントリ {len(idx)} 個(最後の #{last} を差し替える)")

    out_tar = io.BytesIO()
    gz = gzip.GzipFile(fileobj=out_tar, mode="wb", compresslevel=6, mtime=0)
    tw = tarfile.open(fileobj=gz, mode="w:", format=tarfile.GNU_FORMAT)
    for i, (tf, m) in enumerate(members):
        if i == last:
            lines = tf.extractfile(m).read().decode("utf-8", "replace").split("\n")
            if not lines[0].startswith("#!/bin/sh"):
                raise SystemExit("startdtvtuner の先頭が #!/bin/sh でない")
            new = ("\n".join([lines[0], hook_text.rstrip("\n")] + lines[1:])).encode("utf-8")
            ti = tarfile.TarInfo(m.name)
            ti.mode, ti.uid, ti.gid, ti.uname, ti.gname, ti.mtime, ti.type = m.mode, m.uid, m.gid, m.uname, m.gname, m.mtime, m.type
            ti.size = len(new)
            tw.addfile(ti, io.BytesIO(new))
        elif m.isreg():
            tw.addfile(m, tf.extractfile(m))
        else:
            tw.addfile(m)
    p3 = p3init_tar_gz()
    tw.addfile(mk.make_ti(MNGFIX_IN_TAR, mngfix, 0o755), io.BytesIO(mngfix))
    tw.addfile(mk.make_ti(P3INIT_IN_TAR, p3, 0o644), io.BytesIO(p3))
    tw.close(); gz.close()
    body = out_tar.getvalue()

    with tempfile.NamedTemporaryFile(delete=False) as t:
        t.write(seg)
    try:
        out = build_dlm.build_custom_dlm(t.name, body, encrypt_body=False)
    finally:
        os.unlink(t.name)
    h = bytearray(ofw_tool.header_of(out))
    h[4:8] = len(out).to_bytes(4, "big")
    h[8:10] = major.to_bytes(2, "big")
    h[ofw_tool.CRC_OFF:ofw_tool.CRC_OFF + 4] = ofw_tool.crc_of(h, out[64:]).to_bytes(4, "big")
    out = NasneBlowfish().chain_encrypt(bytes(h)) + out[64:]

    # 検証: ヘッダ・CRC、hwtype/日付が公式と同一、エントリの順序、変更は startdtvtuner のみ・追加は 2 つのみ
    hh = ofw_tool.header_of(out)
    oh = ofw_tool.header_of(seg)
    assert bytes(hh[:4]) == b"DLM\0" and hh[0x0E] != 1
    assert int.from_bytes(hh[4:8], "big") == len(out) and int.from_bytes(hh[8:10], "big") == major
    assert int.from_bytes(hh[0x3C:0x40], "big") == ofw_tool.crc_of(hh, out[64:]), "CRC 不一致"
    assert hh[0x10:0x34] == oh[0x10:0x34], "hwtype/日付が公式と違う"
    old, names_old = {}, []
    for tf, m in mk.iter_members(raw):
        names_old.append(m.name.lstrip("./"))
        old[m.name.lstrip("./")] = tf.extractfile(m).read() if m.isreg() else None
    new, names_new = {}, []
    with tarfile.open(fileobj=io.BytesIO(gzip.decompress(out[64:])), mode="r:") as tf:
        for m in tf:
            names_new.append(m.name.lstrip("./"))
            new[m.name.lstrip("./")] = tf.extractfile(m).read() if m.isreg() else None
    assert names_new[:len(names_old)] == names_old, "エントリの順序・数が変わっている"
    changed = [k for k in old if old[k] != new.get(k)]
    added = sorted(set(new) - set(old))
    log(f"検証: エントリ {len(names_old)} → {len(names_new)}、変更={changed}、追加={added}")
    assert changed == [START] and added == sorted([MNGFIX_IN_TAR, P3INIT_IN_TAR])
    assert b"MF=/opt/dtvtuner/bin/mngfix" in new[START] and b"$MF fix" in new[START] and new[START].count(b"procmng &") == 1
    return out


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--official", required=True, help="公式ファーム KRST3101_0260_SECURE.dlm")
    ap.add_argument("--mngfix", required=True, help="ビルド済みの mngfix(MIPS 静的バイナリ)")
    ap.add_argument("--hook", default=DEFAULT_HOOK)
    ap.add_argument("--out", required=True)
    ap.add_argument("--major", type=int, default=0)
    a = ap.parse_args()
    out = build(a.official, open(a.mngfix, "rb").read(), a.hook, a.major)
    open(a.out, "wb").write(out)
    print(f"OK: {a.out} ({len(out)} バイト、+8={a.major}、flag=0、hwtype/日付は公式と同一)")


if __name__ == "__main__":
    main()
