#!/usr/bin/env python3
"""Markdown のリンク切れ検査(標準ライブラリだけ)。

git で追跡している(インデックスにある)*.md を対象に、次を調べる。
  - 相対パスのリンク先が、追跡しているファイル/ディレクトリとして存在するか
    (手元にだけあって git に入っていないファイルは「切れ」とみなす。読者の手元には無いため)
  - `#アンカー` が、リンク先(または同じ文書)の見出しに存在するか(GitHub の見出し ID の規則)
  - `![画像](…)` も同様
  - 既定では http(s) の外部 URL は調べない。`--external` を付けたときだけ HEAD/GET で確認する。

コードブロック(``` と ~~~)・インラインコードの中は無視する。
リポジトリ直下の `.linkcheck-ignore` で、意図して許すリンクを指定できる(1 行 1 件:
`<ファイルの glob> <リンク先の正規表現> # 理由`。理由は必須)。例: 公開版と同じ内容を
置いてあって、公開側の番号でリンクしている文書。
リポジトリの外へ出る相対パス(`../../issues/new/choose` など、GitHub 上でだけ意味を持つもの)は、
`/issues` `/pulls` `/releases` `/actions` `/wiki` `/tree` `/blob` `/commits` `/discussions` `/security` `/compare`
へ向かうものだけを許す。

使い方:
    python3 scripts/verify/check_links.py              # カレントの git リポジトリ全体
    python3 scripts/verify/check_links.py docs README.md   # 対象を絞る(ファイル/ディレクトリ)
    python3 scripts/verify/check_links.py --external   # 外部 URL も確認(ネットワークが要る)
終了コード: 0=切れなし / 1=切れあり / 2=使い方の誤り
"""
import argparse
import fnmatch
import os
import re
import subprocess
import sys
import urllib.parse
import urllib.request

GITHUB_ROUTES = {"issues", "pulls", "pull", "releases", "actions", "wiki", "tree", "blob",
                 "commits", "commit", "discussions", "security", "compare", "labels",
                 "milestones", "projects", "tags", "network", "graphs", "pulse"}

FENCE_RE = re.compile(r"^\s{0,3}(```+|~~~+)")
INLINE_CODE_RE = re.compile(r"(`+)(?:(?!\1).)+?\1")
# [text](target "title")  /  ![alt](target)  — target は <...> でも可
LINK_RE = re.compile(r"!?\[(?:[^\[\]]|\[[^\]]*\])*\]\(\s*(<[^>]+>|[^)\s]+(?:\([^)]*\)[^)\s]*)*)(?:\s+\"[^\"]*\")?\s*\)")
REFDEF_RE = re.compile(r"^\s{0,3}\[[^\]]+\]:\s*(<[^>]+>|\S+)")
HTML_HREF_RE = re.compile(r"""<(?:a|img)\b[^>]*?\b(?:href|src)\s*=\s*["']([^"']+)["']""", re.I)
HEADING_RE = re.compile(r"^\s{0,3}(#{1,6})\s+(.*?)\s*#*\s*$")


def git(*args, cwd):
    return subprocess.run(["git", *args], cwd=cwd, capture_output=True, text=True, check=True).stdout


def slugify(text, seen):
    """GitHub の見出し ID: 小文字化、記号(ハイフンと空白以外)を除去、空白→'-'、重複は -1, -2。"""
    t = re.sub(r"!?\[([^\]]*)\]\([^)]*\)", r"\1", text)        # リンクは文字だけ残す
    t = re.sub(r"<[^>]+>", "", t)                                # HTML タグ
    t = t.replace("`", "").replace("*", "").replace("~", "")
    t = t.strip().lower()
    out = []
    for ch in t:
        if ch.isalnum() or ch in "-_":
            out.append(ch)
        elif ch.isspace():
            out.append("-")
        # それ以外の記号は落とす(日本語の句読点・括弧も落ちる)
    slug = "".join(out)
    n = seen.get(slug, 0)
    seen[slug] = n + 1
    return slug if n == 0 else f"{slug}-{n}"


def strip_code(lines, keep_inline=False):
    """コードブロック内を空行にして、行番号を保ったまま返す。インラインコードは空白に置換(keep_inline で残す。見出し用)。"""
    out, fence = [], None
    for ln in lines:
        m = FENCE_RE.match(ln)
        if fence:
            if m and m.group(1)[0] == fence[0] and len(m.group(1)) >= len(fence):
                fence = None
            out.append("")
            continue
        if m:
            fence = m.group(1)
            out.append("")
            continue
        out.append(ln if keep_inline else INLINE_CODE_RE.sub(lambda mm: " " * len(mm.group(0)), ln))
    return out


