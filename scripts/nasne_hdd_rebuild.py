#!/usr/bin/env python3
"""nasne の HDD(sys1)を公式ファーム(KRST3101_xxxx_SECURE.dlm)からファイル操作だけで作る補助ツール。
SPIの吸い出し等は不要。手順は docs/04_hdd_recovery_guide.md。Python 3.8+ のみ必要(外部ライブラリ不要)。

  phase1 <公式.dlm> <sys1ディレクトリ>        ステップ1用。00550066.dlmを「ヘッダ+8=0」版にして置き、00110022.dlmを消す。
                                                nasneを1回起動すると、本体のinitがこの本体の個体IDで00110022.dlmを自動生成する
  read-id <sys1ディレクトリ または 00110022.dlm> 自動生成された00110022.dlmから個体ID(16桁の16進)を表示する
  onepass <公式.dlm> <sys1ディレクトリ> [--mngfix <バイナリ>]
                                                1回の起動で済む版(推奨)。sys1に「自己修復する00550066.dlm」だけを置く。nasneを1回起動すると、
                                                本体のinitが00110022.dlmを(不完全版で)自動生成し、起動フックがprocmngより前に完全版へ直す。
                                                p3が未初期化(mkdisk --p3 raw)なら、XFS作成・p3の初期構造・HDD登録情報(.hai)まで本体上で作る。
                                                PC側で個体IDを読み取る手順(phase1→read-id→final)も、p3のp3initも要らない。要 mipsel-linux-gnu-gcc
  final <公式.dlm> <sys1ディレクトリ> --chipid <16桁hex>
                                                ステップ2用。完全なsys1(00550066.dlm / 00110022.dlm / 11002200 / 33004400)を作る
  verify <sys1ディレクトリ>                     sys1の内容をinitと同じ規則で検査する(CRC・日付の整合など)

p3(録画領域)の初期構造について(docs/04): v2.60 は、空のXFSのp3を自分で初期化できず停止する(PWR/REC赤点灯)。
v1.00 は初期化できる。そこで「v1.00で1回起動してp3を初期化させる」方式を推奨する(下の mkdisk / v100):
  mkdisk <デバイス> --serial <シリアル> [--p3 xfs|none]
                                                HDDを丸ごと作り直す(区画3つ + ext3×2 + 記事と同じオプションのXFS)。**全消去**。
                                                誤爆防止のため、lsblkで確認したシリアル番号を --serial で渡す(シリアルが無いデバイスは none)
  p3init <p3のマウント先> --chipid <16桁hex> --device /dev/sdX
                                                v1.00 を使わずに p3(空のXFS)へ公式の初期構造を作る。HDD登録情報(.hai、nasne_hai.py)と
                                                録画DBの雛形(00000015/10000000.dat・10000001.dat)と空ディレクトリ群。v2.60 がこれで起動する(docs/15)
  hai <p3のマウント先> --chipid <16桁hex> --device /dev/sdX
                                                .hai の2ファイルだけを作る(p3init の一部)
  swap <公式.dlm> --old-p3 <旧HDDのp3(マウント済み)> --sys1 <新HDDのsys1> --p3 <新HDDのp3>
                                                HDD換装で録画を持ち越す(docs/30)。新HDD(mkdisk --p3 xfs 直後)に、onepass の自己修復版 dlm・p3の初期構造・
                                                旧HDDの録画(p3 の 00000015 と 00000021)を作り、sys1 に nvswap.request を置く。nasneの初回起動で、起動フックが
                                                本体のNV(登録HDDの表)を新HDDに書き換える(SPIを外す必要はない)。録画は旧HDDのまま残る(旧HDDは読み取りだけ)
  newhdd <公式.dlm> --sys1 <新HDDのsys1> --p3 <新HDDのp3> (--chipid-from <.hai か 00110022.dlm かそれらのあるディレクトリ> | --chipid <16桁hex>) [--gen N]
                                                旧HDD無しの換装(docs/30 §9)。内蔵HDDが故障して録画を読めないとき、新HDD(mkdisk --p3 xfs 直後)に、onepass の自己修復版 dlm と
                                                p3の初期構造(空の公式用HDD)を作り、sys1 に nvswap.request を置く。nasneの初回起動で、起動フックが本体のNVの内蔵HDDの
                                                レコードだけを新HDDに書き換える(外付けのレコード・世代はそのまま=外付けの録画は持ち越せる)。個体ID は外付けの .hai などから読む。
                                                SPIをDebian化している本体では使えない(先に公式へ戻す。そのときの NV の書き換えは stage_return_ofw.py が自動でやる)
  mkext <デバイス> --serial <USBシリアル>      USB の外付けHDDを、nasne の外付けと同じ作り(ディスク全体が FAT32。mkfs.fat -F 32)に作り直す。**全消去**。
                                                誤爆防止のため、USB 記述子のシリアル(`lsblk -dno SERIAL` ではなく、--serial に出る値)を渡す
  swap-ext <公式.dlm> --old-ext <旧外付けのマウント先> --new-ext <新外付けのマウント先(mkext 直後)> --sys1 <内蔵HDDのsys1>
                                                外付けHDDを新しいものへ換えて、公式の録画を持ち越す(docs/30 §8)。旧外付けの録画(00000015・00000021・share)を新外付けへ写し(旧外付けは、マウント先のほか、PC に退避したコピーでもよい)、
                                                新外付け用の .hai を作り、内蔵HDDの sys1 に自己修復版 dlm と nvswap.request(外付けの識別つき)を置く。
                                                nasneの初回起動で、起動フックが本体のNVの外付けのレコードを新外付けに書き換える。旧外付けは読み取りだけ
  v100 <v1.00の00550066.dlm> <sys1ディレクトリ>  記事の方式でsys1を作る(00550066.dlm、55006600/00550066.dlm、148バイトのゼロの00110022.dlm)。
                                                nasneで2回起動(1回目はREC/LAN高速点滅で電源を抜く)すると、v1.00が起動してp3も初期化される。
                                                そのあと final(v2.60)に置き換えれば、v1.00のまま使わず v2.60 に戻せる
"""
import argparse
import os
import shutil
import sys
import zlib

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import dlm_mng  # noqa: E402
import ofw_tool  # noqa: E402
from dlm_crypto import NasneBlowfish  # noqa: E402


