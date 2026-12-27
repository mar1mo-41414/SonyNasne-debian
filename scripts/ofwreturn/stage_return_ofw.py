#!/usr/bin/env python3
"""配布版(Debian 12)の nasne を、Debian 側から公式ファーム(v2.60)へ戻す準備をする(PC 側のツール)。

外付けの書き込み器も、HDD の取り外しも要らない。nasne の sys2(変換インストーラーの rootfs。公式の更新で毎回作り直される領域)に、
「公式へ戻す」スクリプト(return_ofw.sh)と、その材料を置く。--arm を付けると、Debian の p3 から「完了の印」を外す。
次の起動で、起動側(init_boot_conv)が回復経路の sys2 へ落ち、そこでスクリプトが走る(p3 は使われていない状態)。

材料(すべて、この nasne のものから作る):
  - 公式 v2.60 一式 : 変換のとき公式の更新が sys1 の 33004400/ に残した「更新前の控え」。公式の v2.60 と SHA-256 が一致するときだけ使う
  - SPI の中身     : 変換の前に取ったバックアップ(sys1 の spi_backup/spi_mtd0.bin)。変換が書き換えた 3 箇所だけを戻す。
                     バックアップが無いときは、--spi-from-official を付けると、公式 v2.60 のパッケージ(sys1 の 33004400/)から
                     その 3 箇所を組み直す(official_spi.py、docs/29)。今の SPI の A・RFS が、先頭 64KB 以外パッケージと
                     一致するときだけ書く(戻し側が書く前に確認する)
  - p3 の初期構造   : p3init(.hai・録画 DB の雛形)を、この nasne の個体 ID と HDD の識別から PC で作る
  - p3 の XFS      : 空の XFS を「ファイル上」で mkfs.xfs して作り、書かれた部分だけのパッチにする(p3patch.py)。nasne の実デバイス
                     に直接 mkfs.xfs すると壊れた結果になって失敗する(実機で確認)ので、実デバイスには mkfs しない。
                     mkfs.xfs(xfsprogs)は、nasne 上(local)では apt で自動で入れる。PC で作るときは PC に要る
  - mtdtool        : RFS 先頭(0x600000-0x60ffff)の書き込みを許可した専用ビルド(-DALLOW_RFS_HEAD)。バイナリは配らず、
                     nasne 上(local)では gcc を apt で入れてその場でビルドする
  - NV(旧 HDD 無しの換装): 本体の NV(/dev/mtd1)が覚えている「内蔵 HDD」の登録が、今挿さっている HDD と違うとき(内蔵 HDD が故障して
                     換えた、など)、公式は起動の約 1 分後に固まる。それを防ぐため、NV の内蔵 HDD のレコードだけを今の HDD に書き換えた NV を
                     作って同梱し、戻す処理が SPI を書く前に NV へ書く(外付けなど、ほかのレコード・世代は変えない。docs/30 §9)。
                     一致しているとき・NV が初期状態のときは、NV に触らない。--skip-nv-fix で、この処理自体を飛ばせる
                     (NV の読み出しは依存無しの純 Python。作り直しに mkfs.jffs2 が要る: nasne 上(local)では apt の mtd-utils を自動で入れる)

使い方:
  nasne 上で(root):  python3 stage_return_ofw.py local --arm --reboot
  PC から:           python3 stage_return_ofw.py <nasne の IP> [--arm]
前提: 公式 v2.60 の KRST3101_0260_SECURE.dlm の SHA-256 は、下の OFW_V260_SHA256(Sony の公開サーバのファイルと同一)。
"""
import argparse, hashlib, io, os, shutil, subprocess, sys, tarfile, tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
SCRIPTS = os.path.dirname(HERE)
sys.path.insert(0, SCRIPTS)
sys.path.insert(0, HERE)
OFW_V260_SHA256 = "3f6ed5bc451de006c3309bc1c37e0ece11edd686d641853601cc1296e8084987"  # Sony の公開サーバの KRST3101_0260_SECURE.dlm
SSH = ["ssh", "-o", "BatchMode=yes", "-o", "StrictHostKeyChecking=no", "-o", "UserKnownHostsFile=/dev/null", "-o", "LogLevel=ERROR"]


