#!/usr/bin/env python3
"""リポジトリ内パス参照の検査(標準ライブラリだけ)。

`check_links.py` は Markdown のリンク `[text](path)` だけを調べる。ところが実際のリンク切れは、
それ以外の場所にもできる ― ソースのコメント・docstring・シェルスクリプト・YAML・バッククォートの中の
`docs/…` `scripts/…`。公開側へ開発側のソースを写したとき、公開側に無い文書(開発側だけの記録)を
指したまま残る、というのが典型。この検査は、そういう「リポジトリ直下からのパス」の実在を調べる。

対象: git で追跡している、UTF-8 で読めるすべてのファイル(巨大なもの・`gpl_src/` は除く)。
拾うもの: リポジトリ直下のディレクトリ名で始まるパス(`docs/…` `scripts/…` `packaging/…` など)。
  - 文字は ASCII の `A-Za-z0-9_./@+-` だけを続ける(日本語の句読点・括弧・コロンで終わる)。
  - `docs/11` のように番号だけで文書を指す略記は、`docs/11_*` があれば存在とみなす。
    `docs/xxx` のように拡張子 `.md` を省いた書き方も、`docs/xxx.md` があれば存在とみなす。
  - 直後が `* < { $ % [ ?` `…` のもの(glob・プレースホルダ)と、`...` を含むものは調べない。
存在とみなすもの: git で追跡しているファイル/ディレクトリ、または `.gitignore` 対象(ビルドで
できる出力・取得物。`newkernel/out/…` など)。手元にだけあって git に入っていないものは「切れ」
(読者の手元には無いため)。
リポジトリ直下の `.pathref-ignore` で、意図して許すものを指定できる(1 行 1 件:
`<ファイルの glob> <パスの正規表現> # 理由`。理由は必須。`check_links.py` の `.linkcheck-ignore` と同じ形式)。

使い方:
    python3 scripts/verify/check_path_refs.py             # カレントの git リポジトリ全体
    python3 scripts/verify/check_path_refs.py docs scripts/push   # 対象を絞る
終了コード: 0=切れなし / 1=切れあり / 2=使い方の誤り
"""
import argparse
import fnmatch
import os
import re
import subprocess
import sys

MAX_BYTES = 1_500_000
SKIP_PREFIXES = ("gpl_src/",)        # 取得した外部ソース(中のパスは我々のものではない)
PATTERN_FILES = {".gitignore", ".pathref-ignore", ".linkcheck-ignore"}   # パターンの一覧であって、参照ではない
PLACEHOLDER_NEXT = set("*<{$%[?…")   # 直後にあれば glob/プレースホルダとみなして調べない
PATH_CHARS = r"A-Za-z0-9_./@+\-"
# `docs/NN_title.md` `docs/claude/YYYY-MM-DD-x.md` `foo/xx` のような、書き方の見本(プレースホルダ)
PLACEHOLDER_COMP = re.compile(r"^(?:N+|NN[\w.\-]*|X{2,}[\w.\-]*|x{2,}[\w.\-]*|YYYY[\w.\-]*|yyyy[\w.\-]*)$")


def git(*args, cwd, inp=None):
    return subprocess.run(["git", *args], cwd=cwd, input=inp, capture_output=True, text=True, check=True).stdout