def load_package(path):
    segs = {name: (seg, h) for name, seg, h in ofw_tool.split(open(path, "rb").read())}
    for need in ("KNL", "RFS", "DLM"):
        if need not in segs:
            sys.exit(f"エラー: {path} に {need} セグメントが無い。公式の KRST3101_xxxx_SECURE.dlm か確認してください")
    return segs


def seg_date(h) -> str:
    return bytes(h[0x14:0x34]).split(b"\0", 1)[0].decode("latin1")


ALLOW_UNMOUNTED = False


def need_mounted(path, what):
    num = {"sys1": 1, "p3": 3}.get(what, 1)
    """書き込み先がマウントされていないと、HDDではなくPC(ライブUSB)のメモリ上に書いてしまい、HDDは空のままになる(起動失敗の典型原因)。"""
    if ALLOW_UNMOUNTED or os.path.ismount(os.path.abspath(path)):
        return
    sys.exit(f"エラー: {path} は区画にマウントされていません({what})。このまま実行するとHDDではなくPC側に書き込まれ、HDDは空のままになります。\n"
             f"  先に `lsblk` で区画名を確認し、`sudo mkdir -p {path} && sudo mount /dev/sdX{num} {path}`(sdX は HDD の名前)でマウントしてください。\n"
             f"  (意図してマウントしていない場所を使うときだけ --allow-unmounted)")


def cmd_phase1(a):
    need_mounted(a.sys1, "sys1")
    segs = load_package(a.package)
    dlm, _ = segs["DLM"]
    patched = ofw_tool.patch(dlm, 0)
    os.makedirs(a.sys1, exist_ok=True)
    open(os.path.join(a.sys1, "00550066.dlm"), "wb").write(patched)
    mng = os.path.join(a.sys1, "00110022.dlm")
    if os.path.exists(mng):
        os.remove(mng)
    print(f"{a.sys1}/00550066.dlm : ヘッダ+8=0版を書き込みました({len(patched)} バイト)")
    print(f"{a.sys1}/00110022.dlm : 無し(nasneが初回起動で自動生成します)")
    print("次: HDDをnasneに挿して電源を入れ、数分待って電源を切り、HDDをPCに戻して read-id を実行")


def _find_src(name):
    here = os.path.dirname(os.path.abspath(__file__))
    for d in ("tools", "userspace_tools"):
        p = os.path.join(here, d, name)
        if os.path.exists(p):
            return p
    sys.exit(f"エラー: ソース {name} が scripts/tools にも scripts/userspace_tools にも無い")


def _build_mngfix(out):
    """起動フックが使う mngfix(MIPS 静的バイナリ、約 10KB)を、ソースからビルドする(バイナリは配布しない方針)。"""
    import shutil
    import subprocess
    cc = shutil.which("mipsel-linux-gnu-gcc")
    if not cc:
        sys.exit("エラー: mipsel-linux-gnu-gcc が無い。`sudo apt install gcc-mipsel-linux-gnu` を実行するか、ビルド済みを --mngfix で渡してください")
    flags = ["-nostdlib", "-static", "-fno-pic", "-mno-abicalls", "-mips32r2", "-O2", "-ffreestanding",
             "-fno-tree-loop-distribute-patterns", "-fno-stack-protector", "-e", "__start"]
    r = subprocess.run([cc] + flags + ["-o", out, _find_src("mngfix.c")], capture_output=True, text=True)
    if r.returncode != 0:
        sys.exit(f"エラー: mngfix のビルドに失敗\n{r.stderr}")


def cmd_onepass(a):
    import tempfile
    import mngfix_dlm
    need_mounted(a.sys1, "sys1")
    with tempfile.TemporaryDirectory() as td:
        mf = a.mngfix
        if not mf:
            mf = os.path.join(td, "mngfix")
            _build_mngfix(mf)
        out = mngfix_dlm.build(a.package, open(mf, "rb").read())
    os.makedirs(a.sys1, exist_ok=True)
    tmp = os.path.join(a.sys1, "00550066.dlm.new")
    open(tmp, "wb").write(out)
    os.replace(tmp, os.path.join(a.sys1, "00550066.dlm"))
    mng = os.path.join(a.sys1, "00110022.dlm")
    if os.path.exists(mng):
        os.remove(mng)
    print(f"{a.sys1}/00550066.dlm : 自己修復版を書き込みました({len(out)} バイト、ヘッダ+8=0)")
    print(f"{a.sys1}/00110022.dlm : 無し(nasneが初回起動で自動生成し、起動フックが完全版に直します)")
    print("次: HDDをアンマウントしてnasneに挿し、電源を入れる(PWR点灯とアプリの表示まで数分)。結果は sys1 の mngfix.log に残ります")


def _disk_of(path):
    """マウント先 → それが載っている HDD 全体のデバイス(/dev/sdX)"""
    import subprocess
    src = subprocess.run(["findmnt", "-n", "-o", "SOURCE", "--target", path], capture_output=True, text=True).stdout.strip()
    if not src.startswith("/dev/"):
        sys.exit(f"エラー: {path} のデバイスを特定できない(findmnt: {src!r})")
    pk = subprocess.run(["lsblk", "-no", "PKNAME", src], capture_output=True, text=True).stdout.strip().split("\n")[0].strip()
    return "/dev/" + pk if pk else src


SWAP_NAMES = ("00000015", "00000021")   # 録画の本体と、録画に紐づく状態(docs/30)


def _tree_info(root, names):
    """{相対パス: (種別, サイズ, モード, uid, gid, mtime整数)} と合計バイト数"""
    info, total = {}, 0
    for n in names:
        for dp, dns, fns in os.walk(os.path.join(root, n)):
            for e in dns + fns:
                full = os.path.join(dp, e)
                st = os.lstat(full)
                kind = "d" if os.path.isdir(full) and not os.path.islink(full) else ("l" if os.path.islink(full) else "f")
                info[os.path.relpath(full, root)] = (kind, st.st_size if kind == "f" else 0, st.st_mode & 0o7777, st.st_uid, st.st_gid, int(st.st_mtime))
                if kind == "f":
                    total += st.st_size
        st = os.lstat(os.path.join(root, n))
        info[n] = ("d", 0, st.st_mode & 0o7777, st.st_uid, st.st_gid, int(st.st_mtime))
    return info, total


def _sha256_of(path):
    import hashlib
    h = hashlib.sha256()
    with open(path, "rb") as f:
        for b in iter(lambda: f.read(1 << 20), b""):
            h.update(b)
    return h.hexdigest()


