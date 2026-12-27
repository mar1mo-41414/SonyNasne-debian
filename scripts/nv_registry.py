#!/usr/bin/env python3
"""nasne の NV(SPI の JFFS2)にある「登録ストレージ表」を読む・書き換える。

NV(SPI の 0xD00000〜、47×64KiB = 3,080,192 B の JFFS2)の `10000100`・`20000100` は、本体が覚えている登録 HDD の表
(1 台 1044 バイトのレコード。先頭 4B=使用中フラグ、+0x004 デバイス名、+0x104 FS、+0x114 ベンダ、+0x214 モデル(先頭16文字)、+0x314 シリアル)。
ファイルは `[CRC32(LE)][Blowfish chain_decrypt の平文]`(.dlm と同じ鍵)。HDD を別の個体に換えると、ここに残った旧 HDD の登録と
新しい HDD が食い違い、公式アプリが起動の約40秒後に固まる(docs/24)。NV を空にせずに、登録だけを新しい HDD に書き換えるための道具。

  show    <入力>                                    登録表の内容を表示(入力は SPI 全体 16MiB か、NV だけの 3,080,192 B)
  rewrite <入力> --out <出力> --serial S [--model M] [--vendor V]
                                                    内蔵 HDD(hdd0 / xfs)の登録を、新しい HDD のモデル/シリアルに書き換える。
                                                    入力が SPI 全体なら出力も SPI 全体(NV の範囲だけが変わる)。そのまま flashrom で書ける。
外部ツール: mkfs.jffs2 と jffs2dump(apt の mtd-utils。作り直しと検証)。NV の読み出しは scripts/nvjffs.py(依存無しの純 Python。jefferson は不要)。
NV の中のほかのファイルは一切変えない(再構築した JFFS2 から読み戻して照合する)。

ライブラリとしても使う(公式へ戻す scripts/ofwreturn/stage_return_ofw.py が、旧 HDD 無しの換装で NV の内蔵のレコードを今の HDD に直す):
  internal_state(nv, vendor, model, serial) → ("match" | "differs" | "none", 内蔵のレコード一覧)
  rewrite_nv(nv, vendor, model, serial)     → (新しい NV, 実際に内容が変わったファイル名のリスト)
  hdd_mng_gens(nv)                          → {d_id: (set_id, gen)}(NV の hdd_mng。内蔵は d_id 0)
"""
import argparse
import filecmp
import os
import shutil
import struct
import subprocess
import sys
import tempfile
import zlib

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import dlm_crypto as dc  # noqa: E402
import nvjffs  # noqa: E402

NV_OFFSET = 0xD00000
NV_SIZE = 47 * 65536
REC = 1044
TABLES = ("10000100", "20000100")   # 登録表(`…0101` は空の副。1100/1101 は触らない)


def tool(name):
    p = shutil.which(name) or next((c for c in (f"/usr/sbin/{name}", f"/sbin/{name}", os.path.expanduser(f"~/.local/bin/{name}")) if os.path.exists(c)), None)
    if not p or not os.path.exists(p):
        sys.exit(f"エラー: {name} が見つからない(mkfs.jffs2/jffs2dump は apt の mtd-utils)")
    return p


def split_input(data):
    """(全体, nv_offset or None, nv_bytes)"""
    if len(data) == 16 * 1024 * 1024:
        return data, NV_OFFSET, data[NV_OFFSET:NV_OFFSET + NV_SIZE]
    if len(data) == NV_SIZE:
        return data, None, data
    sys.exit(f"エラー: 入力のサイズ {len(data)} が SPI 全体(16MiB)でも NV だけ({NV_SIZE})でもない")


def extract(nv, outdir):
    """NV(JFFS2)の中身を outdir/tree に取り出す(scripts/nvjffs.py。jefferson は使わない)"""
    tree = os.path.join(outdir, "tree")
    os.makedirs(tree, exist_ok=True)
    t, bad = nvjffs.extract(nv, tree)
    if not t:
        sys.exit("エラー: NV から JFFS2 のファイルを 1 つも読めない(NV ではない、または壊れている)")
    return tree


def decode(path):
    raw = open(path, "rb").read()
    plain = bytes(dc.NasneBlowfish().chain_decrypt(raw[4:]))
    if zlib.crc32(plain) & 0xffffffff != struct.unpack("<I", raw[:4])[0]:
        sys.exit(f"エラー: {path} の CRC が合わない(壊れている、または登録表ではない)")
    return plain


def encode(plain):
    return struct.pack("<I", zlib.crc32(plain) & 0xffffffff) + bytes(dc.NasneBlowfish().chain_encrypt(plain))


