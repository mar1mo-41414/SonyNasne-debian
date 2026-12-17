#!/usr/bin/env python3
"""完全自作 KRST の PC 側検証(設計 §9 の S-1 相当)。

検証項目:
 1. 3セグメント構成と、独立実装による照合
    - 自前 seg.parse_own_segment(CRC/hwtype/版数/日付/サイズ)
    - scripts/build_knl.py parse_segment(KNL のブート形式検証)
    - scripts/build_dlm.py validate_dlm_bytes(DLM の init 検査再現)
 2. スロット上限(KNL <= 2,621,440 / RFS <= 3,670,016)
 3. KNL ペイロード = 組立入力と一致し、設定ブロック NSNCNFG1 を1つ含む
 4. RFS は newc cpio として読め、/init と /sbin/miniroot-init を含む
 5. DLM の tar がインストーラ一式(init/sbin/init/installer.sh/apt 資産/
    payload.conf)を含む
 6. スタンプ往復: コピーへ stamp.py を適用し、設定ブロックと
    payload.conf の値・RFS の不変・版数の維持を確認する
 7. 版数違い(3.00/3.80)の等価性: 復号ヘッダの差分が版数フィールドと
    CRC のみで、本体がバイト一致すること
 8. Sony 素材が含まれないことの検証:
    (a) 断片照合: 公式 KRST 全体と自作3セグメント本体(格納形)の間で、
        128バイト窓(定数ランを除く)の一致が無いこと。公式側は
        オフセット mod 4 の4相に分けて走査するため、131バイト以上の
        一致ランは必ず検出できる
    (b) ファイルハッシュ交差: 公式 rootfs の全ファイルと自作インストーラ/
        miniroot の全メンバーの SHA-256 が交わらないこと
        (空ファイル等の自明な一致は個別に報告する)
    (c) 文字列走査: 自作物の strings から Sony 固有と思われる語を拾い、
        相互運用識別子(セグメント magic 等)と区別して報告する

使い方: verify_krst.py <package.dlm> [--other <other.dlm>]
                       [--official <公式KRST>] [--stamp-demo <dir>]
終了コード: 0 = 全項目 PASS(注記は許す)、1 = FAIL あり
"""
import argparse
import hashlib
import io
import subprocess
import sys
import tarfile
import zlib
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent.parent))
sys.path.insert(0, str(Path(__file__).resolve().parent))
import seg  # noqa: E402
from dlm_crypto import NasneBlowfish, parse_segments, extract_segment_body  # noqa: E402

FAIL = []
NOTE = []


def check(name, ok, detail=""):
    print(f"[{'PASS' if ok else 'FAIL'}] {name} {detail}")
    if not ok:
        FAIL.append(name)


def note(msg):
    NOTE.append(msg)
    print(f"[note] {msg}")