def cmd_swap(a):
    import datetime
    import subprocess
    import nasne_hai
    old, sys1, p3 = (os.path.abspath(x) for x in (a.old_p3, a.sys1, a.p3))
    if os.geteuid() != 0:
        sys.exit("エラー: root で実行してください(録画ファイルの所有者・権限をそのまま写すため)。例: sudo python3 scripts/nasne_hdd_rebuild.py swap ...")
    need_mounted(sys1, "sys1"); need_mounted(p3, "p3"); need_mounted(old, "p3")
    # --- 旧HDD: 録画があり、この本体の HDD 登録情報(.hai)を持っていること ---
    for n in ("00000000.hai",) + SWAP_NAMES:
        if not os.path.exists(os.path.join(old, n)):
            sys.exit(f"エラー: 旧HDDの p3 ({old}) に {n} が無い。公式FWで録画していた HDD の p3(XFS)をマウントしてください")
    st, calc, _, f = nasne_hai.decode(open(os.path.join(old, "00000000.hai"), "rb").read())
    if st != calc:
        sys.exit("エラー: 旧HDDの 00000000.hai の検査和が合わない(壊れている)")
    chipid = f["chipid"].decode() if isinstance(f["chipid"], bytes) else f["chipid"]
    old_serial = f["serial"].decode() if isinstance(f["serial"], bytes) else f["serial"]
    # --- 新HDD: sys1 と p3 が同じ HDD で、旧HDDとは別で、p3 が空 ---
    dnew, dnew1, dold = _disk_of(p3), _disk_of(sys1), _disk_of(old)
    if dnew != dnew1:
        sys.exit(f"エラー: sys1 ({dnew1}) と p3 ({dnew}) が別の HDD に載っている")
    if dold == dnew:
        sys.exit("エラー: 旧HDDと新HDDが同じ(--old-p3 と --p3 を取り違えていないか確認)")
    vendor, model, serial = nasne_hai.device_identity(dnew)
    if serial == old_serial:
        sys.exit(f"エラー: 新HDDのシリアル({serial})が旧HDDの .hai のシリアルと同じ。同じ HDD では換装にならない")
    if [n for n in os.listdir(p3) if n != "lost+found"]:
        sys.exit(f"エラー: 新HDDの p3 ({p3}) が空ではない。mkdisk --p3 xfs 直後の空のXFSだけに使えます(録画を守るため)")
    oinfo, total = _tree_info(old, SWAP_NAMES)
    free = shutil.disk_usage(p3).free
    print(f"旧HDD: シリアル {old_serial}、個体ID {chipid}、録画 {sum(1 for v in oinfo.values() if v[0]=='f')} ファイル / {total/1e9:.2f} GB")
    print(f"新HDD: {dnew}  {vendor} / {model} / シリアル {serial}、空き {free/1e9:.1f} GB")
    if total + (64 << 20) > free:
        sys.exit("エラー: 新HDDの空きが足りない(旧HDDの録画の合計より小さい HDD には持ち越せません)")
    # --- 1. sys1: 自己修復版(起動フック入り)の 00550066.dlm ---
    cmd_onepass(argparse.Namespace(package=a.package, sys1=sys1, mngfix=a.mngfix))
    # --- 2. p3: 初期構造と、新HDD用の .hai(個体IDは旧HDDのものと同じ=同じ本体の HDD) ---
    cmd_p3init(argparse.Namespace(p3=p3, chipid=chipid, device=dnew))
    # --- 3. 録画の本体(00000015)と録画に紐づく状態(00000021)を、旧HDDからそのまま写す ---
    for n in SWAP_NAMES:
        shutil.rmtree(os.path.join(p3, n))
    print(f"録画を写しています({total/1e9:.2f} GB。HDD の速度しだいで数分〜数十分かかります)...")
    t0 = datetime.datetime.now()
    src = subprocess.Popen(["tar", "-C", old, "--numeric-owner", "--xattrs", "-cf", "-"] + list(SWAP_NAMES), stdout=subprocess.PIPE)
    dst = subprocess.Popen(["tar", "-C", p3, "--numeric-owner", "--xattrs", "-xpf", "-"], stdin=src.stdout)
    src.stdout.close()
    if dst.wait() != 0 or src.wait() != 0:
        sys.exit("エラー: 録画のコピーに失敗した(tar)。新HDDの p3 は途中の状態。mkdisk --p3-only で作り直してください")
    subprocess.run(["sync", "-f", p3], check=False)
    print(f"  コピー完了({(datetime.datetime.now() - t0).total_seconds():.0f} 秒)。照合します...")
    ninfo, _ = _tree_info(p3, SWAP_NAMES)
    bad = [k for k in oinfo if ninfo.get(k) != oinfo[k]] + [k for k in ninfo if k not in oinfo]
    if bad:
        sys.exit(f"エラー: コピーの照合で {len(bad)} 件が一致しない(例: {bad[0]})。新HDDの p3 は mkdisk --p3-only で作り直してください")
    print(f"  ファイル構成・サイズ・権限・所有者・更新時刻が一致({len(oinfo)} 項目)")
    if a.checksum:
        print("  全ファイルの sha256 を照合します(時間がかかります)...")
        for k, v in oinfo.items():
            if v[0] == "f" and _sha256_of(os.path.join(old, k)) != _sha256_of(os.path.join(p3, k)):
                sys.exit(f"エラー: {k} の内容が一致しない")
        print("  sha256 一致")
    # --- 4. 起動フックへの依頼(新HDDのシリアルと一致するときだけ実行される) ---
    req = os.path.join(sys1, "nvswap.request")
    with open(req, "w") as fp:
        fp.write(f"serial={serial}\nmodel={model}\nold-serial={old_serial}\ncreated={datetime.datetime.now().isoformat(timespec='seconds')}\n")
    subprocess.run(["sync", "-f", sys1], check=False)
    print(f"{req}: 換装リクエストを置きました(シリアル {serial})")
    print("次: 旧HDD・新HDDとも安全にアンマウントして、新HDDを nasne に入れて電源を入れる。")
    print("    初回の起動で、nasne自身が本体のNV(登録HDDの表)を新HDDに書き換えます(SPIを外す必要はありません)。結果は新HDDの sys1 の mngfix.log に残ります。")