def records(plain):
    out = []
    for i in range(0, len(plain) - REC + 1, REC):
        r = plain[i:i + REC]
        if not any(r):
            continue
        f = lambda a, n: r[a:a + n].split(b"\0")[0].decode(errors="replace")
        out.append({"off": i, "flag": struct.unpack_from("<I", r)[0], "name": f(4, 256), "fs": f(260, 16),
                    "vendor": f(276, 256), "model": f(532, 256), "serial": f(788, 256)})
    return out


def cmd_show(a):
    data, off, nv = split_input(open(a.input, "rb").read())
    with tempfile.TemporaryDirectory() as td:
        tree = extract(nv, td)
        for t in TABLES:
            p = os.path.join(tree, t)
            if not os.path.exists(p):
                print(f"{t}: (無い)")
                continue
            print(f"{t}:")
            for r in records(decode(p)):
                print(f"   [{r['off']//REC}] flag={r['flag']} name={r['name']!r} fs={r['fs']!r} vendor={r['vendor']!r} model={r['model']!r} serial={r['serial']!r}")


def set_field(rec, off, size, text):
    b = text.encode()
    if len(b) >= size:
        sys.exit(f"エラー: 値が長すぎる: {text!r}")
    rec[off:off + size] = b + b"\0" * (size - len(b))


class NvError(Exception):
    """NV の読み書きの失敗(ライブラリとして使うとき。CLI では終了メッセージになる)"""


def _is_internal(r):
    return r["name"] == "hdd0" and r["fs"] == "xfs" and r["flag"] == 1


def read_tables(nv):
    """NV(JFFS2 のバイト列)→ {表の名前: [レコード…]}(無い表は入れない)"""
    t, _ = nvjffs.tree(nv)
    out = {}
    for name in TABLES:
        raw = t.get(name)
        if raw is None:
            continue
        plain = bytes(dc.NasneBlowfish().chain_decrypt(raw[4:]))
        if zlib.crc32(plain) & 0xffffffff != struct.unpack("<I", raw[:4])[0]:
            raise NvError(f"NV の {name} の CRC が合わない(壊れている、または登録表ではない)")
        out[name] = records(plain)
    return out


def internal_state(nv, vendor, model, serial):
    """NV の内蔵 HDD(hdd0 / xfs)のレコードが、今の HDD と一致するか。
    戻り値 (状態, レコード一覧): "match"(全ての表で一致)/ "differs"(どれかが違う)/ "none"(内蔵のレコードが無い=NV が空など)"""
    recs = []
    for name, rs in read_tables(nv).items():
        recs += [(name, r) for r in rs if _is_internal(r)]
    if not recs:
        return "none", recs
    ok = all(r["serial"] == serial and r["model"] == model[:16] and r["vendor"] == vendor for _, r in recs)
    return ("match" if ok else "differs"), recs


def hdd_mng_gens(nv):
    """NV の hdd_mng → {d_id: (set_id, gen)}(16 進の文字列。内蔵は d_id 00000000)。無ければ空"""
    import re
    import nasne_db
    t, _ = nvjffs.tree(nv)
    raw = t.get("00000015/11111111.dat")
    if raw is None:
        return {}
    xml, crc_ok, _ = nasne_db.parse(raw)
    if not crc_ok:
        raise NvError("NV の hdd_mng の CRC が合わない")
    return {m.group(1).decode(): (m.group(2).decode(), m.group(3).decode()) for m in re.finditer(
        rb"<hdd><d_id>([0-9a-f]+)</d_id><set_id>([0-9a-f]+)</set_id><gen>([0-9a-f]+)</gen></hdd>", xml)}


