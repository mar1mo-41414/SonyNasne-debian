#!/usr/bin/env python3
"""push 時のスタンプ(設計 §3.5.1)。

配布用 debian.dlm は汎用のまま(設定ブロックはゼロ)で配り、実際に投げる
コピーに対して、投げる側の環境に依存する値だけを push 時に書き込む:

  1. KNL(ローダー)内の設定ブロック "NSNCNFG1"(256バイト固定):
       base URL / カーネル(vmlinux.bin)のサイズと SHA-256 /
       静的IP フォールバック値 / フラグ(prefer_net 等)
     書き込み経路は dlm_crypto / seg.py の既存経路のみ:
     ヘッダ復号→本体復号→gunzip→マジック探索+書換→再gzip→
     再暗号化→サイズ/CRC 再計算→ヘッダ再暗号化。
  2. DLM(インストーラ rootfs)内の /etc/nasne-payload.conf:
       BASE_URL / ROOTIMG_SHA256 / KERNEL_SHA256
     (tar.gz の該当メンバーだけ差し替えて再構築する)

apt 設定(sources と公開鍵)は変換時の値ではなく導入後システムの
固定素材なので、スタンプ対象ではなくインストーラ rootfs に同梱する
(フェーズ1記録 §「apt 設定とスタンプの両立」参照)。

スタンプ後パッケージは verify_krst.py で自己検査してから投げる前提。

使い方:
  python3 stamp.py --in debian.dlm --out debian-stamped.dlm \
      --base-url http://192.168.1.10:18080/ \
      --kernel vmlinux.bin --rootimg root12.img.gz \
      [--static-ip 192.168.1.200 --static-mask 255.255.255.0 \
       --static-gw 192.168.1.1 --static-server 192.168.1.10] \
      [--prefer-net] [--payload-manifest payload-manifest.json]
"""
import argparse
import base64
import gzip
import hashlib
import io
import ipaddress
import json
import struct
import sys
import tarfile
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
sys.path.insert(0, str(Path(__file__).resolve().parent.parent))
import seg as segmod  # noqa: E402
from dlm_crypto import parse_segments  # noqa: E402

CFG_MAGIC = b"NSNCNFG1"
CFG_LEN = 256
FLAG_HAS_STATIC = 0x01
FLAG_PREFER_NET = 0x02
FLAG_HAS_KERNEL_HASH = 0x04


def sha256(b: bytes) -> str:
    return hashlib.sha256(b).hexdigest()


def build_cfg_block(base_url: str, kernel_size: int, kernel_sha: bytes,
                    static: dict | None, prefer_net: bool) -> bytes:
    blk = bytearray(CFG_LEN)
    blk[0:8] = CFG_MAGIC
    blk[8] = 1  # 設定ブロック形式の版
    flags = FLAG_HAS_KERNEL_HASH
    if static:
        flags |= FLAG_HAS_STATIC
    if prefer_net:
        flags |= FLAG_PREFER_NET
    blk[9] = flags
    url = base_url.encode("ascii")
    if len(url) > 63:
        raise ValueError("base URL が64バイト領域に収まらない")
    blk[10:12] = struct.pack(">H", len(url))
    blk[12:12 + len(url)] = url
    blk[76:80] = struct.pack(">I", kernel_size)
    blk[80:112] = kernel_sha
    if static:
        for off, key in ((112, "ip"), (116, "mask"), (120, "gw"), (124, "server")):
            blk[off:off + 4] = ipaddress.IPv4Address(static[key]).packed
    return bytes(blk)


def stamp_knl(knl_seg: bytes, blk: bytes) -> bytes:
    info = segmod.parse_own_segment(knl_seg)
    if not info["ok"] or info["magic"] != "KNL":
        raise ValueError(f"KNL セグメント検証失敗: {info.get('reason')}")
    payload = bytearray(info["payload"])
    at = payload.find(CFG_MAGIC)
    if at < 0:
        raise ValueError("ローダーイメージ内に NSNCNFG1 が無い")
    if payload.find(CFG_MAGIC, at + 1) >= 0:
        raise ValueError("NSNCNFG1 が複数ある")
    payload[at:at + CFG_LEN] = blk
    vmaj, vsub = info["version"]
    return segmod.build_knl_segment(bytes(payload), vmaj, vsub, info["date"])


def stamp_dlm(dlm_seg: bytes, conf_text: str) -> bytes:
    info = segmod.parse_own_segment(dlm_seg)
    if not info["ok"] or info["magic"] != "DLM":
        raise ValueError(f"DLM セグメント検証失敗: {info.get('reason')}")
    src = tarfile.open(fileobj=io.BytesIO(info["payload"]), mode="r:gz")
    members = src.getmembers()
    buf = io.BytesIO()
    done = False
    with gzip.GzipFile(fileobj=buf, mode="wb", compresslevel=9, mtime=0) as gz:
        with tarfile.open(fileobj=gz, mode="w") as dst:
            for m in members:
                if m.name in ("etc/nasne-payload.conf", "./etc/nasne-payload.conf"):
                    data = conf_text.encode()
                    m.size = len(data)
                    m.mtime = 0
                    dst.addfile(m, io.BytesIO(data))
                    done = True
                elif m.isfile():
                    dst.addfile(m, src.extractfile(m))
                else:
                    dst.addfile(m)
            if not done:
                m = tarfile.TarInfo("etc/nasne-payload.conf")
                data = conf_text.encode()
                m.size = len(data)
                m.mode = 0o644
                m.mtime = 0
                dst.addfile(m, io.BytesIO(data))
    vmaj, vsub = info["version"]
    return segmod.build_dlm_segment(buf.getvalue(), vmaj, vsub, info["date"])