def _chipid_from(path):
    """本体の個体 ID(16 桁の 16 進)を、手元の材料から読む: .hai(外付け・旧 HDD の p3 の 00000000.hai)、00110022.dlm(sys1)、
    またはそれらを含むディレクトリ。検査和・CRC が合わないものは使わない"""
    import dlm_mng
    import nasne_hai
    p = os.path.abspath(path)
    cands = [os.path.join(p, n) for n in ("00000000.hai", "00000001.hai", "00110022.dlm")] if os.path.isdir(p) else [p]
    for c in cands:
        if not os.path.isfile(c):
            continue
        data = open(c, "rb").read()
        if c.endswith(".hai"):
            st, calc, _, f = nasne_hai.decode(data)
            if st != calc:
                sys.exit(f"エラー: {c} の検査和が合わない(壊れている)")
            return (f["chipid"].decode() if isinstance(f["chipid"], bytes) else f["chipid"]).lower()
        if c.endswith(".dlm"):
            r = dlm_mng.parse(data)
            if not r["crc_ok"]:
                sys.exit(f"エラー: {c} の CRC が合わない")
            return r["chipid"].hex()
    sys.exit(f"エラー: {path} から個体 ID を読めない(.hai、00110022.dlm、またはそれらのあるディレクトリを指定してください)")


def cmd_newhdd(a):
    import datetime
    import re
    import subprocess
    import nasne_hai
    sys1, p3 = os.path.abspath(a.sys1), os.path.abspath(a.p3)
    need_mounted(sys1, "sys1"); need_mounted(p3, "p3")
    if (a.chipid is None) == (a.chipid_from is None):
        sys.exit("エラー: 個体ID は --chipid か --chipid-from のどちらか 1 つを指定してください")
    chipid = (a.chipid or _chipid_from(a.chipid_from)).lower()
    if not re.fullmatch(r"[0-9a-f]{16}", chipid):
        sys.exit(f"エラー: 個体ID {chipid!r} が 16 桁の 16 進ではない")
    dnew, dnew1 = _disk_of(p3), _disk_of(sys1)
    if dnew != dnew1:
        sys.exit(f"エラー: sys1 ({dnew1}) と p3 ({dnew}) が別の HDD に載っている")
    vendor, model, serial = nasne_hai.device_identity(dnew)
    if [n for n in os.listdir(p3) if n != "lost+found"]:
        sys.exit(f"エラー: 新HDDの p3 ({p3}) が空ではない。mkdisk --p3 xfs 直後の空のXFSだけに使えます(録画を守るため)")
    print(f"新HDD: {dnew}  {vendor} / {model} / シリアル {serial}、個体ID {chipid}(この本体のもの)")
    # 1. sys1: 自己修復版(起動フック入り)の 00550066.dlm   2. p3: 初期構造と、新HDD用の .hai
    cmd_onepass(argparse.Namespace(package=a.package, sys1=sys1, mngfix=a.mngfix))
    cmd_p3init(argparse.Namespace(p3=p3, chipid=chipid, device=dnew, gen=a.gen))
    # 3. 起動フックへの依頼(新HDDのシリアルと一致するときだけ実行される。外付けは触らない)
    req = os.path.join(sys1, "nvswap.request")
    with open(req, "w") as fp:
        fp.write(f"serial={serial}\nmodel={model}\nold-serial=(旧HDD無し)\ncreated={datetime.datetime.now().isoformat(timespec='seconds')}\n")
    subprocess.run(["sync", "-f", sys1], check=False)
    print(f"{req}: 換装リクエストを置きました(シリアル {serial})")
    print("次: 新HDDを安全にアンマウントして、nasne に入れる(外付けの録画 HDD は今のまま挿しておく)。電源を入れる。")
    print("    初回の起動で、nasne自身が本体のNVの内蔵HDDのレコードだけを新HDDに書き換えます(外付けのレコードと世代はそのまま)。結果は新HDDの sys1 の mngfix.log に残ります。")
    print("    エリア設定・チャンネルスキャンはやり直しです(内蔵の録画と設定は無い)。外付けの録画は、起動して約 1 分でタイトルに出ます。")


def _usb_disk_for(path):
    """マウント先 → それが載っている USB ディスク全体のデバイスと、その USB 記述子の識別"""
    import nasne_hai
    d = _disk_of(path)
    return d, nasne_hai.usb_identity(d)


def _ext_tree_info(root, names):
    """FAT 向け: {相対パス: (種別, サイズ)} と合計(FAT には権限・所有者が無く、更新時刻も 2 秒刻みなので、種別とサイズだけを比べる)"""
    info, total = {}, 0
    for n in names:
        base = os.path.join(root, n)
        if not os.path.isdir(base):
            continue
        info[n] = ("d", 0)
        for dp, dns, fns in os.walk(base):
            for e in dns:
                info[os.path.relpath(os.path.join(dp, e), root)] = ("d", 0)
            for e in fns:
                full = os.path.join(dp, e)
                sz = os.path.getsize(full)
                info[os.path.relpath(full, root)] = ("f", sz)
                total += sz
    return info, total


EXT_NAMES = ("00000015", "00000021", "share")   # 外付けの p3 相当(録画の本体と状態。share は nasne が作る共有用の空ディレクトリ)


def cmd_mkext(a):
    import subprocess
    import nasne_hai
    dev = a.device
    if not os.path.exists(dev):
        sys.exit(f"エラー: {dev} が無い")
    info = subprocess.run(["lsblk", "-dno", "TYPE,SIZE,MODEL", dev], capture_output=True, text=True).stdout.split()
    if not info or info[0] != "disk":
        sys.exit(f"エラー: {dev} はディスク全体ではない(区画ではなく /dev/sdX を指定)")
    vendor, model, serial = nasne_hai.usb_identity(dev)
    if serial != a.serial:
        sys.exit(f"エラー: シリアルが違う。{dev} は USB『{vendor} / {model}』、シリアル『{serial}』。`--serial {serial}` で確認済みと示してください")
    mounted = [l for l in _run(["lsblk", "-no", "MOUNTPOINT", dev]).split() if l]
    if mounted:
        sys.exit(f"エラー: マウント中の区画がある: {mounted}(デスクトップが自動マウントしていないか確認し、アンマウントしてください)")
    root_src = _run(["findmnt", "-no", "SOURCE", "/"]).strip()
    if root_src.startswith(dev):
        sys.exit("エラー: システムのディスクです")
    size = int(_run(["lsblk", "-bdno", "SIZE", dev]).strip())
    sectors = size // 512
    print(f"{dev}: USB『{vendor} / {model}』シリアル {serial} ({size / 1e9:.0f}GB) を全消去して、nasne の外付け用(ディスク全体が FAT32)に作り直します")
    _run(["wipefs", "-a", dev])
    with open(dev, "r+b") as f:
        f.write(b"\0" * (4 << 20))                                   # 先頭 4MB(区画表・旧署名)
        f.seek(size - (4 << 20))
        f.write(b"\0" * (4 << 20))                                   # 末尾 4MB(GPT のバックアップ)
    _run(["partprobe", dev])
    r = subprocess.run(["mkfs.fat", "-F", "32", dev], capture_output=True, text=True)
    if r.returncode != 0:
        sys.exit(f"エラー: mkfs.fat に失敗: {r.stderr.strip()}")
    _run(["partprobe", dev])
    print(f"完了: {sectors} セクタ全体を FAT32 にしました(mkfs.fat -F 32。ディスク全体・疑似 MBR 付き。公式の外付けはこの作り)。")
    print("次: マウントして swap-ext(デスクトップの自動マウントは、先にアンマウントすること)")