def rewrite_nv(nv, vendor, model, serial):
    """NV の登録表の内蔵 HDD(hdd0 / xfs)のレコードだけを、与えた HDD のものに書き換えた NV を返す(外付けのレコードなど、ほかは変えない)。
    (新しい NV, 書き換えたファイル名のリスト)。mkfs.jffs2 と jffs2dump(apt の mtd-utils)が要る。
    作り直した NV を、(1) jffs2dump で全ノードの CRC、(2) 読み戻して期待ツリーと完全一致、の 2 つで確かめ、通らなければ例外にする"""
    model = model[:16]
    with tempfile.TemporaryDirectory() as td:
        tree = extract(nv, td)
        exp = os.path.join(td, "expected")
        shutil.copytree(tree, exp)
        changed = []
        for t in TABLES:
            p = os.path.join(exp, t)
            if not os.path.exists(p):
                continue
            plain = bytearray(decode(p))
            hit = 0
            for r in records(bytes(plain)):
                if _is_internal(r):
                    rec = bytearray(plain[r["off"]:r["off"] + REC])
                    set_field(rec, 276, 256, vendor)
                    set_field(rec, 532, 256, model)
                    set_field(rec, 788, 256, serial)
                    plain[r["off"]:r["off"] + REC] = rec
                    hit += 1
            if hit > 1:
                raise NvError(f"{t} に内蔵 HDD(hdd0/xfs)のレコードが {hit} 個(1 個のはず)。何も書かずに中止")
            if hit == 1:
                open(p, "wb").write(encode(bytes(plain)))
                changed.append(t)
        if not changed:
            raise NvError("NV の登録表のどちらにも、内蔵 HDD(hdd0/xfs)のレコードが無い。何も書かずに中止")
        # JFFS2 を作り直す(無圧縮。クリーンマーカーあり、64KiB 消去ブロック、リトルエンディアン、4KiB ページ)
        out_nv = os.path.join(td, "nv_new.bin")
        subprocess.run([tool("mkfs.jffs2"), "-q", "-d", exp, "-o", out_nv, "-e", "0x10000", "-l", "-s", "0x1000",
                        "-m", "none", "-U", f"--pad={NV_SIZE}"], check=True)
        new = open(out_nv, "rb").read()
        if len(new) != NV_SIZE:
            raise NvError(f"作り直した NV のサイズが {len(new)}(期待 {NV_SIZE})。何も書かずに中止")
        # 検証 1: jffs2dump で全ノードの CRC
        r = subprocess.run([tool("jffs2dump"), "-c", out_nv], capture_output=True, text=True)
        if r.returncode != 0 or "rror" in r.stdout + r.stderr:
            raise NvError(f"jffs2dump の検証に失敗:\n{r.stdout[-400:]}{r.stderr[-400:]}")
        # 検証 2: 読み戻して、期待ツリーと完全一致(元と違うのは changed だけ)
        os.makedirs(os.path.join(td, "back"))
        back = extract(new, os.path.join(td, "back"))
        diffs = []
        for root, _, files in os.walk(exp):
            for f in files:
                rel = os.path.relpath(os.path.join(root, f), exp)
                bp = os.path.join(back, rel)
                if not os.path.exists(bp) or not filecmp.cmp(os.path.join(exp, rel), bp, shallow=False):
                    diffs.append(rel)
        nb = sum(len(fs) for _, _, fs in os.walk(back))
        ne = sum(len(fs) for _, _, fs in os.walk(exp))
        if diffs or nb != ne:
            raise NvError(f"読み戻しが期待と一致しない: {diffs} (件数 {nb} / {ne})")
        orig_diff = [os.path.relpath(os.path.join(root, f), tree) for root, _, files in os.walk(tree) for f in files
                     if not filecmp.cmp(os.path.join(tree, os.path.relpath(os.path.join(root, f), tree)),
                                        os.path.join(back, os.path.relpath(os.path.join(root, f), tree)), shallow=False)]
        unexpected = sorted(set(orig_diff) - set(changed))
        if unexpected:
            raise NvError(f"元と違うファイルが想定外: {unexpected} (書き換えたのは {changed} だけのはず)")
        return new, sorted(orig_diff)      # 実際に内容が変わったファイル(同じ HDD への書き換えなら空)


def cmd_rewrite(a):
    data, off, nv = split_input(open(a.input, "rb").read())
    try:
        new, changed = rewrite_nv(nv, a.vendor, a.model, a.serial)
    except NvError as e:
        sys.exit(f"エラー: {e}")
    result = new if off is None else data[:off] + new + data[off + NV_SIZE:]
    open(a.out, "wb").write(result)
    print(f"書き換えたファイル: {changed}")
    print(f"検証 OK: jffs2dump の CRC、読み戻しの完全一致(違うのは {changed} だけ)。出力: {a.out} ({len(result)} B)")


def main():
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    sub = ap.add_subparsers(dest="cmd", required=True)
    s = sub.add_parser("show"); s.add_argument("input"); s.set_defaults(fn=cmd_show)
    r = sub.add_parser("rewrite"); r.add_argument("input"); r.add_argument("--out", required=True)
    r.add_argument("--serial", required=True); r.add_argument("--model", default="TOSHIBA MQ01ABF0")
    r.add_argument("--vendor", default="ATA"); r.set_defaults(fn=cmd_rewrite)
    a = ap.parse_args()
    a.fn(a)


if __name__ == "__main__":
    main()
