#!/usr/bin/python3
"""mirakc がリンクする Rust のクレートと、そのライセンスの一覧を出す(標準ライブラリだけ)。

  rust-crate-licenses.py <cargo metadata の JSON> [--target <triple>]

`cargo metadata --format-version 1 --locked --filter-platform <triple>` の出力から、
ワークスペース外のクレート(依存)を、`名前 版 ライセンス式` の 1 行ずつで出す。
配布物 (/usr/share/doc/nasne-mirakc/licenses/rust-crates.txt) に入れる。
"""
import json
import sys

d = json.load(open(sys.argv[1], encoding="utf-8"))
members = set(d.get("workspace_members", []))
rows = sorted({(p["name"], p["version"], p.get("license") or "(ライセンス表記なし: " + str(p.get("license_file")) + ")")
               for p in d["packages"] if p["id"] not in members})
print("# mirakc がビルドに使う Rust のクレートと、そのライセンス(cargo metadata の license フィールド)")
print(f"# {len(rows)} クレート")
for n, v, l in rows:
    print(f"{n} {v}\t{l}")
