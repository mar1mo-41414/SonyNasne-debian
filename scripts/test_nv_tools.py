#!/usr/bin/env python3
"""scripts/nvjffs.py(純 Python の JFFS2 リーダー)と scripts/nv_registry.py(NV の登録表の判定・書き換え)の単体試験。
試験データ(実機の NV)は要らない: mkfs.jffs2(apt の mtd-utils)で人工の NV を作って使う。

  python3 scripts/test_nv_tools.py
"""
import os
import random
import shutil
import struct
import subprocess
import sys
import tempfile
import zlib

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import dlm_crypto as dc  # noqa: E402
import nasne_db  # noqa: E402
import nv_registry as N  # noqa: E402
import nvjffs  # noqa: E402

n_ok = n_ng = 0


def check(cond, msg):
    global n_ok, n_ng
    if cond:
        n_ok += 1
    else:
        n_ng += 1
        print("NG:", msg)


def mkjffs2(tree_dir, extra=()):
    out = tempfile.mktemp(suffix=".jffs2")
    subprocess.run([N.tool("mkfs.jffs2"), "-q", "-d", tree_dir, "-o", out, "-e", "0x10000", "-l", "-s", "0x1000", "-U",
                    f"--pad={N.NV_SIZE}"] + list(extra), check=True)
    data = open(out, "rb").read()
    os.unlink(out)
    return data


def tree_dir_of(d):
    out = {}
    for root, dirs, files in os.walk(d):
        for n in dirs:
            out[os.path.relpath(os.path.join(root, n), d)] = None
        for n in files:
            out[os.path.relpath(os.path.join(root, n), d)] = open(os.path.join(root, n), "rb").read()
    return out


def test_reader():
    rnd = random.Random(1)
    with tempfile.TemporaryDirectory() as td:
        files = {
            "empty": b"",
            "small.txt": b"hello nasne\n",
            "repeat": b"ABCDABCD" * 3000,                                  # 圧縮されやすい(複数ノード)
            "random": bytes(rnd.getrandbits(8) for _ in range(20000)),     # 圧縮されにくい(無圧縮ノード)
            "zeros": b"\0" * 10000,
            "dir1/dir2/deep.bin": bytes(range(256)) * 40,
            "dir1/other": b"x" * 5000,
        }
        for k, v in files.items():
            p = os.path.join(td, "src", k)
            os.makedirs(os.path.dirname(p), exist_ok=True)
            open(p, "wb").write(v)
        want = tree_dir_of(os.path.join(td, "src"))
        # 圧縮の方式ごとに作って、読み戻す(none / zlib / rtime / 既定=mkfs の選択)
        for label, extra in (("none", ["-m", "none"]), ("zlib", ["-m", "priority", "-X", "zlib", "-x", "rtime", "-x", "lzo"]),
                             ("rtime", ["-m", "priority", "-X", "rtime", "-x", "zlib", "-x", "lzo"]), ("既定", [])):
            try:
                img = mkjffs2(os.path.join(td, "src"), extra)
            except subprocess.CalledProcessError:
                print(f"SKIP: mkfs.jffs2 が圧縮 {label} を作れない")
                continue
            got, bad = nvjffs.tree(img)
            check(got == want, f"{label}: 読み戻しが一致しない(差: {sorted(set(got) ^ set(want))[:3]}、"
                               f"内容差: {[k for k in want if got.get(k) != want[k]][:3]})")
            check(bad == 0, f"{label}: 新しく作ったイメージに壊れたノード {bad} 件")
        # 壊れたノード: データの 1 バイトを書き換えると、そのノードは捨てられ(読み飛ばされ)、ほかは読める
        img = bytearray(mkjffs2(os.path.join(td, "src"), ["-m", "none"]))
        i = img.find(b"hello nasne\n")
        check(i > 0, "試験の前提: 小さいファイルの中身がイメージに見つからない")
        img[i] ^= 0xff
        got, bad = nvjffs.tree(bytes(img))
        check(bad >= 1 and got.get("small.txt") != files["small.txt"], "壊れたデータノードを検出できない")
        check(got.get("dir1/other") == files["dir1/other"], "壊れたノード以外が読めない")
        # 入力のサイズの検査
        try:
            nvjffs.nv_of(b"\0" * 100)
            check(False, "サイズの違う入力を拒否しない")
        except ValueError:
            check(True, "")
        check(len(nvjffs.nv_of(b"\xff" * (16 << 20))) == nvjffs.NV_SIZE, "SPI 全体(16MiB)から NV の範囲を取れない")


def record(flag, name, fs, vendor, model, serial):
    r = bytearray(N.REC)
    struct.pack_into("<I", r, 0, flag)
    for off, size, text in ((4, 256, name), (260, 16, fs), (276, 256, vendor), (532, 256, model), (788, 256, serial)):
        r[off:off + len(text.encode())] = text.encode()
    return bytes(r)