def load_rules(root):
    rules = []
    p = os.path.join(root, ".pathref-ignore")
    if not os.path.exists(p):
        return rules, None
    with open(p, encoding="utf-8") as f:
        for n, ln in enumerate(f, 1):
            ln = ln.rstrip("\n")
            if not ln.strip() or ln.lstrip().startswith("#"):
                continue
            body, _, why = ln.partition("#")
            parts = body.split(None, 1)
            if len(parts) != 2 or not why.strip():
                return None, f".pathref-ignore:{n}: 形式は `<glob> <正規表現> # 理由`(理由は必須)"
            rules.append((parts[0], re.compile(parts[1].strip())))
    return rules, None


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("paths", nargs="*", help="対象のファイル/ディレクトリ(省略時は全部)")
    ap.add_argument("--quiet", action="store_true", help="切れたものだけ出す")
    args = ap.parse_args()

    try:
        root = git("rev-parse", "--show-toplevel", cwd=os.getcwd()).strip()
    except Exception:
        print("git リポジトリの中で実行してください", file=sys.stderr)
        return 2
    tracked = set(git("ls-files", "-z", cwd=root).split("\0")) - {""}
    dirs = set()
    for t in tracked:
        d = os.path.dirname(t)
        while d:
            dirs.add(d)
            d = os.path.dirname(d)
    tops = sorted({t.split("/")[0] for t in tracked if "/" in t and not t.startswith(".")})
    if not tops:
        return 0
    pat = re.compile(r"(?<![\w/.~$@\-])((?:%s)/[%s]*)" % ("|".join(map(re.escape, tops)), PATH_CHARS))

    # `docs/11` のような番号だけの略記: 同じディレクトリに `11_*` / `11.*` があれば存在とみなす
    numbered = set()
    for t in tracked:
        m = re.match(r"^(.*?)(\d+)[_.]", os.path.basename(t))
        if m:
            numbered.add((os.path.dirname(t), m.group(2)))

    rules, err = load_rules(root)
    if err:
        print(err, file=sys.stderr)
        return 2

    targets = sorted(t for t in tracked
                     if not t.startswith(SKIP_PREFIXES) and os.path.basename(t) not in PATTERN_FILES)
    if args.paths:
        sel = [os.path.relpath(os.path.abspath(p), root) for p in args.paths]
        targets = [t for t in targets if any(t == s or t.startswith(s.rstrip("/") + "/") for s in sel)]

    found, nrefs, nfiles = [], 0, 0
    for rel in targets:
        full = os.path.join(root, rel)
        try:
            if not os.path.isfile(full) or os.path.getsize(full) > MAX_BYTES:
                continue
            with open(full, encoding="utf-8") as f:
                lines = f.read().splitlines()
        except (OSError, UnicodeDecodeError):
            continue
        nfiles += 1
        for i, ln in enumerate(lines, 1):
            for m in pat.finditer(ln):
                cand = m.group(1)
                if m.end() < len(ln) and ln[m.end()] in PLACEHOLDER_NEXT:
                    continue
                cand = cand.rstrip(".-")
                if not cand or "..." in cand or ".." in cand.split("/"):
                    continue
                if any(PLACEHOLDER_COMP.match(c) for c in cand.split("/")):
                    continue
                nrefs += 1
                d = cand.rstrip("/")
                if d in tracked or d in dirs:
                    continue
                parent, last = os.path.split(d)
                if last.isdigit() and (parent, last) in numbered:
                    continue
                if "." not in last and d + ".md" in tracked:
                    continue
                found.append((rel, i, d))

    # git に無いもの: .gitignore 対象(ビルド出力・取得物)は許す
    bad = []
    if found:
        uniq = sorted({d for _, _, d in found})
        # 存在しないパスには、ディレクトリ専用パターン(`out/`)が効かない。末尾 / 付きも渡す。
        # 該当なしのときは終了コード 1 になるので check=False で読む
        ask = uniq + [d + "/" for d in uniq]
        r = subprocess.run(["git", "check-ignore", "-z", "--stdin"], cwd=root, input="\0".join(ask) + "\0",
                           capture_output=True, text=True)
        ign = {x.rstrip("/") for x in r.stdout.split("\0") if x}
        for rel, i, d in found:
            if d in ign:
                continue
            if any(fnmatch.fnmatch(rel, g) and r.search(d) for g, r in rules):
                continue
            bad.append((rel, i, d))

    for rel, i, d in bad:
        print(f"{rel}:{i}: {d} — リポジトリに無いパスです(git に入っていない/名前が違う/開発側だけのパス)")
    if not args.quiet:
        print(f"確認: {nfiles} ファイル / {nrefs} 参照 / 切れ {len(bad)} 件", file=sys.stderr)
    return 1 if bad else 0


if __name__ == "__main__":
    sys.exit(main())