def headings_of(path, cache):
    if path in cache:
        return cache[path]
    ids, seen = set(), {}
    try:
        with open(path, encoding="utf-8") as f:
            lines = f.read().splitlines()
    except OSError:
        cache[path] = ids
        return ids
    for ln in strip_code(lines, keep_inline=True):
        m = HEADING_RE.match(ln)
        if m:
            ids.add(slugify(m.group(2), seen))
    # 明示のアンカー <a name="x"> / id="x"
    try:
        raw = "\n".join(lines)
        for m in re.finditer(r"""<[a-z]+\b[^>]*\b(?:name|id)\s*=\s*["']([^"']+)["']""", raw, re.I):
            ids.add(m.group(1))
    except Exception:
        pass
    cache[path] = ids
    return ids


def extract_links(path):
    with open(path, encoding="utf-8") as f:
        lines = f.read().splitlines()
    res = []
    for i, ln in enumerate(strip_code(lines), 1):
        for m in LINK_RE.finditer(ln):
            res.append((i, m.group(1).strip("<>")))
        m = REFDEF_RE.match(ln)
        if m:
            res.append((i, m.group(1).strip("<>")))
        for m in HTML_HREF_RE.finditer(ln):
            res.append((i, m.group(1)))
    return res


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("paths", nargs="*", help="対象のファイル/ディレクトリ(省略時は全部)")
    ap.add_argument("--external", action="store_true", help="http(s) の外部 URL も確認する")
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

    targets = [t for t in tracked if t.lower().endswith(".md")]
    if args.paths:
        sel = []
        for p in args.paths:
            rel = os.path.relpath(os.path.abspath(p), root)
            sel.append(rel)
        targets = [t for t in targets if any(t == s or t.startswith(s.rstrip("/") + "/") for s in sel)]
    targets = [t for t in sorted(targets) if os.path.exists(os.path.join(root, t))]

    cache, bad, nlinks, ext = {}, [], 0, {}
    for rel in targets:
        base = os.path.dirname(rel)
        for lineno, tgt in extract_links(os.path.join(root, rel)):
            nlinks += 1
            if re.match(r"^(mailto:|tel:|javascript:|data:)", tgt, re.I):
                continue
            if re.match(r"^[a-z][a-z0-9+.-]*://", tgt, re.I):
                if args.external and tgt.lower().startswith("http"):
                    ext.setdefault(tgt.split("#")[0], []).append((rel, lineno))
                continue
            if tgt.startswith("//"):
                continue
            path_part, _, frag = tgt.partition("#")
            path_part = urllib.parse.unquote(path_part.split("?")[0])
            frag = urllib.parse.unquote(frag)
            if path_part == "":
                dest = rel
            elif path_part.startswith("/"):
                dest = os.path.normpath(path_part.lstrip("/"))
            else:
                dest = os.path.normpath(os.path.join(base, path_part))
            if dest.startswith(".."):
                # リポジトリの外: GitHub 上の相対リンク(../../issues など)だけ許す
                parts = [p for p in dest.split("/") if p not in ("..", "")]
                if parts and parts[0] in GITHUB_ROUTES:
                    continue
                bad.append((rel, lineno, tgt, "リポジトリの外を指している"))
                continue
            dest = dest.rstrip("/")
            is_dir = dest in dirs or dest == "" or dest == "."
            if dest not in tracked and not is_dir:
                bad.append((rel, lineno, tgt, "リンク先が(git に)ありません"))
                continue
            if frag and dest.lower().endswith(".md") and dest in tracked:
                if frag not in headings_of(os.path.join(root, dest), cache):
                    bad.append((rel, lineno, tgt, f"見出し(アンカー)がありません: #{frag}"))

    if args.external:
        for url, where in sorted(ext.items()):
            ok = False
            for method in ("HEAD", "GET"):
                try:
                    req = urllib.request.Request(url, method=method, headers={"User-Agent": "link-check"})
                    with urllib.request.urlopen(req, timeout=15) as r:
                        ok = r.status < 400
                except Exception:
                    ok = False
                if ok:
                    break
            if not ok:
                for rel, lineno in where:
                    bad.append((rel, lineno, url, "外部 URL に届きません"))

    rules = []
    ign = os.path.join(root, ".linkcheck-ignore")
    if os.path.exists(ign):
        with open(ign, encoding="utf-8") as f:
            for n, ln in enumerate(f, 1):
                ln = ln.rstrip("\n")
                if not ln.strip() or ln.lstrip().startswith("#"):
                    continue
                body, sep, why = ln.partition("#")
                parts = body.split(None, 1)
                if len(parts) != 2 or not why.strip():
                    print(f".linkcheck-ignore:{n}: 形式は `<glob> <正規表現> # 理由`(理由は必須)", file=sys.stderr)
                    return 2
                rules.append((parts[0], re.compile(parts[1].strip())))
    if rules:
        bad = [b for b in bad if not any(fnmatch.fnmatch(b[0], g) and r.search(b[2]) for g, r in rules)]

    for rel, lineno, tgt, why in bad:
        print(f"{rel}:{lineno}: {tgt} — {why}")
    if not args.quiet:
        print(f"確認: {len(targets)} ファイル / {nlinks} リンク / 切れ {len(bad)} 件", file=sys.stderr)
    return 1 if bad else 0


if __name__ == "__main__":
    sys.exit(main())