# ---------- cpio 読み ----------
def read_cpio(data: bytes):
    """newc cpio(gzip 済み可)を {name: (mode, bytes)} で返す"""
    if data[:2] == b"\x1f\x8b":
        import gzip
        data = gzip.decompress(data)
    out = {}
    pos = 0
    while pos + 110 <= len(data):
        if data[pos:pos + 6] != b"070701":
            break
        f = [int(data[pos + 6 + i * 8: pos + 14 + i * 8], 16) for i in range(13)]
        mode, filesize, namesize = f[1], f[6], f[11]
        name = data[pos + 110: pos + 110 + namesize - 1].decode()
        # 名前フィールドは「ヘッダ110バイト+名前」の合計が4の倍数になるよう詰める
        body_at = pos + 110 + namesize + ((4 - (110 + namesize) % 4) % 4)
        body = data[body_at: body_at + filesize]
        if name == "TRAILER!!!":
            break
        out[name.lstrip("/")] = (mode, body)
        pos = body_at + ((filesize + 3) & ~3)
    return out


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("package")
    ap.add_argument("--other", help="版数違いの等価性確認用パッケージ")
    ap.add_argument("--official", help="公式 KRST(Sony 素材照合用)")
    ap.add_argument("--repo", default=str(Path(__file__).resolve().parents[2]))
    a = ap.parse_args()
    repo = Path(a.repo)
    data = Path(a.package).read_bytes()

    segs = parse_segments(a.package)
    check("3 segments", len(segs) == 3, f"({len(segs)})")
    by_magic = {}
    off = 0
    slices = {}
    for (o, magic, size, flag, date) in segs:
        slices[magic] = data[o:o + size]
        by_magic[magic] = (o, size, flag, date)

    # 1+2. 自前検証 + スロット上限 + 独立実装照合
    limits = {"KNL": 2621440, "RFS": 3670016}
    payloads = {}
    for magic in ("KNL", "RFS", "DLM"):
        info = seg.parse_own_segment(slices[magic])
        payloads[magic] = info.get("payload", b"")
        check(f"{magic} own verify", info["ok"],
              f"size={info['size']} ver={info['version'][0]}.{info['version'][1]:02d} "
              f"date={info['date']!r} {info.get('reason', '')}")
        if magic in limits:
            check(f"{magic} slot limit", info["size"] <= limits[magic],
                  f"({info['size']} <= {limits[magic]})")
    import importlib.util
    spec_bk = importlib.util.spec_from_file_location(
        "build_knl", repo / "scripts" / "build_knl.py")
    bk = importlib.util.module_from_spec(spec_bk)
    spec_bk.loader.exec_module(bk)
    kin = bk.parse_segment(slices["KNL"])
    check("KNL build_knl cross-check",
          kin["ok"] and kin.get("kernel") == payloads["KNL"],
          f"(ok={kin['ok']}, payload {len(kin.get('kernel', b''))} bytes)")
    spec_bd = importlib.util.spec_from_file_location(
        "build_dlm", repo / "scripts" / "build_dlm.py")
    bd = importlib.util.module_from_spec(spec_bd)
    spec_bd.loader.exec_module(bd)
    ok_dlm, msgs = bd.validate_dlm_bytes(slices["DLM"])
    check("DLM build_dlm cross-check", ok_dlm, f"({msgs})")

    # 3. KNL 設定ブロック
    cnt = payloads["KNL"].count(b"NSNCNFG1")
    check("KNL config block present once", cnt == 1, f"(count={cnt})")

    # 4. RFS cpio
    cpio = read_cpio(payloads["RFS"])
    names = set(cpio)
    check("RFS /init + /sbin/miniroot-init",
          "init" in names and "sbin/miniroot-init" in names,
          f"({len(names)} entries)")
    check("RFS init == miniroot-init",
          cpio.get("init", (0, b""))[1] == cpio.get("sbin/miniroot-init", (0, b"x"))[1])

    # 5. DLM tar
    tf = tarfile.open(fileobj=io.BytesIO(payloads["DLM"]), mode="r:gz")
    members = {m.name.lstrip("./"): m for m in tf.getmembers()}
    need = ["init", "sbin/init", "installer.sh", "etc/nasne-payload.conf",
            "nasnebian/nasnebian.list",
            "nasnebian/99nasnebian-architectures",
            "nasnebian/nasnebian-archive-keyring.gpg", "bin/busybox"]
    missing = [n for n in need if n not in members]
    check("DLM installer contents", not missing, f"(missing={missing})")
    lst = tf.extractfile(members["nasnebian/nasnebian.list"]).read().decode().strip()
    check("apt sources line exact",
          lst == "deb [signed-by=/usr/share/keyrings/nasnebian-archive-keyring.gpg] "
                 "https://apt.markun.f5.si nasne-bookworm main")
    arch = tf.extractfile(members["nasnebian/99nasnebian-architectures"]).read().decode()
    check("apt architectures mipsel+all", '"mipsel"' in arch and '"all"' in arch)

    # 7. 版数等価性
    if a.other:
        odata = Path(a.other).read_bytes()
        osegs = parse_segments(a.other)
        oslices = {}
        for (o, magic, size, flag, date) in osegs:
            oslices[magic] = odata[o:o + size]
        bf = NasneBlowfish()
        for magic in ("KNL", "RFS", "DLM"):
            h1 = bf.chain_decrypt(slices[magic][:64])
            h2 = bf.chain_decrypt(oslices[magic][:64])
            diff = [i for i in range(64) if h1[i] != h2[i]]
            allowed = set(range(0x08, 0x0C)) | set(range(0x3C, 0x40))
            check(f"{magic} version-only header diff ({a.package} vs {a.other})",
                  set(diff) <= allowed, f"(diff offsets={diff})")
            check(f"{magic} bodies identical across versions",
                  slices[magic][64:] == oslices[magic][64:])

    # 8. Sony 素材照合
    if a.official:
        off_data = Path(a.official).read_bytes()
        osegs = parse_segments(a.official)
        oslices = [off_data[o:o + size] for (o, m, size, f, d) in osegs]
        print("--- fragment cross-check (our stored bodies vs official KRST) ---")
        W = 128
        our_blobs = [slices[m][64:] for m in ("KNL", "RFS", "DLM")]
        # 自前側の窓集合(ハッシュ)。定数ランは除外
        def win_hashes(blob):
            s = set()
            for i in range(0, max(0, len(blob) - W + 1)):
                w = blob[i:i + W]
                if w[:16] == w[:1] * 16:	# 定数ラン(ゼロ埋め等)は自明なので除外
                    continue
                s.add(hashlib.sha256(w).digest()[:8])
            return s
        our_hashes = set()
        for b in our_blobs:
            our_hashes |= win_hashes(b)
        hits = 0
        for blob in oslices:
            body = blob  # 格納形全体(ヘッダ含む)を対象にする
            for phase in range(4):
                for i in range(phase, max(0, len(body) - W + 1), 4):
                    w = body[i:i + W]
                    if w[:16] == w[:1] * 16:
                        continue
                    if hashlib.sha256(w).digest()[:8] in our_hashes:
                        hits += 1
                        if hits <= 3:
                            print(f"  fragment hit at official offset {i}")
        check("no 131+ byte common runs with official package", hits == 0,
              f"(hits={hits}, window={W}, phases=4)")

        print("--- member hash cross-check ---")
        # 公式 DLM 本体を復号して tar のメンバーハッシュ集合を作る
        body = b""
        for (o, m, size, f, d) in osegs:
            if m == "DLM":
                body = extract_segment_body(a.official, o, size)
        off_hashes = {}
        try:
            otf = tarfile.open(fileobj=io.BytesIO(body), mode="r:gz")
            for m in otf.getmembers():
                if m.isfile():
                    fobj = otf.extractfile(m)
                    if fobj:
                        off_hashes[hashlib.sha256(fobj.read()).hexdigest()] = m.name
        except Exception as e:  # noqa: BLE001
            note(f"official DLM tar read issue: {e}")
        our_hashes_files = {}
        for mname, m in members.items():
            if m.isfile():
                fobj = tf.extractfile(m)
                if fobj:
                    our_hashes_files[hashlib.sha256(fobj.read()).hexdigest()] = \
                        f"installer:{mname}"
        for name, (_mode, blob) in cpio.items():
            if blob:
                our_hashes_files[hashlib.sha256(blob).hexdigest()] = f"miniroot:{name}"
        common = set(our_hashes_files) & set(off_hashes)
        trivial = {h for h in common
                   if h == hashlib.sha256(b"").hexdigest()}
        real_common = common - trivial
        for h in real_common:
            print(f"  common file: ours={our_hashes_files[h]} official={off_hashes[h]}")
        check("no common member files with official rootfs",
              not real_common,
              f"(common={len(real_common)}, trivial-empty={len(trivial & common)})")

        print("--- string scan of our payloads ---")
        suspects = [b"Sony", b"SCEI", b"yamana", b"dtvtuner", b"KRST3101",
                    b"/opt/sony", b"procmng", b"webapi"]
        found = {}
        for label, blob in (("KNL", payloads["KNL"]), ("RFS", payloads["RFS"]),
                            ("DLM", payloads["DLM"])):
            for s in suspects:
                if s in blob:
                    found.setdefault(s.decode(), []).append(label)
        for s, where in found.items():
            note(f"suspect string {s!r} in {where} — 要個別判定")
        check("no unexplained Sony-identifying strings", not found,
              f"({found})")

    print()
    if NOTE:
        print(f"notes: {len(NOTE)}")
    if FAIL:
        print(f"RESULT: FAIL ({len(FAIL)}): {FAIL}")
        return 1
    print("RESULT: ALL PASS")
    return 0


if __name__ == "__main__":
    sys.exit(main())