def make_nv(internal, external=True, gen_internal=2, with_internal=True):
    """人工の NV: 登録表 10000100(内蔵のみ)・20000100(内蔵 + 外付け)と、hdd_mng"""
    td = tempfile.mkdtemp()
    tree = os.path.join(td, "tree")
    os.makedirs(os.path.join(tree, "00000015"))
    os.makedirs(os.path.join(tree, "00000004"))
    open(os.path.join(tree, "00000004", "keep"), "wb").write(b"unrelated file that must survive\n" * 20)
    ext = record(1, "", "vfat", "EXTVENDOR", "EXT Storage", "EXTSERIAL0001")
    t1 = (record(1, "hdd0", "xfs", *internal) if with_internal else b"") + b"\0" * N.REC * 2
    t2 = (record(1, "hdd0", "xfs", *internal) if with_internal else b"") + (ext if external else b"")
    for name, body in (("10000100", t1), ("20000100", t2)):
        plain = body.ljust(8192, b"\0")
        open(os.path.join(tree, name), "wb").write(N.encode(plain))
    xml = (b'<?xml version="1.0" encoding="UTF-8" standalone="yes"?>\n<hdd_mng><hdd><d_id>00000000</d_id><set_id>026b74d7</set_id>'
           + f"<gen>{gen_internal:08x}</gen>".encode() + b'</hdd><hdd><d_id>00000001</d_id><set_id>77f8fd49</set_id><gen>00000002</gen></hdd></hdd_mng>\n')
    for n in ("11111111.dat", "11111112.dat"):
        open(os.path.join(tree, "00000015", n), "wb").write(nasne_db.build(xml, pad=10240))
    nv = mkjffs2(tree)
    shutil.rmtree(td)
    return nv


def test_registry():
    cur = ("ATA", "TESTDISK CURRENT", "CURRENTSERIAL1")
    nv = make_nv(cur)
    check(len(nv) == N.NV_SIZE, f"人工の NV のサイズ {len(nv)}")
    # 判定
    check(N.internal_state(nv, *cur)[0] == "match", "一致を判定できない")
    check(N.internal_state(nv, "ATA", "TESTDISK CURRENT", "OTHERSERIAL")[0] == "differs", "シリアル違いを判定できない")
    check(N.internal_state(nv, "ATA", "TESTDISK DEAD", "CURRENTSERIAL1")[0] == "differs", "モデル違いを判定できない")
    check(N.internal_state(nv, "XXX", "TESTDISK CURRENT", "CURRENTSERIAL1")[0] == "differs", "ベンダ違いを判定できない")
    empty = make_nv(cur, with_internal=False)
    check(N.internal_state(empty, *cur)[0] == "none", "内蔵のレコードが無い NV を判定できない")
    # hdd_mng
    g = N.hdd_mng_gens(nv)
    check(g == {"00000000": ("026b74d7", "00000002"), "00000001": ("77f8fd49", "00000002")}, f"hdd_mng: {g}")
    check(N.hdd_mng_gens(make_nv(cur, gen_internal=0xf))["00000000"][1] == "0000000f", "世代 f を読めない")
    # 書き換え: 内蔵だけが新しい HDD になり、外付け・hdd_mng・無関係のファイルはそのまま
    new_id = ("ATA", "TESTDISK DEAD", "DEADSERIAL0001")
    new, changed = N.rewrite_nv(nv, *new_id)
    check(sorted(changed) == ["10000100", "20000100"], f"書き換えたファイル: {changed}")
    check(len(new) == N.NV_SIZE, "書き換え後の NV のサイズ")
    check(N.internal_state(new, *new_id)[0] == "match", "書き換え後が新しい HDD と一致しない")
    tabs = N.read_tables(new)
    ext = [r for r in tabs["20000100"] if r["fs"] == "vfat"]
    check(len(ext) == 1 and ext[0]["serial"] == "EXTSERIAL0001" and ext[0]["model"] == "EXT Storage", "外付けのレコードが変わった")
    check(len(tabs["10000100"]) == 1, "10000100 のレコード数")
    check(N.hdd_mng_gens(new) == g, "hdd_mng が変わった")
    a, _ = nvjffs.tree(nv)
    b, _ = nvjffs.tree(new)
    diff = sorted(k for k in a if a[k] != b.get(k))
    check(diff == ["10000100", "20000100"], f"登録表以外のファイルが変わった: {diff}")
    check(b["00000004/keep"] == a["00000004/keep"], "無関係のファイルが変わった")
    # 同じ HDD への書き換えは、内容として元と同じ(冪等)
    again, ch2 = N.rewrite_nv(new, *new_id)
    check(nvjffs.tree(again)[0] == b and ch2 == [], f"同じ HDD への書き換えで内容が変わった({ch2})")
    # 内蔵のレコードが無い NV は、何も書かずに例外
    try:
        N.rewrite_nv(empty, *new_id)
        check(False, "内蔵のレコードが無い NV を書き換えた")
    except N.NvError:
        check(True, "")
    # モデルは 16 文字に切る(NV の形式)
    long_new, _ = N.rewrite_nv(nv, "ATA", "TOSHIBA MQ01ABF050 EXTRA", "SER1")
    check(N.read_tables(long_new)["10000100"][0]["model"] == "TOSHIBA MQ01ABF0", "モデルを 16 文字に切っていない")
    check(N.internal_state(long_new, "ATA", "TOSHIBA MQ01ABF050 EXTRA", "SER1")[0] == "match", "長いモデル名の一致判定")
    # 外付けが無い NV でも書き換えられる
    noext = make_nv(cur, external=False)
    r2, _ = N.rewrite_nv(noext, *new_id)
    check(N.internal_state(r2, *new_id)[0] == "match", "外付けの無い NV の書き換え")


if __name__ == "__main__":
    for tool in ("mkfs.jffs2", "jffs2dump"):
        try:
            N.tool(tool)
        except SystemExit as e:
            sys.exit(f"{e}")
    test_reader()
    test_registry()
    print(f"結果: {n_ok} 項目 OK、{n_ng} 項目 NG")
    sys.exit(1 if n_ng else 0)