def stamp_package(inp, out, base_url: str, kernel_path, rootimg_path,
                  static_ip: str | None = None,
                  static_mask: str = "255.255.255.0",
                  static_gw: str | None = None,
                  static_server: str | None = None,
                  prefer_net: bool = False,
                  bknl_path: str | None = None,
                  ssh_key_path: str | None = None,
                  erase_p3: bool = False) -> dict:
    """パッケージへ push 時スタンプを施し、マニフェスト dict を返す。

    スタンプ本体の唯一の実装。CLI (main) と nasne_push.py の --stamp は
    どちらもここを呼ぶ(二重実装にしないこと)。
    static_ip を渡すと静的フォールバック値も刻む(gw / server は
    省略時 static_ip で代替する。従来 CLI と同じ規則)。
    """
    inp, out = str(inp), str(out)
    kernel_path, rootimg_path = str(kernel_path), str(rootimg_path)
    data = Path(inp).read_bytes()
    segs = parse_segments(inp)
    if len(segs) != 3:
        raise ValueError(f"セグメントが3個でない: {len(segs)}")
    raw = {}
    for (off, magic, size, _flag, _date) in segs:
        raw[magic] = data[off:off + size]

    kernel = Path(kernel_path).read_bytes()
    rootimg_sha = sha256(Path(rootimg_path).read_bytes())
    kernel_sha = hashlib.sha256(kernel).digest()
    bknl_sha = sha256(Path(bknl_path).read_bytes()) if bknl_path else None

    static = None
    if static_ip:
        static = {"ip": static_ip, "mask": static_mask,
                  "gw": static_gw or static_ip, "server": static_server or static_ip}
    blk = build_cfg_block(base_url, len(kernel), kernel_sha, static, prefer_net)
    new_knl = stamp_knl(raw["KNL"], blk)

    conf = ("# nasne-payload.conf — push 時スタンプ(変換時データ)\n"
            f"BASE_URL={base_url}\n"
            f"ROOTIMG_SHA256={rootimg_sha}\n"
            f"KERNEL_SHA256={kernel_sha.hex()}\n")
    if bknl_sha:
        conf += f"BKNL_SHA256={bknl_sha}\n"
    if ssh_key_path:
        # 救援モードの公開鍵(1行 = 1鍵。秘密鍵は渡さないこと)。conf はシェルが読むので base64(改行なし)にする
        keys = Path(ssh_key_path).read_text().strip()
        if "PRIVATE KEY" in keys:
            raise ValueError("--ssh-key に秘密鍵が渡されています(公開鍵だけを渡してください)")
        conf += "RESCUE_AUTHORIZED_KEYS_B64=" + base64.b64encode((keys + "\n").encode()).decode() + "\n"
    if erase_p3:
        # p3(公式の録画データ領域)を消して Debian のルートにすることへの明示承認。無ければインストーラーは p3 を消さずに止まる
        conf += "ERASE_P3_CONFIRMED=1\n"
    if static_ip:
        conf += (f"STATIC_IP={static_ip}\n"
                 f"STATIC_MASK={static_mask}\n"
                 f"STATIC_GW={static_gw or ''}\n")
    new_dlm = stamp_dlm(raw["DLM"], conf)

    out_bytes = new_knl + raw["RFS"] + new_dlm
    Path(out).write_bytes(out_bytes)

    return {"base_url": base_url,
            "kernel": {"file": kernel_path, "size": len(kernel),
                       "sha256": kernel_sha.hex()},
            "rootimg": {"file": rootimg_path,
                        "size": Path(rootimg_path).stat().st_size,
                        "sha256": rootimg_sha},
            "bknl": ({"file": str(bknl_path), "size": Path(bknl_path).stat().st_size,
                      "sha256": bknl_sha} if bknl_sha else None),
            "stamped_package": out, "stamped_size": len(out_bytes),
            "stamped_sha256": sha256(out_bytes)}


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--in", dest="inp", required=True)
    ap.add_argument("--out", required=True)
    ap.add_argument("--base-url", required=True)
    ap.add_argument("--kernel", required=True, help="vmlinux.bin(ペイロード実物)")
    ap.add_argument("--rootimg", required=True, help="root12.img.gz(ペイロード実物)")
    ap.add_argument("--bknl", default=None, help="BKNL 救援セグメント(bknl.bin)。指定すればインストーラが BKNL へ書く")
    ap.add_argument("--erase-p3", action="store_true",
                    help="p3(公式の録画データ領域)を消して Debian のルートにすることを承認する(無いとインストーラーは p3 を消さずに止まる)")
    ap.add_argument("--ssh-key", default=None, help="救援モード用の公開鍵ファイル(authorized_keys 形式)。インストーラが sys1 の /nasne-rescue/authorized_keys へ置く")
    ap.add_argument("--static-ip")
    ap.add_argument("--static-mask", default="255.255.255.0")
    ap.add_argument("--static-gw")
    ap.add_argument("--static-server")
    ap.add_argument("--prefer-net", action="store_true")
    ap.add_argument("--payload-manifest", default=None)
    a = ap.parse_args()

    try:
        man = stamp_package(a.inp, a.out, a.base_url, a.kernel, a.rootimg,
                            static_ip=a.static_ip, static_mask=a.static_mask,
                            static_gw=a.static_gw, static_server=a.static_server,
                            prefer_net=a.prefer_net, bknl_path=a.bknl, ssh_key_path=a.ssh_key,
                            erase_p3=a.erase_p3)
    except ValueError as e:
        raise SystemExit(str(e))
    if a.payload_manifest:
        Path(a.payload_manifest).write_text(
            json.dumps(man, ensure_ascii=False, indent=2) + "\n")
    print(json.dumps(man, ensure_ascii=False, indent=2))
    return 0


if __name__ == "__main__":
    sys.exit(main())