def cmd_swap_ext(a):
    import datetime
    import subprocess
    import nasne_hai
    old, new, sys1 = (os.path.abspath(x) for x in (a.old_ext, a.new_ext, a.sys1))
    if os.geteuid() != 0:
        sys.exit("エラー: root で実行してください。例: sudo python3 scripts/nasne_hdd_rebuild.py swap-ext ...")
    need_mounted(sys1, "sys1"); need_mounted(new, "p3")
    staged = not os.path.ismount(old)        # 旧外付けは、マウント先でも、PC に退避したコピー(USB ポートが足りず 3 台同時に挿せないとき)でもよい
    if staged and not os.path.isdir(old):
        sys.exit(f"エラー: 旧外付け {old} がディレクトリではない")
    # --- 旧外付け: 録画と、この本体の登録情報(.hai)があること ---
    for n in ("00000000.hai", "00000015", "00000021"):
        if not os.path.exists(os.path.join(old, n)):
            sys.exit(f"エラー: 旧外付け ({old}) に {n} が無い。公式FWで録画していた外付けHDDのマウント先を指定してください")
    st, calc, _, f = nasne_hai.decode(open(os.path.join(old, "00000000.hai"), "rb").read())
    if st != calc:
        sys.exit("エラー: 旧外付けの 00000000.hai の検査和が合わない(壊れている)")
    chipid = f["chipid"].decode() if isinstance(f["chipid"], bytes) else f["chipid"]
    old_serial = f["serial"].decode() if isinstance(f["serial"], bytes) else f["serial"]
    # --- 内蔵HDD: sys1 の持ち主(この本体の内蔵HDD)と、個体 ID が旧外付けと同じこと ---
    dsys, dnew = _disk_of(sys1), _disk_of(new)
    dold = None if staged else _disk_of(old)
    if len({d for d in (dsys, dnew, dold) if d}) != (2 if staged else 3):
        sys.exit(f"エラー: sys1 ({dsys})・新外付け ({dnew})" + ("" if staged else f"・旧外付け ({dold})") + " は、すべて別のディスクのはず(取り違えていないか確認)")
    mng = os.path.join(sys1, "00110022.dlm")
    if os.path.exists(mng):
        r = dlm_mng.parse(open(mng, "rb").read())
        if r["chipid"].hex() != chipid:
            sys.exit(f"エラー: 内蔵HDD の個体 ID ({r['chipid'].hex()}) が、旧外付けの個体 ID ({chipid}) と違う。別の本体の外付けです(未対応。録画を持ち込めません)")
        print(f"個体 ID 一致({chipid})。内蔵HDD と旧外付けは同じ本体のものです")
    else:
        print(f"注意: sys1 に 00110022.dlm が無く、個体 ID を照合できない(旧外付けの個体 ID は {chipid})。同じ本体の内蔵HDD であることを確認してください")
    ivendor, imodel, iserial = nasne_hai.device_identity(dsys)
    vendor, model, serial = nasne_hai.usb_identity(dnew)
    if serial == old_serial:
        sys.exit(f"エラー: 新外付けのシリアル({serial})が旧外付けの .hai のシリアルと同じ。同じ外付けでは換装にならない")
    leftover = [n for n in os.listdir(new) if not n.startswith(".") and n != "System Volume Information"]
    if leftover:
        sys.exit(f"エラー: 新外付け ({new}) が空ではない({leftover[:3]})。mkext 直後の空の FAT32 だけに使えます(録画を守るため)")
    oinfo, total = _ext_tree_info(old, EXT_NAMES)
    big = [k for k, v in oinfo.items() if v[0] == "f" and v[1] >= (4 << 30) - 1]
    if big:
        sys.exit(f"エラー: FAT32 の 1 ファイル 4GiB 未満の制限を超えるファイルがある({big[0]})")
    free = shutil.disk_usage(new).free
    nfiles = sum(1 for v in oinfo.values() if v[0] == "f")
    print(f"旧外付け{'(PC に退避したコピー)' if staged else ''}: シリアル {old_serial}、個体ID {chipid}、{nfiles} ファイル / {total / 1e9:.2f} GB")
    print(f"新外付け: {dnew}  USB『{vendor} / {model}』シリアル {serial}、空き {free / 1e9:.1f} GB")
    print(f"内蔵HDD: {dsys}  {imodel} / シリアル {iserial}(sys1 の持ち主)")
    if total + (64 << 20) > free:
        sys.exit("エラー: 新外付けの空きが足りない")
    # --- 1. 録画の本体(00000015)・状態(00000021)・share を、旧外付けからそのまま写す ---
    print(f"録画を写しています({total / 1e9:.2f} GB)...")
    t0 = datetime.datetime.now()
    r = subprocess.run(["rsync", "-rt", "--no-perms", "--no-owner", "--no-group"] + [os.path.join(old, n) for n in EXT_NAMES if os.path.exists(os.path.join(old, n))] + [new + "/"])
    if r.returncode != 0:
        sys.exit("エラー: 録画のコピーに失敗した(rsync)。新外付けは途中の状態。mkext で作り直してください")
    subprocess.run(["sync", "-f", new], check=False)
    print(f"  コピー完了({(datetime.datetime.now() - t0).total_seconds():.0f} 秒)。照合します...")
    ninfo, _ = _ext_tree_info(new, EXT_NAMES)
    bad = [k for k in oinfo if ninfo.get(k) != oinfo[k]] + [k for k in ninfo if k not in oinfo]
    if bad:
        sys.exit(f"エラー: コピーの照合で {len(bad)} 件が一致しない(例: {bad[0]})。mkext で作り直してください")
    print(f"  ファイル構成・サイズが一致({len(oinfo)} 項目)")
    if a.checksum:
        print("  全ファイルの sha256 を照合します(時間がかかります)...")
        for k, v in oinfo.items():
            if v[0] == "f" and _sha256_of(os.path.join(old, k)) != _sha256_of(os.path.join(new, k)):
                sys.exit(f"エラー: {k} の内容が一致しない")
        print("  sha256 一致")
    # --- 2. 新外付けの .hai(個体 ID は旧外付けと同じ=同じ本体の外付け。識別は USB 記述子) ---
    for n in nasne_hai.NAMES:
        open(os.path.join(new, n), "wb").write(nasne_hai.encode(chipid.lower(), vendor, model, serial))
    # --- 3. 内蔵HDD の sys1: 自己修復版(起動フック入り)の 00550066.dlm と、NV 書き換えの依頼 ---
    cmd_onepass(argparse.Namespace(package=a.package, sys1=sys1, mngfix=a.mngfix))
    req = os.path.join(sys1, "nvswap.request")
    with open(req, "w") as fp:
        fp.write(f"serial={iserial}\nmodel={imodel}\next-vendor={vendor}\next-model={model}\next-serial={serial}\nold-ext-serial={old_serial}\n"
                 f"created={datetime.datetime.now().isoformat(timespec='seconds')}\n")
    subprocess.run(["sync", "-f", sys1], check=False)
    print(f"{req}: 外付け換装リクエストを置きました(内蔵 {iserial}、新外付け {serial})")
    print("次: 3 つとも安全にアンマウントし、内蔵HDD を nasne に戻し、新外付けを背面の USB に挿して電源を入れる。")
    print("    初回の起動で、nasne自身が本体のNV(登録表)の外付けのレコードを新外付けに書き換えます(SPIを外す必要はありません)。結果は内蔵HDD の sys1 の mngfix.log に残ります。")


