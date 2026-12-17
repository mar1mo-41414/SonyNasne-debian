#!/usr/bin/env python3
"""完全自作 KRST(debian.dlm)の組立。

3セグメント(KNL=チェーンローダー / RFS=自前 miniroot / DLM=自前
インストーラ)を seg.py で生成して連結し、マニフェスト JSON を出す。

版数は組立時に指定する(配布形 3.00 / 自機テスト 3.80 級)。
日付文字列は --date で固定できる(再現ビルド用。既定は現在時刻 UTC)。

使い方:
  python3 build_krst.py --knl xcloader.knl.bin --rfs miniroot.cpio.gz \
      --dlm installer.tar.gz --vmajor 3 --vsub 80 \
      --out debian.dlm --manifest debian.dlm.manifest.json
"""
import argparse
import hashlib
import json
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import seg as segmod  # noqa: E402


def sha256(b: bytes) -> str:
    return hashlib.sha256(b).hexdigest()


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--knl", required=True, help="KNL ペイロード(xcloader.knl.bin)")
    ap.add_argument("--rfs", required=True, help="RFS 本体(miniroot の cpio.gz)")
    ap.add_argument("--dlm", required=True, help="DLM 本体(インストーラ rootfs の tar.gz)")
    ap.add_argument("--vmajor", type=int, required=True)
    ap.add_argument("--vsub", type=int, required=True)
    ap.add_argument("--date", default=None, help="日付文字列(ctime 形式)。既定は現在時刻")
    ap.add_argument("--out", required=True)
    ap.add_argument("--manifest", default=None)
    a = ap.parse_args()

    date = a.date or segmod.ctime_str()
    knl_payload = Path(a.knl).read_bytes()
    rfs_body = Path(a.rfs).read_bytes()
    dlm_body = Path(a.dlm).read_bytes()

    knl = segmod.build_knl_segment(knl_payload, a.vmajor, a.vsub, date)
    rfs = segmod.build_rfs_segment(rfs_body, a.vmajor, a.vsub, date)
    dlm = segmod.build_dlm_segment(dlm_body, a.vmajor, a.vsub, date)
    krst = knl + rfs + dlm
    Path(a.out).write_bytes(krst)

    manifest = {
        "file": str(a.out),
        "version": [a.vmajor, a.vsub],
        "version_display": f"{a.vmajor * 100 + a.vsub:04d}",
        "date": date,
        "total_size": len(krst),
        "total_sha256": sha256(krst),
        "segments": [
            {"kind": "KNL", "payload_file": a.knl, "payload_size": len(knl_payload),
             "payload_sha256": sha256(knl_payload), "segment_size": len(knl)},
            {"kind": "RFS", "payload_file": a.rfs, "payload_size": len(rfs_body),
             "payload_sha256": sha256(rfs_body), "segment_size": len(rfs)},
            {"kind": "DLM", "payload_file": a.dlm, "payload_size": len(dlm_body),
             "payload_sha256": sha256(dlm_body), "segment_size": len(dlm)},
        ],
    }
    text = json.dumps(manifest, ensure_ascii=False, indent=2)
    if a.manifest:
        Path(a.manifest).write_text(text + "\n")
    print(text)
    return 0


if __name__ == "__main__":
    sys.exit(main())
