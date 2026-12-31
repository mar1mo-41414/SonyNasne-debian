#!/usr/bin/env python3
"""公式 2.60 に sshd(公開鍵認証のみの dropbear)だけを足した .dlm / KRST を作る(PC 側だけ。実機には触れない)。

公式の rootfs tar は、エントリを保ったまま、次だけを変える。
  - usr/sbin/dropbear、root/.ssh/authorized_keys を追加
  - /root の所有者を 0:0 に(公式のままだと dropbear が鍵認証を拒否する)
  - rcS(後のもの)の startdtvtuner の直前に sshd の起動を足す

出力:
  <out>/sshd261_krst.dlm  公式アップデート経路で送る用(版 0261。公式 KNL/RFS + DLM)
  <out>/sshd260.dlm       導入後に sys1 の 00550066.dlm へ ssh で置き直す用(版表示 0260)
Sony のファームを含むので、出力は git に入れない・配らない。
"""
import argparse, copy, gzip, hashlib, io, os, shutil, struct, sys, tarfile
import urllib.request

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.join(HERE, ".."))
sys.path.insert(0, HERE)
import build_dlm                    # noqa: E402
import make_stage1_dlm as mk       # noqa: E402
from dlm_crypto import NasneBlowfish  # noqa: E402

BLOCK = """# ======== sshd (公開鍵認証のみ) ========
# 失敗しても下の startdtvtuner は必ず実行する。ホスト鍵は sys1 に保存し、ログは RAM(/tmp)に置く。
mkdir -p /tmp/s1
mount -t ext3 /dev/sda1 /tmp/s1
mkdir -p /tmp/s1/sshd
ifconfig eth0 up
udhcpc -i eth0 -q -n >/dev/null 2>&1
cp /usr/sbin/dropbear /usr/bin/dropbearkey 2>/dev/null
cp /usr/sbin/dropbear /usr/bin/scp 2>/dev/null
[ -f /tmp/s1/sshd/host_ed25519 ] || /usr/bin/dropbearkey -t ed25519 -f /tmp/s1/sshd/host_ed25519 >/tmp/dropbear.log 2>&1
( /usr/sbin/dropbear -F -r /tmp/s1/sshd/host_ed25519 -p 22 >>/tmp/dropbear.log 2>&1 ) &
sync
# ======== end ========"""


def header(seg):
    return bytes(NasneBlowfish().chain_decrypt(seg[:64]))


def relabel(seg, major, sub):
    h = bytearray(header(seg))
    h[4:8] = len(seg).to_bytes(4, "big")
    h[8:10] = major.to_bytes(2, "big")
    h[10:12] = sub.to_bytes(2, "big")
    h[0x3C:0x40] = bytes(4)
    h[0x3C:0x40] = struct.pack(">I", build_dlm.compute_crc(bytes(h), seg[64:]))
    return NasneBlowfish().chain_encrypt(bytes(h)) + seg[64:]


OFFICIAL_URL = "http://ps-peripheral.dl.playstation.net/ps-peripheral/nasne/0260/KRST3101_0260_SECURE.dlm"
OFFICIAL_SHA256 = "3f6ed5bc451de006c3309bc1c37e0ece11edd686d641853601cc1296e8084987"
OFFICIAL_CACHE = os.path.join(HERE, "..", "..", "build_stage1", "KRST3101_0260_SECURE.dlm")