def cmd_read_id(a):
    p = a.path
    if os.path.isdir(p):
        need_mounted(p, "sys1")
        p = os.path.join(p, "00110022.dlm")
    if not os.path.exists(p):
        sys.exit("エラー: 00110022.dlm が無い。nasneが起動できていない(initが走っていない)可能性があります")
    data = open(p, "rb").read()
    try:
        r = dlm_mng.parse(data)
    except ValueError as e:
        sys.exit(f"エラー: {e}")
    if not r["crc_ok"]:
        sys.exit("エラー: CRCが合わない。ファイルが壊れています")
    cid = r["chipid"].hex()
    print(f"個体ID: {cid}")
    if cid == "0" * 16:
        print("注意: IDがすべてゼロです。この本体のINF2が空の可能性があります")
    print(f"(rootfs日付 {r['rootfs_date']!r})")


def cmd_final(a):
    need_mounted(a.sys1, "sys1")
    chipid = bytes.fromhex(a.chipid)
    if len(chipid) != 8:
        sys.exit("エラー: --chipid は16桁の16進数(8バイト)")
    segs = load_package(a.package)
    knl, hk = segs["KNL"]
    rfs, hr = segs["RFS"]
    dlm, hd = segs["DLM"]
    mng = dlm_mng.build(chipid, seg_date(hd), seg_date(hk), seg_date(hr))
    os.makedirs(a.sys1, exist_ok=True)
    open(os.path.join(a.sys1, "00550066.dlm"), "wb").write(dlm)
    open(os.path.join(a.sys1, "00110022.dlm"), "wb").write(mng)
    for bank in ("11002200", "33004400"):
        d = os.path.join(a.sys1, bank)
        os.makedirs(d, exist_ok=True)
        open(os.path.join(d, "00110022.dlm"), "wb").write(mng)
        open(os.path.join(d, "00220033.dlm"), "wb").write(knl)
        open(os.path.join(d, "00440055.dlm"), "wb").write(rfs)
        open(os.path.join(d, "00550066.dlm"), "wb").write(dlm)
    print(f"{a.sys1} に完全なsys1を作りました(個体ID {a.chipid}、rootfs日付 {seg_date(hd)!r})")
    print("次: HDDをアンマウントしてnasneに挿し、電源を入れる")


V100_MD5 = "1c921378f2a7846a6492982c98c82fcd"       # 公式 v1.00 の 00550066.dlm(21,287,161バイト)。記事の値と一致


def cmd_v100(a):
    need_mounted(a.sys1, "sys1")
    import hashlib
    data = open(a.dlm, "rb").read()
    md5 = hashlib.md5(data).hexdigest()
    h = ofw_tool.header_of(data)
    if bytes(h[:3]) != b"DLM" or ofw_tool.crc_of(h, data[64:]) != int.from_bytes(h[0x3C:0x40], "big"):
        sys.exit("エラー: v1.00の00550066.dlmとして不正(マジック/CRC)")
    if md5 != V100_MD5:
        print(f"注意: md5が既知のv1.00と違う({md5})。v1.00の00550066.dlm({len(data)}バイト、md5 {V100_MD5})ですか?")
    os.makedirs(os.path.join(a.sys1, "55006600"), exist_ok=True)
    for dst in (os.path.join(a.sys1, "00550066.dlm"), os.path.join(a.sys1, "55006600", "00550066.dlm")):
        open(dst, "wb").write(data)
    open(os.path.join(a.sys1, "00110022.dlm"), "wb").write(b"\0" * 148)
    print(f"{a.sys1}: 00550066.dlm、55006600/00550066.dlm、00110022.dlm(148バイトのゼロ)を置きました")
    print("次: nasneに挿して電源を入れ、約2分でREC/LANが高速点滅したら電源を抜き、入れ直す(v1.00が起動)")


# 録画DBの雛形(00000015/10000000.dat と 10000001.dat、同一内容)。実データは先頭121バイトで残り(合計100KB)はゼロ。
# 中身は世代カウンタだけのXML(個体IDもHDD IDも含まない)で、scripts/nasne_db.py が暗号化して作る(docs/15)。
# v1.00 が作ったものと、バイト単位で一致することを確認済み
DB_ROOT_XML = b'<?xml version="1.0" encoding="UTF-8" standalone="yes"?>\n<copy_count_mng><gen>00000002</gen></copy_count_mng>\n'


def db_root(gen=2):
    """録画DBの雛形。gen は NV の hdd_mng の内蔵の世代(新品の HDD と NV は 2。2 以外のときだけ、NV の値に合わせる)"""
    import nasne_db
    xml = DB_ROOT_XML if gen == 2 else DB_ROOT_XML.replace(b"<gen>00000002</gen>", f"<gen>{gen:08x}</gen>".encode())
    return nasne_db.build(xml)