def sh(host, cmd, inp=None, check=True):
    """host が "local" なら、この機械(nasne 上で実行するとき)でそのまま実行する。それ以外は ssh。"""
    if host == "local":
        r = subprocess.run(["sh", "-c", cmd], input=inp, capture_output=True)
    else:
        r = subprocess.run(SSH + ["root@" + host, cmd], input=inp, capture_output=True)
    if check and r.returncode != 0:
        sys.exit(f"エラー: {cmd[:80]!r}\n{r.stderr.decode(errors='replace')}")
    return r.stdout


def sha(b):
    return hashlib.sha256(b).hexdigest()


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("host", help="nasne の IP(PC から実行)。nasne の上で実行するときは local")
    ap.add_argument("--mtdtool", help="RFS 先頭の書き込みを許可した専用ビルドの mtdtool(未指定なら、PC では mipsel-linux-gnu-gcc でビルド、nasne 上では同じ場所の mtdtool-ofwreturn)")
    ap.add_argument("--reboot", action="store_true", help="--arm のあと、そのまま再起動する")
    ap.add_argument("--arm", action="store_true", help="p3 の完了の印を外して、次の起動で戻す処理に落とす")
    ap.add_argument("--spi-from-official", action="store_true", help="SPI のバックアップを使わず、公式 v2.60 のパッケージ(33004400/)から SPI の 3 箇所を組み直す。"
                    "バックアップ(sys1 の spi_backup/spi_mtd0.bin)が無いときは、これを付けないと止まる")
    ap.add_argument("--skip-nv-fix", action="store_true", help="NV の内蔵 HDD の登録を今の HDD に合わせる処理をしない(NV には一切触らない)")
    ap.add_argument("--ofw-sha256", default=OFW_V260_SHA256, help="公式 v2.60(KRST3101_0260_SECURE.dlm)の SHA-256")
    a = ap.parse_args()
    h = a.host

    print("== 材料の確認 ==")
    sh(h, "mkdir -p /run/ofwr/s1 /run/ofwr/s2; mountpoint -q /run/ofwr/s1 || mount /dev/sda1 /run/ofwr/s1; mountpoint -q /run/ofwr/s2 || mount /dev/sda2 /run/ofwr/s2")
    try:
        pkg = b"".join(sh(h, f"cat /run/ofwr/s1/33004400/{n}.dlm") for n in ("00220033", "00440055", "00550066"))
        mng = sh(h, "cat /run/ofwr/s1/33004400/00110022.dlm")
        have_bk = sh(h, "[ -f /run/ofwr/s1/spi_backup/spi_mtd0.bin ] && echo y || echo n").decode().strip() == "y"
        official_spi_mode = a.spi_from_official
        if not have_bk and not official_spi_mode:
            sys.exit("エラー: SPI のバックアップ(sys1 の spi_backup/spi_mtd0.bin)が無い。公式 v2.60 のパッケージ(33004400/)から SPI を組み直して戻すには、"
                     "--spi-from-official を付けて再実行してください(仕組みは docs/29)。")
        bk = None if official_spi_mode else sh(h, "cat /run/ofwr/s1/spi_backup/spi_mtd0.bin")
        ident = sh(h, "lsblk -dno MODEL,SERIAL /dev/sda").decode().split()
        model, serial = " ".join(ident[:-1])[:16], ident[-1]
        if sha(pkg) != a.ofw_sha256:
            sys.exit(f"エラー: nasne の 33004400/ は公式 v2.60 ではない(SHA-256 {sha(pkg)})。中止")
        if bk is not None and len(bk) != 13631488:
            sys.exit("エラー: SPI のバックアップのサイズが違う。中止")
        import dlm_mng
        r = dlm_mng.parse(mng)
        if not r["crc_ok"]:
            sys.exit("エラー: 公式のマネージャ(00110022.dlm)の CRC が合わない")
        chipid = r["chipid"].hex()
        print(f"公式 v2.60 の控え: OK / 個体ID {chipid} / HDD ATA {model!r} {serial!r} / " + (f"SPI バックアップ {sha(bk)[:16]}…" if bk is not None else "SPI はバックアップを使わず、公式パッケージから組み直す"))

        # --- NV: 内蔵 HDD の登録が今の HDD と違うなら、そのレコードだけを書き換えた NV を作る(旧 HDD 無しの換装。書くのは戻す処理の中) ---
        nv_new, nv_orig, gen = None, None, 2
        if a.skip_nv_fix:
            print("NV: --skip-nv-fix が指定されたので、NV には触りません(今の HDD が NV の登録と違うと、公式は固まります)")
        else:
            import nv_registry as NVR
            nv_orig = sh(h, "cat /dev/mtd1")
            if len(nv_orig) != NVR.NV_SIZE:
                sys.exit(f"エラー: /dev/mtd1 の読み出しが {len(nv_orig):#x} バイト({NVR.NV_SIZE:#x} のはず)。NV を扱わずに進めるなら --skip-nv-fix")
            try:
                state, recs = NVR.internal_state(nv_orig, "ATA", model, serial)
                gens = NVR.hdd_mng_gens(nv_orig)
                if "00000000" in gens:
                    gen = int(gens["00000000"][1], 16)
                if state == "match":
                    print(f"NV: 内蔵 HDD の登録は今の HDD({model!r} {serial!r})と一致。NV には触りません")
                elif state == "none":
                    print("NV: 内蔵 HDD の登録が無い(NV が初期状態)。NV には触りません(公式が新しく登録します)")
                else:
                    old_ids = sorted({(r["model"], r["serial"]) for _, r in recs})
                    print(f"NV: 内蔵 HDD の登録 {old_ids} が、今の HDD({model!r} {serial!r})と違います。")
                    print("    このまま公式を起動すると、公式は約 1 分後に固まります。NV の内蔵 HDD のレコードだけを今の HDD に書き換えます(ほかのレコードは変えません)")
                    if shutil.which("mkfs.jffs2") is None and not os.path.exists("/usr/sbin/mkfs.jffs2"):
                        if h == "local" and os.geteuid() == 0:
                            print("mkfs.jffs2 が無いので、apt で mtd-utils を入れます")
                            subprocess.run(["apt-get", "update", "-qq"], check=True)
                            subprocess.run(["apt-get", "-y", "install", "mtd-utils"], check=True)
                        else:
                            sys.exit("エラー: mkfs.jffs2 が無い(mtd-utils を入れてください。例: sudo apt install mtd-utils)。NV を扱わずに進めるなら --skip-nv-fix")
                    nv_new, changed = NVR.rewrite_nv(nv_orig, "ATA", model, serial)
                    kept = [(n, r["fs"], r["model"], r["serial"]) for n, rs in NVR.read_tables(nv_new).items() for r in rs if not (r["name"] == "hdd0" and r["fs"] == "xfs")]
                    print(f"    書き換えるファイル: {changed}(作り直した NV は、jffs2dump の CRC と読み戻しの完全一致を確認済み)")
                    print(f"    そのまま残るレコード(外付けなど): {kept if kept else 'なし'}")
                if gen != 2:
                    print(f"    NV の内蔵 HDD の世代(hdd_mng の gen)が {gen}(新品は 2)なので、空の内蔵 HDD の世代ファイルもそれに合わせます(未検証)")
            except NVR.NvError as e:
                sys.exit(f"エラー: NV: {e}。NV を扱わずに進めるなら --skip-nv-fix")

        with tempfile.TemporaryDirectory() as tmp:
            # --- p3init(.hai・録画 DB の雛形・空のディレクトリ群) ---
            import argparse as ap2, nasne_hdd_rebuild as R, nasne_hai
            nasne_hai.device_identity = lambda dev: ("ATA", model, serial)
            R.ALLOW_UNMOUNTED = True
            p3 = os.path.join(tmp, "p3")
            os.makedirs(p3)
            R.cmd_p3init(ap2.Namespace(p3=p3, chipid=chipid, device="/dev/sda", gen=gen))
            buf = io.BytesIO()
            with tarfile.open(fileobj=buf, mode="w") as t:
                for root, dirs, files in os.walk(p3):
                    for n in sorted(dirs) + sorted(files):
                        full = os.path.join(root, n)
                        ti = t.gettarinfo(full, arcname=os.path.relpath(full, p3))
                        ti.uid = ti.gid = 0; ti.uname = ti.gname = "root"
                        if ti.isreg():
                            with open(full, "rb") as f:
                                t.addfile(ti, f)
                        else:
                            t.addfile(ti)
            p3tar = buf.getvalue()
            hai = open(os.path.join(p3, "00000000.hai"), "rb").read()
            # --- mtdtool(RFS 先頭の許可つき) ---
            mt = a.mtdtool or os.path.join(HERE, "mtdtool-ofwreturn")
            if not a.mtdtool and not os.path.exists(mt):
                mt = os.path.join(tmp, "mtdtool")
                fl = "-nostdlib -static -fno-pic -mno-abicalls -mips32r2 -O2 -ffreestanding -fno-tree-loop-distribute-patterns -fno-stack-protector -e __start".split()
                src = os.path.join(SCRIPTS, "userspace_tools", "mtdtool.c")
                if not os.path.exists(src):
                    src = os.path.join(SCRIPTS, "tools", "mtdtool.c")
                have = lambda c: subprocess.run(["which", c], capture_output=True).returncode == 0
                cc = "mipsel-linux-gnu-gcc" if have("mipsel-linux-gnu-gcc") else None
                if cc is None and h == "local" and os.uname().machine.startswith("mips"):
                    # nasne 自身で作る(バイナリは配らない方針): gcc が無ければ apt で入れる(root のとき)
                    if not have("gcc") and os.geteuid() == 0:
                        print("gcc が無いので apt で入れます…")
                        subprocess.run(["apt-get", "update", "-qq"], check=False)
                        subprocess.run(["apt-get", "install", "-y", "-qq", "gcc"], check=True)
                    cc = "gcc" if have("gcc") else None
                if cc is None:
                    sys.exit("エラー: 専用ビルドの mtdtool が無く、コンパイラも無い。--mtdtool で指定するか、nasne 上(local)で root で実行してください")
                subprocess.run([cc] + fl + ["-DALLOW_RFS_HEAD", "-o", mt, src], check=True, cwd=os.path.dirname(src))
            mtdtool = open(mt, "rb").read()
            # --- p3 の XFS パッチ(p3 のサイズは、この nasne の p3 と同じにする) ---
            import p3patch
            if subprocess.run(["which", "mkfs.xfs"], capture_output=True).returncode != 0:
                if h == "local" and os.geteuid() == 0:
                    print("mkfs.xfs が無いので、apt で xfsprogs を入れます")
                    subprocess.run(["apt-get", "update", "-qq"], check=True)
                    subprocess.run(["apt-get", "-y", "install", "xfsprogs"], check=True)
                else:
                    sys.exit("エラー: mkfs.xfs が無い(xfsprogs を入れてください)")
            p3size = int(sh(h, "cat /sys/block/sda/sda3/size").decode()) * 512
            pd = os.path.join(tmp, "p3patch")
            info = p3patch.build(p3size, pd)
            print(f"p3 のパッチ: {p3size} バイト用 / 操作 {info['ops']} / blob {info['blob_blocks']} ブロック")
            patch = {n: open(os.path.join(pd, n), "rb").read() for n in ("manifest", "blob")}

        if bk is not None:
            pieces = {"rfs_head.bin": bk[0x600000:0x610000], "b_slot.bin": bk[0x380000:0x600000], "a_head.bin": bk[0x100000:0x110000]}
        else:
            import official_spi
            pieces = official_spi.derive(pkg)       # a_head / rfs_head / b_slot と、確認用の a_rest / rfs_rest
            # 今の SPI(読むだけ)が、変換直後の想定の状態か: A・RFS の先頭 64KB 以降が、公式 v2.60 のパッケージと一致すること。
            # 一致しない SPI には書かない(別のカーネルを入れている、別の版から変換した、など)。戻し側でも、書く直前にもう一度確認する
            cur = sh(h, "cat /dev/mtd0")
            ar, rr = pieces["a_rest.bin"], pieces["rfs_rest.bin"]
            if len(cur) != 0xd00000:
                sys.exit(f"エラー: /dev/mtd0 の読み出しが {len(cur):#x} バイト(0xd00000 のはず)。中止")
            ok_a = cur[official_spi.A_OFF + official_spi.HEAD:official_spi.A_OFF + official_spi.HEAD + len(ar)] == ar
            ok_r = cur[official_spi.RFS_OFF + official_spi.HEAD:official_spi.RFS_OFF + official_spi.HEAD + len(rr)] == rr
            if not (ok_a and ok_r):
                sys.exit(f"エラー: 今の SPI が想定の状態ではない(KNL スロット A の先頭 64KB 以降が公式 v2.60 と一致: {ok_a}、RFS: {ok_r})。"
                         "公式のパッケージから組み直して戻せるのは、変換直後の状態だけです。SPI のバックアップがあれば、そちらで戻してください。中止")
            print("今の SPI: KNL スロット A・RFS の先頭 64KB 以降が公式 v2.60 と一致(組み直して戻せる状態)")
        files = {"p3init.tar": p3tar, "mtdtool": mtdtool, **pieces}
        if nv_new is not None:
            files["nv_new.bin"] = nv_new
        sums = "".join(f"{sha(v)} {k}\n" for k, v in files.items()) + f"{sha(hai)} 00000000.hai\n" + "".join(f"{sha(v)} p3patch/{k}\n" for k, v in patch.items())
        if bk is not None:
            expect = (f'OFW_PKG_SHA256="{sha(pkg)}"\nBACKUP_SHA256="{sha(bk)}"\n')
        else:
            expect = (f'OFW_PKG_SHA256="{sha(pkg)}"\nSPI_MODE="official"\n'
                      f'A_REST_LEN="{len(pieces["a_rest.bin"]):#x}"\nRFS_REST_LEN="{len(pieces["rfs_rest.bin"]):#x}"\n')

        if nv_new is not None:
            expect += f'NV_ORIG_SHA256="{sha(nv_orig)}"\nNV_NEW_SHA256="{sha(nv_new)}"\n'

        print("== sys2 へ材料を置く ==")
        sh(h, "rm -rf /run/ofwr/s2/ret; mkdir -p /run/ofwr/s2/ret")
        tb = io.BytesIO()
        with tarfile.open(fileobj=tb, mode="w") as t:
            def add(name, data, mode=0o644):
                ti = tarfile.TarInfo(name); ti.size = len(data); ti.mode = mode; ti.uid = ti.gid = 0
                t.addfile(ti, io.BytesIO(data))
            for k, v in files.items():
                add(k, v, 0o755 if k == "mtdtool" else 0o644)
            for k, v in patch.items():
                add("p3patch/" + k, v)
            add("SUMS", sums.encode()); add("EXPECT", expect.encode()); add("ARMED", b"1\n")
        sh(h, "tar -xf - -C /run/ofwr/s2/ret", inp=tb.getvalue())
        # 入口の差し替え(元は installer.sh.conv に残す)
        sh(h, "cd /run/ofwr/s2; [ -f installer.sh.conv ] || cp installer.sh installer.sh.conv")
        sh(h, "cat > /run/ofwr/s2/installer.sh.new && chmod 755 /run/ofwr/s2/installer.sh.new && mv /run/ofwr/s2/installer.sh.new /run/ofwr/s2/installer.sh",
           inp=open(os.path.join(HERE, "return_ofw.sh"), "rb").read())
        sh(h, "sync")
        print("sys2 に装填しました(/ret と /installer.sh)")

        if a.arm:
            print("== 装填(p3 の完了の印を外す)==")
            sh(h, "rm -f /etc/nasne-rootfs-ready; sync")
            print("次の再起動で、公式へ戻す処理に落ちます。")
            if a.reboot:
                print("再起動します")
                sh(h, "sync; (sleep 2; reboot) >/dev/null 2>&1 &", check=False)
        else:
            print("まだ装填していません(--arm を付けて再実行すると、p3 の完了の印を外します)")
    finally:
        sh(h, "sync; umount /run/ofwr/s2 /run/ofwr/s1 2>/dev/null; true", check=False)


if __name__ == "__main__":
    main()