def fetch_official(path=OFFICIAL_CACHE):
    """公式 2.60 のパッケージを Sony の公開サーバから取得する。取得済みで中身が正しければ、そのまま使う。"""
    def good(p):
        with open(p, "rb") as f:
            return hashlib.sha256(f.read()).hexdigest() == OFFICIAL_SHA256
    path = os.path.normpath(path)
    if os.path.isfile(path) and good(path):
        return path
    print(f"公式 2.60 を取得します: {OFFICIAL_URL}")
    os.makedirs(os.path.dirname(path), exist_ok=True)
    part = path + ".part"
    try:
        with urllib.request.urlopen(OFFICIAL_URL, timeout=60) as r, open(part, "wb") as f:
            shutil.copyfileobj(r, f)
        if not good(part):
            raise SystemExit("取得したファイルの SHA-256 が一致しません。時間をおいてやり直すか、--official で指定してください")
        os.replace(part, path)
    except OSError as e:
        raise SystemExit(f"取得できませんでした ({e})。手で取得して --official で指定してください")
    finally:
        if os.path.exists(part):
            os.unlink(part)
    return path


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--official", help="公式 2.60 の KRST パッケージ (省略すると Sony の公開サーバから取得する)")
    ap.add_argument("--dropbear", default=os.path.join(HERE, "..", "prebuilt", "dropbearmulti-mipsel"),
                    help="静的 MIPS の dropbearmulti (省略すると同梱の scripts/prebuilt/ のもの)")
    ap.add_argument("--pubkey", required=True, help="許可する公開鍵(.pub)")
    ap.add_argument("--out", required=True)
    a = ap.parse_args()

    pkg = open(a.official or fetch_official(), "rb").read()
    head, pos = [], 0          # KNL, RFS はバイトのまま使う
    official_dlm = None
    while pos < len(pkg):
        h = header(pkg[pos:pos + 64])
        size = int.from_bytes(h[4:8], "big")
        if h[:4].rstrip(b"\0") == b"DLM":
            official_dlm = pkg[pos:pos + size]
        else:
            head.append(pkg[pos:pos + size])
        pos += size
    h = header(official_dlm)
    assert (h[9], h[11]) == (2, 60), "入力は公式 2.60 であること"

    raw, _ = mk.dlm_to_tar_bytes(official_dlm)
    last_rcs = [i for i, (_, m) in enumerate(mk.iter_members(raw)) if m.name.lstrip("./") == mk.RCS_PATH][-1]
    buf = io.BytesIO()
    gz = gzip.GzipFile(fileobj=buf, mode="wb", compresslevel=6, mtime=0, filename="tmpdlm.tar")
    tw = tarfile.open(fileobj=gz, mode="w|", format=tarfile.GNU_FORMAT)
    for i, (tf, m) in enumerate(mk.iter_members(raw)):
        m = copy.copy(m)
        if m.name.strip("./") == "root" and m.isdir():
            m.uid = m.gid = 0
            m.uname = m.gname = "root"
        if i == last_rcs:
            lines = tf.extractfile(m).read().decode().split("\n")
            idx = [n for n, l in enumerate(lines) if l.strip() == mk.START_LINE]
            assert len(idx) == 1, "rcS が想定と違う"
            lines[idx[0]:idx[0]] = BLOCK.split("\n")
            data = "\n".join(lines).encode()
            m.size = len(data)
            tw.addfile(m, io.BytesIO(data))
        elif m.isreg():
            tw.addfile(m, tf.extractfile(m))
        else:
            tw.addfile(m)
    os.environ.setdefault("SOURCE_DATE_EPOCH", "1508811188")
    key = open(a.pubkey, "rb").read().replace(b"\r\n", b"\n")      # Windows の改行は LF にする
    assert key.startswith((b"ssh-ed25519 ", b"ssh-rsa ")), "公開鍵ではない"
    for name, data, mode, typ in (
            ("usr/sbin/dropbear", open(a.dropbear, "rb").read(), 0o755, tarfile.REGTYPE),
            ("root/.ssh", None, 0o700, tarfile.DIRTYPE),
            ("root/.ssh/authorized_keys", key, 0o600, tarfile.REGTYPE)):
        ti = mk.make_ti(name, data, mode, typ)
        tw.addfile(ti, io.BytesIO(data) if data is not None else None)
    tw.close()
    gz.close()

    import tempfile
    with tempfile.NamedTemporaryFile(delete=False) as t:     # Windows は開いたままのファイルを開き直せない
        t.write(official_dlm)
    try:
        seg = build_dlm.build_custom_dlm(t.name, buf.getvalue(), encrypt_body=False)
    finally:
        os.unlink(t.name)
    os.makedirs(a.out, exist_ok=True)
    for name, data in (("sshd261_krst.dlm", b"".join(head) + relabel(seg, 2, 61)),
                       ("sshd260.dlm", relabel(seg, 2, 60))):
        open(os.path.join(a.out, name), "wb").write(data)
        print(name, len(data))
    for s in (relabel(seg, 2, 61), relabel(seg, 2, 60)):
        ok, d = build_dlm.validate_dlm_bytes(s)
        assert ok, d


if __name__ == "__main__":
    main()