DB_SIZE = 102400


def cmd_p3init(a):
    root = a.p3
    need_mounted(root, "p3")
    if not os.path.isdir(root):
        sys.exit(f"エラー: {root} が無い")
    if [n for n in os.listdir(root) if n != "lost+found"]:
        sys.exit(f"エラー: {root} が空ではない。p3 が空(mkdisk 直後)のときだけ使えます(録画データを守るため)。\n"
                 f"  手順2でnasneを一度起動すると、p3に share などが作られて空でなくなることがあります。その場合は、sys1を消さずにp3だけ作り直せます:\n"
                 f"    sudo umount {root}; sudo python3 scripts/nasne_hdd_rebuild.py mkdisk /dev/sdX --serial <シリアル> --p3-only")
    def mk(path, mode=0o755):
        os.makedirs(os.path.join(root, path), exist_ok=True)
        os.chmod(os.path.join(root, path), mode)
    mk("00000015")
    for i in range(96):
        mk(f"00000015/{i:02d}", 0o341)
    blob = db_root(getattr(a, "gen", 2))
    for n in ("10000000.dat", "10000001.dat"):
        open(os.path.join(root, "00000015", n), "wb").write(blob + b"\0" * (DB_SIZE - len(blob)))
    for d in ("00000021/00000001", "00000021/00000002", "00000021/00000003", "opt/CMA/SCE", "opt/CMA/tmp"):
        mk(d)
    open(os.path.join(root, "00000021", "00000005"), "wb").write(os.urandom(8))
    for d in ("share", "setup"):
        mk(d, 0o775)
    for d in ("VIDEO", "MUSIC", "PHOTO"):
        mk("share/" + d)
    open(os.path.join(root, "setup", "index.html"), "w").write(
        '<html>\n<meta http-equiv="refresh" content="0;url=/nasne_home/index.html">\n</html>\n')
    cmd_hai(a)


def cmd_hai(a):
    import nasne_hai
    nasne_hai.cmd_gen(argparse.Namespace(outdir=a.p3, chipid=a.chipid, device=a.device, vendor=None, model=None, serial=None))


def _run(cmd, **kw):
    import subprocess
    r = subprocess.run(cmd, capture_output=True, text=True, **kw)
    if r.returncode != 0:
        sys.exit(f"エラー: {' '.join(cmd)}\n{r.stderr or r.stdout}")
    return r.stdout


def _mkfs_p3(part, size):
    # 記事のオプション。agcount は容量で変える(1TBまで4、2TBまで8、それ以上は16)。物理セクタに関係なく -s size=512
    agc = 4 if size <= 1.2e12 else (8 if size <= 2.5e12 else 16)
    _run(["mkfs.xfs", "-q", "-f", "-m", "crc=0", "-d", f"agcount={agc}", "-i", "size=256,attr=2,projid32bit=0",
          "-L", "user", "-n", "ftype=0", "-s", "size=512", part])


def cmd_mkdisk(a):
    import subprocess
    dev = a.device
    if not os.path.exists(dev):
        sys.exit(f"エラー: {dev} が無い")
    info = subprocess.run(["lsblk", "-dno", "TYPE,SIZE,MODEL,SERIAL", dev], capture_output=True, text=True).stdout.split()
    if not info or info[0] not in ("disk", "loop"):
        sys.exit(f"エラー: {dev} はディスク全体ではない(区画ではなく /dev/sdX を指定)")
    serial = _run(["lsblk", "-dno", "SERIAL", dev]).strip() or "none"
    if serial != a.serial:
        sys.exit(f"エラー: シリアルが違う。{dev} は『{' '.join(info[1:])}』、シリアル『{serial}』。`--serial {serial}` で確認済みと示してください")
    mounted = [l for l in _run(["lsblk", "-no", "MOUNTPOINT", dev]).split() if l]
    if mounted:
        sys.exit(f"エラー: マウント中の区画がある: {mounted}")
    root_src = _run(["findmnt", "-no", "SOURCE", "/"]).strip()
    if root_src.startswith(dev):
        sys.exit("エラー: システムのディスクです")
    size = int(_run(["lsblk", "-bdno", "SIZE", dev]).strip())
    p = lambda n: dev + ("p" if dev[-1].isdigit() else "") + str(n)
    if a.p3_only:
        if not os.path.exists(p(3)):
            sys.exit(f"エラー: {p(3)} が無い。先に --p3-only なしで mkdisk を実行してください")
        print(f"{dev}: {' '.join(info[1:])} の p3 ({p(3)}) だけを作り直します(sys1・sys2はそのまま)")
        _mkfs_p3(p(3), size)
        print("完了: p3(XFS)を空にしました。次: p3をマウントして p3init")
        return
    print(f"{dev}: {' '.join(info[1:])} シリアル {serial} ({size / 1e9:.0f}GB) を全消去して nasne 用に作り直します")
    _run(["wipefs", "-a", dev])
    open(dev, "r+b").write(b"\0" * (8 << 20))                       # 先頭8MB(区画表・旧署名)を消す
    layout = "label: dos\nunit: sectors\nstart=2048, size=524288, type=83, bootable\nstart=526336, size=2097152, type=83\n"
    if a.p3 in ("xfs", "raw"):
        layout += "start=2623488, type=83\n"
    subprocess.run(["sfdisk", "--force", dev], input=layout, text=True, capture_output=True, check=True)
    _run(["partprobe", dev])
    import time
    time.sleep(1)
    _run(["mkfs.ext3", "-q", "-F", "-L", "sys1", p(1)])
    _run(["mkfs.ext3", "-q", "-F", "-L", "sys2", p(2)])
    if a.p3 == "xfs":
        _mkfs_p3(p(3), size)
    elif a.p3 == "raw":
        with open(p(3), "r+b") as f:                                 # 先頭8MBをゼロにする(onepass の起動フックが「未初期化」と判定する)
            f.write(b"\0" * (8 << 20))
    print("完了: sys1(ext3)・sys2(ext3)" + ("・user(XFS)" if a.p3 == "xfs" else ("・p3(未初期化)" if a.p3 == "raw" else "")) + "。次: sys1をマウントして onepass(推奨)、または v100 / phase1→final")


def hdr(path):
    return ofw_tool.header_of(open(path, "rb").read(64))


def cmd_verify(a):
    need_mounted(a.sys1, "sys1")
    ok = True
    top = os.path.join(a.sys1, "00110022.dlm")
    rootfs = os.path.join(a.sys1, "00550066.dlm")
    for p in (top, rootfs):
        if not os.path.exists(p):
            print("NG: 無い:", p); ok = False
    if not ok:
        sys.exit(1)
    r = dlm_mng.parse(open(top, "rb").read())
    print(f"mng: CRC {'OK' if r['crc_ok'] else 'NG'} / 個体ID {r['chipid'].hex()} / rootfs日付 {r['rootfs_date']!r}")
    ok &= r["crc_ok"]
    data = open(rootfs, "rb").read()
    h = ofw_tool.header_of(data)
    crc_ok = ofw_tool.crc_of(h, data[64:]) == int.from_bytes(h[0x3C:0x40], "big")
    date = seg_date(h)
    print(f"rootfs: magic={bytes(h[:4])!r} CRC {'OK' if crc_ok else 'NG'} / +8={int.from_bytes(h[8:10],'big')} / 日付 {date!r}")
    ok &= crc_ok and bytes(h[:3]) == b"DLM"
    if date != r["rootfs_date"]:
        print("NG: mngのrootfs日付とrootfsヘッダの日付が違う(DLM date ERRORになります)"); ok = False
    if int.from_bytes(h[8:10], "big") == 0:
        print("注意: rootfsのヘッダ+8が0(ステップ1用の版)。ステップ2のfinalで公式のものに置き換えてください")
    for bank in ("11002200", "33004400"):
        d = os.path.join(a.sys1, bank)
        print(f"{bank}: {'あり' if os.path.isdir(d) else 'なし(initがSPIから自動作成するはずだが未検証)'}")
    print("結果:", "OK" if ok else "NG")
    sys.exit(0 if ok else 1)


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--allow-unmounted", action="store_true", help="書き込み先がマウントされていなくても続ける(通常は不要)")
    sub = ap.add_subparsers(dest="cmd", required=True)
    p = sub.add_parser("phase1"); p.add_argument("package"); p.add_argument("sys1")
    p = sub.add_parser("read-id"); p.add_argument("path")
    p = sub.add_parser("onepass"); p.add_argument("package"); p.add_argument("sys1"); p.add_argument("--mngfix", help="ビルド済みの mngfix(省略時は mipsel-linux-gnu-gcc でソースからビルド)")
    p = sub.add_parser("final"); p.add_argument("package"); p.add_argument("sys1"); p.add_argument("--chipid", required=True)
    p = sub.add_parser("swap"); p.add_argument("package"); p.add_argument("--old-p3", required=True, help="旧HDD(録画の入った公式FWのHDD)の p3 のマウント先(読み取りだけ)"); p.add_argument("--sys1", required=True, help="新HDDの sys1 のマウント先"); p.add_argument("--p3", required=True, help="新HDDの p3 のマウント先(mkdisk --p3 xfs 直後の空のXFS)"); p.add_argument("--mngfix", help="ビルド済みの mngfix(省略時は mipsel-linux-gnu-gcc でソースからビルド)"); p.add_argument("--checksum", action="store_true", help="コピー後に全ファイルの sha256 も照合する(時間がかかる)")
    p = sub.add_parser("newhdd"); p.add_argument("package"); p.add_argument("--sys1", required=True, help="新HDDの sys1(マウント済み)"); p.add_argument("--p3", required=True, help="新HDDの p3(マウント済み。mkdisk --p3 xfs 直後の空)")
    p.add_argument("--chipid", help="この本体の個体ID(16桁hex)。外付けの .hai などから読むなら --chipid-from"); p.add_argument("--chipid-from", dest="chipid_from", help=".hai か 00110022.dlm か、それらのあるディレクトリ(外付けのマウント先など)")
    p.add_argument("--gen", type=lambda x: int(x, 0), default=2, help="録画DBの雛形の世代(NV の内蔵の hdd_mng の gen。新品は 2 で、通常は変えない)"); p.add_argument("--mngfix", help="ビルド済みの mngfix(省略時はビルド)")
    p = sub.add_parser("mkext"); p.add_argument("device"); p.add_argument("--serial", required=True, help="USB 記述子のシリアル(誤爆防止。sysfs の serial / ls /dev/disk/by-id の usb-… の末尾)")
    p = sub.add_parser("swap-ext"); p.add_argument("package"); p.add_argument("--old-ext", required=True, help="旧外付け(録画の入った公式FWの外付けHDD)のマウント先(読み取りだけ)"); p.add_argument("--new-ext", required=True, help="新外付けのマウント先(mkext 直後の空の FAT32)"); p.add_argument("--sys1", required=True, help="この本体の内蔵HDD の sys1 のマウント先"); p.add_argument("--mngfix", help="ビルド済みの mngfix(省略時は mipsel-linux-gnu-gcc でソースからビルド)"); p.add_argument("--checksum", action="store_true", help="コピー後に全ファイルの sha256 も照合する(時間がかかる)")
    p = sub.add_parser("verify"); p.add_argument("sys1")
    p = sub.add_parser("v100"); p.add_argument("dlm"); p.add_argument("sys1")
    p = sub.add_parser("p3init"); p.add_argument("p3"); p.add_argument("--chipid", required=True); p.add_argument("--device", required=True)
    p = sub.add_parser("hai"); p.add_argument("p3"); p.add_argument("--chipid", required=True); p.add_argument("--device", required=True)
    p = sub.add_parser("mkdisk"); p.add_argument("device"); p.add_argument("--serial", required=True); p.add_argument("--p3", choices=["xfs", "raw", "none"], default="xfs", help="xfs=XFSを作る / raw=区画だけ作って未初期化(onepassで本体が初期化) / none=区画を作らない"); p.add_argument("--p3-only", action="store_true", help="p3(XFS)だけ作り直す(sys1・sys2は消さない)")
    a = ap.parse_args()
    globals()["ALLOW_UNMOUNTED"] = a.allow_unmounted
    {"phase1": cmd_phase1, "onepass": cmd_onepass, "read-id": cmd_read_id, "final": cmd_final, "swap": cmd_swap, "newhdd": cmd_newhdd, "swap-ext": cmd_swap_ext, "mkext": cmd_mkext, "verify": cmd_verify, "v100": cmd_v100, "mkdisk": cmd_mkdisk, "hai": cmd_hai, "p3init": cmd_p3init}[a.cmd](a)


if __name__ == "__main__":
    main()
