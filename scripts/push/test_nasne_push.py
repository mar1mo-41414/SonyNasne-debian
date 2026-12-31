#!/usr/bin/env python3
"""
test_nasne_push.py — nasne_push.py のオフラインテスト (実機には一切触れない)

内容:
  1. inspect: 公式 KRST (版 0260) と自作 KRST (版 0368)、単体 .dlm (版 0368) の
     セグメント解析・CRC 検証・版算出
  2. モック webapi (localhost) に対する push の通し:
     a. 正常系: トークン検証つきで受付 → 進捗遷移 → 版が上がって成功判定、
        かつモックが配信 URL から実ファイルを取得できること
     b. 却下系: 進捗が reason 8 で終了 → 終了コード 4
     c. 版ゲート事前チェック: 現行版 >= 対象版 → 送信せず終了コード 3 (POST が来ないこと)
     d. --yes 無し: ドライランで POST が来ないこと
     e. 終端サンプル取り逃し系: 進捗が 97% の次に送信前と同一の残留値へ戻り、
        status=0 / 100% を観測できないが、版表示は対象版へ到達 → 成功判定
  3. TFTP サーバー単体: ローダー (chainloader/netboot.c) と同じ契約の
     最小クライアント (RRQ octet・オプションなし・TID 学習) で取得し、
     512 の倍数サイズ (0 バイト最終ブロック) と未知ファイル (ERROR) も確認
  4. ペイロード HTTP サーバー: 全体 GET / HEAD / Range (wget -c 相当) / 404
  5. スタンプ往復 (fromscratch/stamp.py の stamp_package): seg.py で組んだ
     最小 KRST へ刻み、設定ブロックと payload.conf の読戻し、RFS 不変、
     inspect 通過を確認 (実パッケージ不要の自己完結テスト)
  6. push --stamp 統合 (モック): モックが受け取るのがスタンプ済みコピーで
     あること (設定ブロックにベース URL が入っていること) を確認
  7. serve モード疎通: 製品経路 (サブプロセス) を起動し、TFTP 取得と
     HTTP Range 取得が実ファイルと一致すること

使い方: python3 test_nasne_push.py [repo_root]
  repo_root 既定は このファイルの 2 つ上 (scripts/push/ の親の親 = リポ直下)。
  実ファイル (公式の KRST3101_0260_SECURE.dlm 等(各自で用意)) が要る。
"""
import hashlib
import http.server
import json
import subprocess
import sys
import threading
import urllib.request
from pathlib import Path

HERE = Path(__file__).resolve()
REPO = Path(sys.argv[1]).resolve() if len(sys.argv) > 1 else HERE.parent.parent.parent
TOOL = HERE.parent / "nasne_push.py"

KRST_OFFICIAL = REPO / "SampleData/OFW/KRST3101_0260_SECURE.dlm"  # 公式 dlm は配布しない。各自このパスへ置く
KRST_CUSTOM = REPO / "build_stage1/ioshim_v368_krst.dlm"
DLM_CUSTOM = REPO / "build_stage1/ioshim_v368_00550066.dlm"

PASS = 0
FAIL = 0


def check(name, cond, extra=""):
    global PASS, FAIL
    if cond:
        PASS += 1
        print(f"  PASS {name}")
    else:
        FAIL += 1
        print(f"  FAIL {name} {extra}")


def run_tool(*argv, timeout=120):
    return subprocess.run(
        [sys.executable, str(TOOL), *argv],
        capture_output=True, text=True, timeout=timeout,
    )


# ---------------------------------------------------------------- モック webapi

class MockState:
    def __init__(self, current_version="0260", mode="success", pre_progress=None,
                 target="0368"):
        self.current = current_version
        self.target = target        # 適用成功後に遷移する版表示
        self.mode = mode            # success / reject / missed_terminal
        self.posts = []             # 受けた POST (path, token, body)
        self.poll_count = 0
        self.downloaded = None      # fileURL から取得した内容の sha256
        self.pre_progress = pre_progress or {
            "errorcode": 0, "status": 0, "completePercent": 100, "reason": 0,
        }
        self.last_progress = None   # 最後に返した updateProgressGet


class MockHandler(http.server.BaseHTTPRequestHandler):
    state: MockState = None

    def log_message(self, *a):
        pass

    def _json(self, obj):
        body = json.dumps(obj).encode()
        self.send_response(200)
        self.send_header("Content-Type", "application/json")
        self.send_header("Content-Length", str(len(body)))
        self.end_headers()
        self.wfile.write(body)

    def do_GET(self):
        st = self.state
        if self.path == "/status/networkIfInfoGet":
            self._json({"errorcode": 0, "macAddr": "00:25:dc:58:da:f0"})
        elif self.path == "/status/softwareVersionGet":
            self._json({"errorcode": 0, "softwareVersion": st.current,
                        "backdatedVersion": "0000"})
        elif self.path == "/config/updateProgressGet":
            if not st.posts:
                st.last_progress = dict(st.pre_progress)
                self._json(st.last_progress)
                return
            st.poll_count += 1
            if st.mode == "reject":
                seq = [
                    {"errorcode": 0, "status": 2, "completePercent": 40, "reason": 0},
                    {"errorcode": 0, "status": 1, "completePercent": 100, "reason": 8},
                ]
                prog = seq[min(st.poll_count - 1, len(seq) - 1)]
            elif st.mode == "missed_terminal":
                # v3.69 の実機事例: 97% の直後に再起動し、終端サンプル
                # (status=0 / 100%) を返さないまま、送信前と同一の残留値
                # (status=1 / 0% / reason=9) に戻る。ただし再起動後の
                # 版表示は対象版へ到達している。
                if st.poll_count == 1:
                    prog = {"errorcode": 0, "status": 2, "completePercent": 0, "reason": 0}
                elif st.poll_count == 2:
                    prog = {"errorcode": 0, "status": 2, "completePercent": 97, "reason": 0}
                else:
                    st.current = st.target
                    prog = dict(st.pre_progress)
            else:
                seq = [
                    {"errorcode": 0, "status": 2, "completePercent": 40, "reason": 0},
                    {"errorcode": 0, "status": 2, "completePercent": 80, "reason": 0},
                    {"errorcode": 0, "status": 0, "completePercent": 100, "reason": 0},
                ]
                prog = seq[min(st.poll_count - 1, len(seq) - 1)]
                if prog["status"] == 0:
                    st.current = st.target
            st.last_progress = dict(prog)
            self._json(prog)
        else:
            self.send_error(404)

    def do_POST(self):
        st = self.state
        length = int(self.headers.get("Content-Length", "0"))
        body = self.rfile.read(length).decode()
        st.posts.append((self.path, self.headers.get("X-DTVToken"), body))
        # fileURL を実際に取りに行く (機体の取得段の模擬)
        params = urllib.parse.parse_qs(body)
        url = params["fileURL"][0]
        try:
            with urllib.request.urlopen(url, timeout=10) as resp:
                st.downloaded = hashlib.sha256(resp.read()).hexdigest()
        except Exception as e:
            st.downloaded = f"ERROR {e}"
        self._json({"errorcode": 0})


import urllib.parse  # noqa: E402  (MockHandler より後で使う分)


def start_mock(state):
    handler = type("H", (MockHandler,), {"state": state})
    httpd = http.server.ThreadingHTTPServer(("127.0.0.1", 0), handler)
    threading.Thread(target=httpd.serve_forever, daemon=True).start()
    return httpd, httpd.server_address[1]


def expected_token(pin, path, body):
    import base64
    digest = hashlib.sha1((pin + path + body[:256]).encode()).digest()
    return base64.b64encode(digest).decode()


def free_port():
    import socket
    s = socket.socket()
    s.bind(("127.0.0.1", 0))
    p = s.getsockname()[1]
    s.close()
    return p


def free_udp_port():
    import socket
    s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    s.bind(("127.0.0.1", 0))
    p = s.getsockname()[1]
    s.close()
    return p


def load_module(name, path):
    import importlib.util
    spec = importlib.util.spec_from_file_location(name, path)
    mod = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(mod)
    return mod


def pattern(n, seed=0):
    """決定的なテスト用バイト列。"""
    return bytes(((i * 31 + seed * 17 + 7) & 0xFF) for i in range(n))


def tftp_get(port, name, timeout=10.0):
    """チェーンローダー (netboot.c) と同じ契約の最小 TFTP クライアント。

    RRQ は "octet" のみ (オプション交渉なし)、サーバーの TID (応答元
    ポート) を学習してそのポートだけを相手にし、ブロックごとに ACK を
    返して 512 未満のブロックで終了する。
    """
    import socket
    s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    s.bind(("127.0.0.1", 0))
    s.settimeout(timeout)
    try:
        s.sendto(b"\x00\x01" + name.encode() + b"\x00octet\x00",
                 ("127.0.0.1", port))
        tid = None
        out = bytearray()
        expect = 1
        while True:
            data, addr = s.recvfrom(2048)
            if tid is None:
                tid = addr
            if addr != tid or len(data) < 4:
                continue
            op = (data[0] << 8) | data[1]
            if op == 5:
                code = (data[2] << 8) | data[3]
                raise RuntimeError(f"TFTP ERROR code={code} {data[4:]!r}")
            if op != 3:
                continue
            blk = (data[2] << 8) | data[3]
            if blk == expect:
                out += data[4:]
                s.sendto(b"\x00\x04" + data[2:4], tid)
                expect += 1
                if len(data) - 4 < 512:
                    return bytes(out)
            elif blk == expect - 1:
                s.sendto(b"\x00\x04" + data[2:4], tid)
    finally:
        s.close()


def build_tiny_krst(workdir):
    """seg.py で最小の自作 KRST (3.80) とペイロードを組む。

    KNL ペイロードは設定ブロック (NSNCNFG1 + ゼロ) を1つ含むダミー、
    RFS は TRAILER だけの newc cpio、DLM は payload.conf 入りの tar.gz。
    戻り値: (pkg, kernel, rootimg, rfs_segment_bytes)
    """
    import gzip as gzmod
    import io
    import tarfile
    seg = load_module("seg", REPO / "scripts" / "fromscratch" / "seg.py")
    date = seg.ctime_str(1762900000)
    payload = bytearray(8192)
    payload[100:108] = b"NSNCNFG1"
    knl = seg.build_knl_segment(bytes(payload), 3, 80, date)
    fields = [0, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0, 11, 0]
    cpio = b"070701" + b"".join(b"%08x" % v for v in fields) \
        + b"TRAILER!!!\x00"
    cpio += b"\x00" * ((4 - len(cpio) % 4) % 4)
    rfs = seg.build_rfs_segment(gzmod.compress(cpio, mtime=0), 3, 80, date)
    buf = io.BytesIO()
    with gzmod.GzipFile(fileobj=buf, mode="wb", mtime=0) as gz:
        with tarfile.open(fileobj=gz, mode="w") as tf:
            conf = b"BASE_URL=\nROOTIMG_SHA256=\nKERNEL_SHA256=\n"
            ti = tarfile.TarInfo("etc/nasne-payload.conf")
            ti.size, ti.mtime = len(conf), 0
            tf.addfile(ti, io.BytesIO(conf))
    dlm = seg.build_dlm_segment(buf.getvalue(), 3, 80, date)
    pkg = workdir / "tiny-3.80.dlm"
    pkg.write_bytes(knl + rfs + dlm)
    kernel = workdir / "vmlinux.bin"
    kernel.write_bytes(pattern(100000))
    rootimg = workdir / "root12.img.gz"
    rootimg.write_bytes(pattern(50000, seed=3))
    return pkg, kernel, rootimg, rfs


def read_cfg_block(pkg_bytes):
    """パッケージの KNL 設定ブロックを (flags, url, kernel_size, kernel_sha) で返す。"""
    import struct
    seg = load_module("seg", REPO / "scripts" / "fromscratch" / "seg.py")
    dc = load_module("dlm_crypto", REPO / "scripts" / "dlm_crypto.py")
    import tempfile
    with tempfile.NamedTemporaryFile(suffix=".dlm", delete=False) as tf:
        tf.write(pkg_bytes)
        tmp = tf.name
    try:
        segs = dc.parse_segments(tmp)
    finally:
        Path(tmp).unlink()
    raw = {}
    data = pkg_bytes
    for (off, magic, size, _flag, _date) in segs:
        raw[magic] = data[off:off + size]
    info = seg.parse_own_segment(raw["KNL"])
    payload = info["payload"]
    at = payload.find(b"NSNCNFG1")
    blk = payload[at:at + 256]
    url_len = struct.unpack(">H", blk[10:12])[0]
    return {
        "flags": blk[9],
        "url": blk[12:12 + url_len].decode(),
        "kernel_size": struct.unpack(">I", blk[76:80])[0],
        "kernel_sha": blk[80:112],
        "rfs": raw["RFS"],
        "dlm_payload": seg.parse_own_segment(raw["DLM"])["payload"],
    }


# ---------------------------------------------------------------- テスト本体

def main():
    print(f"repo: {REPO}")
    print("== 1. inspect ==")
    for path, want_ver, want_nseg in (
        (KRST_OFFICIAL, "0260", 3),
        (KRST_CUSTOM, "0368", 3),
        (DLM_CUSTOM, "0368", 1),
    ):
        if not path.exists():
            check(f"inspect {path.name}", False, "(ファイルが無いため検証不能)")
            continue
        r = run_tool("inspect", str(path))
        ok = (r.returncode == 0 and f"版表示 (DLM セグメント基準): {want_ver}" in r.stdout
              and "検査結果: OK" in r.stdout and r.stdout.count("CRC=OK") >= want_nseg)
        check(f"inspect {path.name} -> {want_ver}", ok,
              f"rc={r.returncode}\n{r.stdout}\n{r.stderr}")

    print("== 2a. push 正常系 (モック) ==")
    st = MockState(current_version="0260", mode="success")
    httpd, api_port = start_mock(st)
    serve_port = free_port()
    try:
        r = run_tool("push", str(KRST_CUSTOM), "--host", "127.0.0.1",
                     "--api-port", str(api_port), "--serve-ip", "127.0.0.1",
                     "--serve-port", str(serve_port), "--poll-interval", "0.2",
                     "--timeout", "60", "--yes", timeout=120)
        check("終了コード 0", r.returncode == 0, f"rc={r.returncode}\n{r.stdout}\n{r.stderr}")
        check("成功判定の表示", "結果: 成功" in r.stdout)
        check("POST が 1 回", len(st.posts) == 1, f"posts={len(st.posts)}")
        if st.posts:
            path, token, body = st.posts[0]
            check("POST 先", path == "/config/updateFileDownload")
            check("X-DTVToken が式どおり", token == expected_token("58daf0", path, body),
                  f"token={token}")
            check("body に forcedUpdate=1", "forcedUpdate=1" in body)
        want_sha = hashlib.sha256(KRST_CUSTOM.read_bytes()).hexdigest()
        check("配信ファイルを取得できた", st.downloaded == want_sha, f"got={st.downloaded}")
    finally:
        httpd.shutdown()

    print("== 2b. push 却下系 (reason 8) ==")
    st = MockState(current_version="0260", mode="reject")
    httpd, api_port = start_mock(st)
    try:
        r = run_tool("push", str(KRST_CUSTOM), "--host", "127.0.0.1",
                     "--api-port", str(api_port), "--serve-ip", "127.0.0.1",
                     "--serve-port", str(free_port()), "--poll-interval", "0.2",
                     "--timeout", "60", "--yes", timeout=120)
        check("終了コード 4", r.returncode == 4, f"rc={r.returncode}\n{r.stdout}")
        check("版ゲートの説明つき", "版ゲート" in r.stdout)
    finally:
        httpd.shutdown()

    print("== 2c. 版ゲート事前チェック (現行 0368 に 0368 を投げる) ==")
    st = MockState(current_version="0368", mode="success")
    httpd, api_port = start_mock(st)
    try:
        r = run_tool("push", str(KRST_CUSTOM), "--host", "127.0.0.1",
                     "--api-port", str(api_port), "--serve-ip", "127.0.0.1",
                     "--serve-port", str(free_port()), "--poll-interval", "0.2",
                     "--yes", timeout=60)
        check("終了コード 3", r.returncode == 3, f"rc={r.returncode}\n{r.stdout}")
        check("POST していない", len(st.posts) == 0)
    finally:
        httpd.shutdown()

    print("== 2d. --yes 無しはドライラン ==")
    st = MockState(current_version="0260", mode="success")
    httpd, api_port = start_mock(st)
    try:
        r = run_tool("push", str(KRST_CUSTOM), "--host", "127.0.0.1",
                     "--api-port", str(api_port), "--serve-ip", "127.0.0.1",
                     "--serve-port", str(free_port()), "--poll-interval", "0.2",
                     timeout=60)
        check("終了コード 0", r.returncode == 0, f"rc={r.returncode}\n{r.stdout}")
        check("ドライラン表示", "ドライラン" in r.stdout)
        check("POST していない", len(st.posts) == 0)
    finally:
        httpd.shutdown()

    print("== 2f. DLM 単体は送信しない ==")
    st = MockState(current_version="0260", mode="success")
    httpd, api_port = start_mock(st)
    try:
        r = run_tool("push", str(DLM_CUSTOM), "--host", "127.0.0.1",
                     "--api-port", str(api_port), "--serve-ip", "127.0.0.1",
                     "--serve-port", str(free_port()), "--yes", timeout=60)
        check("終了コード 2", r.returncode == 2, f"rc={r.returncode}\n{r.stdout}\n{r.stderr}")
        check("種類の表示", "DLM 単体" in r.stdout and "送信しません" in r.stderr)
        check("POST していない", len(st.posts) == 0)
    finally:
        httpd.shutdown()

    print("== 2e. 終端サンプル取り逃し (残留値が送信前と同一でも版到達で成功) ==")
    pre_progress = {"errorcode": 0, "status": 1, "completePercent": 0, "reason": 9}
    st = MockState(current_version="0366", mode="missed_terminal",
                   pre_progress=pre_progress)
    httpd, api_port = start_mock(st)
    try:
        r = run_tool("push", str(KRST_CUSTOM), "--host", "127.0.0.1",
                     "--api-port", str(api_port), "--serve-ip", "127.0.0.1",
                     "--serve-port", str(free_port()), "--poll-interval", "0.2",
                     "--timeout", "15", "--yes", timeout=60)
        check("終了コード 0", r.returncode == 0, f"rc={r.returncode}\n{r.stdout}\n{r.stderr}")
        check("成功判定の表示", "結果: 成功" in r.stdout)
        check("版表示を終端証拠にした", "version evidence: current=0368" in r.stdout,
              f"\n{r.stdout}")
        check("最後の進捗は送信前と同一の残留値", st.last_progress == pre_progress,
              f"last={st.last_progress}")
    finally:
        httpd.shutdown()

    print("== 3. TFTP サーバー単体 (ローダー契約のクライアントで取得) ==")
    import tempfile
    npush = load_module("nasne_push", TOOL)
    with tempfile.TemporaryDirectory() as td:
        td = Path(td)
        f_big = td / "vmlinux.bin"
        f_big.write_bytes(pattern(200000))
        f_exact = td / "exact.bin"
        f_exact.write_bytes(pattern(1536, seed=1))   # 512 の倍数
        f_empty = td / "empty.bin"
        f_empty.write_bytes(b"")
        files = {p.name: p for p in (f_big, f_exact, f_empty)}
        port = free_udp_port()
        server = npush.TftpServer(files, bind_ip="127.0.0.1", port=port,
                                  timeout=2.0, retries=3)
        server.start()
        try:
            got = tftp_get(port, "vmlinux.bin")
            check("TFTP 200000 バイト取得が一致", got == f_big.read_bytes())
            got = tftp_get(port, "exact.bin")
            check("TFTP 512 倍数 (0 バイト最終ブロック) が一致",
                  got == f_exact.read_bytes())
            got = tftp_get(port, "empty.bin")
            check("TFTP 0 バイトファイル", got == b"")
            try:
                tftp_get(port, "no-such.bin", timeout=5.0)
                err_ok = False
            except RuntimeError as e:
                err_ok = "code=1" in str(e)
            check("TFTP 未知ファイルは ERROR code 1", err_ok)
            check("TFTP 完了カウント 3", server.state["completed"] == 3,
                  f"state={server.state}")
        finally:
            server.stop()

    print("== 4. ペイロード HTTP サーバー (Range 対応) ==")
    with tempfile.TemporaryDirectory() as td:
        td = Path(td)
        content = pattern(50000, seed=3)
        f_root = td / "root12.img.gz"
        f_root.write_bytes(content)
        f_kern = td / "vmlinux.bin"
        f_kern.write_bytes(pattern(100000))
        httpd, _th, counts = npush.start_payload_server(
            {"root12.img.gz": f_root, "vmlinux.bin": f_kern}, "127.0.0.1", 0)
        port = httpd.server_address[1]
        base_url = f"http://127.0.0.1:{port}"
        try:
            with urllib.request.urlopen(base_url + "/root12.img.gz",
                                        timeout=10) as resp:
                check("HTTP 全体 GET が一致", resp.read() == content)
            req = urllib.request.Request(base_url + "/root12.img.gz",
                                         method="HEAD")
            with urllib.request.urlopen(req, timeout=10) as resp:
                check("HTTP HEAD の Content-Length",
                      resp.headers.get("Content-Length") == "50000")
            req = urllib.request.Request(
                base_url + "/root12.img.gz",
                headers={"Range": "bytes=100-199"})
            with urllib.request.urlopen(req, timeout=10) as resp:
                body = resp.read()
                check("HTTP Range 206 で該当範囲",
                      resp.status == 206 and body == content[100:200]
                      and resp.headers.get("Content-Range")
                      == "bytes 100-199/50000",
                      f"status={resp.status}")
            req = urllib.request.Request(
                base_url + "/root12.img.gz", headers={"Range": "bytes=49900-"})
            with urllib.request.urlopen(req, timeout=10) as resp:
                check("HTTP Range 再開 (wget -c 相当)",
                      resp.read() == content[49900:])
            try:
                urllib.request.urlopen(base_url + "/no-such", timeout=10)
                nf = False
            except urllib.error.HTTPError as e:
                nf = e.code == 404
            check("HTTP 未知ファイルは 404", nf)
            check("HTTP 完了カウント (全体1 + Range2)",
                  counts["root12.img.gz"] == 3, f"counts={counts}")
        finally:
            httpd.shutdown()

    print("== 5. スタンプ往復 (stamp_package、自己完結) ==")
    import io
    import tarfile
    stamp = load_module("nasne_stamp",
                        REPO / "scripts" / "fromscratch" / "stamp.py")
    with tempfile.TemporaryDirectory() as td:
        td = Path(td)
        pkg, kernel, rootimg, rfs_seg = build_tiny_krst(td)
        out = td / "stamped.dlm"
        base = "http://192.0.2.5:18081/"
        man = stamp.stamp_package(pkg, out, base, kernel, rootimg)
        r = run_tool("inspect", str(out))
        check("スタンプ済みが inspect OK", r.returncode == 0
              and "検査結果: OK" in r.stdout, f"rc={r.returncode}\n{r.stdout}")
        cfg = read_cfg_block(out.read_bytes())
        check("設定ブロックの URL", cfg["url"] == base, f"url={cfg['url']}")
        check("設定ブロックのカーネルサイズ", cfg["kernel_size"] == 100000)
        check("設定ブロックのカーネル SHA-256",
              cfg["kernel_sha"] == hashlib.sha256(kernel.read_bytes()).digest())
        check("設定ブロックのフラグ (カーネルハッシュあり)",
              cfg["flags"] & 0x04 != 0, f"flags={cfg['flags']}")
        tf = tarfile.open(fileobj=io.BytesIO(cfg["dlm_payload"]), mode="r:gz")
        conf = tf.extractfile("etc/nasne-payload.conf").read().decode()
        check("payload.conf の BASE_URL", f"BASE_URL={base}" in conf)
        check("payload.conf の ROOTIMG_SHA256",
              f"ROOTIMG_SHA256={hashlib.sha256(rootimg.read_bytes()).hexdigest()}"
              in conf)
        check("payload.conf の KERNEL_SHA256",
              f"KERNEL_SHA256={hashlib.sha256(kernel.read_bytes()).hexdigest()}"
              in conf)
        check("RFS スライスはバイト不変", cfg["rfs"] == rfs_seg)
        check("マニフェストのハッシュ一致",
              man["stamped_sha256"]
              == hashlib.sha256(out.read_bytes()).hexdigest())

    print("== 6. push --stamp 統合 (モック、スタンプ済みが届くこと) ==")
    with tempfile.TemporaryDirectory() as td:
        td = Path(td)
        pkg, kernel, rootimg, _rfs = build_tiny_krst(td)
        payload_dir = td / "payload"
        payload_dir.mkdir()
        (payload_dir / "vmlinux.bin").write_bytes(kernel.read_bytes())
        (payload_dir / "root12.img.gz").write_bytes(rootimg.read_bytes())
        payload_port = free_port()
        st = MockState(current_version="0260", mode="success", target="0380")
        httpd, api_port = start_mock(st)
        try:
            # 消去の承認(--erase-recordings)が無ければ、スタンプも push もせずに拒否する
            r0 = run_tool("push", str(pkg), "--host", "127.0.0.1",
                          "--api-port", str(api_port), "--serve-ip", "127.0.0.1",
                          "--serve-port", str(free_port()),
                          "--stamp", "--payload-dir", str(payload_dir),
                          "--payload-port", str(free_port()),
                          "--tftp-port", str(free_udp_port()),
                          "--poll-interval", "0.2", "--timeout", "10", "--yes",
                          timeout=60)
            check("--erase-recordings なしは拒否 (rc!=0、警告文、何も届かない)",
                  r0.returncode != 0 and "--erase-recordings" in r0.stderr and st.downloaded is None,
                  f"rc={r0.returncode}\n{r0.stderr}")
            # TFTP を起動できないときは、更新を送信する前に中止する(送信すると機体は更新を適用し、
            # ローダーがカーネルを取れずに待ち続ける。2026-12-18 の最終通しで実際に起きた)
            import socket as _socket
            busy = _socket.socket(_socket.AF_INET, _socket.SOCK_DGRAM)
            busy.bind(("0.0.0.0", 0))
            busy_port = busy.getsockname()[1]
            try:
                rt = run_tool("push", str(pkg), "--host", "127.0.0.1",
                              "--api-port", str(api_port), "--serve-ip", "127.0.0.1",
                              "--serve-port", str(free_port()),
                              "--stamp", "--erase-recordings", "--payload-dir", str(payload_dir),
                              "--payload-port", str(free_port()),
                              "--tftp-port", str(busy_port),
                              "--poll-interval", "0.2", "--timeout", "10", "--yes",
                              timeout=60)
            finally:
                busy.close()
            check("TFTP を起動できないときは送信せずに中止 (rc!=0、警告文、何も届かない)",
                  rt.returncode != 0 and "TFTP を起動できませんでした" in rt.stderr and st.downloaded is None,
                  f"rc={rt.returncode}\n{rt.stderr}")
            r = run_tool("push", str(pkg), "--host", "127.0.0.1",
                         "--api-port", str(api_port), "--serve-ip", "127.0.0.1",
                         "--serve-port", str(free_port()),
                         "--stamp", "--erase-recordings", "--payload-dir", str(payload_dir),
                         "--payload-port", str(payload_port),
                         "--tftp-port", str(free_udp_port()),
                         "--poll-interval", "0.2", "--timeout", "60", "--yes",
                         timeout=120)
            check("終了コード 0", r.returncode == 0,
                  f"rc={r.returncode}\n{r.stdout}\n{r.stderr}")
            check("スタンプ表示あり", "スタンプ (push 時)" in r.stdout)
            orig_sha = hashlib.sha256(pkg.read_bytes()).hexdigest()
            check("届いたのは元のファイルではない (スタンプ済み)",
                  st.downloaded is not None and st.downloaded != orig_sha,
                  f"downloaded={st.downloaded}")
            # モックはハッシュしか残さないため、同じ条件でスタンプし直して
            # ハッシュが一致することで「スタンプ済みコピーが届いた」とみる
            out2 = td / "restamped.dlm"
            stamp.stamp_package(
                pkg, out2, f"http://127.0.0.1:{payload_port}/",
                payload_dir / "vmlinux.bin", payload_dir / "root12.img.gz", erase_p3=True)
            check("届いたハッシュ = 同条件スタンプのハッシュ",
                  st.downloaded
                  == hashlib.sha256(out2.read_bytes()).hexdigest(),
                  f"downloaded={st.downloaded}")
        finally:
            httpd.shutdown()

    print("== 7. serve モード疎通 (製品経路のサブプロセス) ==")
    import tempfile
    import time as _time
    with tempfile.TemporaryDirectory() as td:
        td = Path(td)
        pdir = td / "payload"
        pdir.mkdir()
        kern_bytes = pattern(150000, seed=5)
        root_bytes = pattern(60000, seed=6)
        (pdir / "vmlinux.bin").write_bytes(kern_bytes)
        (pdir / "root12.img.gz").write_bytes(root_bytes)
        http_port = free_port()
        tftp_port = free_udp_port()
        proc = subprocess.Popen(
            [sys.executable, str(TOOL), "serve", "--payload-dir", str(pdir),
             "--bind", "127.0.0.1", "--port", str(http_port),
             "--tftp-port", str(tftp_port)],
            stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
        try:
            ready = False
            for _ in range(50):
                if proc.poll() is not None:
                    break
                try:
                    req = urllib.request.Request(
                        f"http://127.0.0.1:{http_port}/vmlinux.bin",
                        method="HEAD")
                    with urllib.request.urlopen(req, timeout=2) as resp:
                        ready = resp.status == 200
                    if ready:
                        break
                except Exception:
                    _time.sleep(0.2)
            check("serve 起動 (HTTP HEAD 応答)", ready)
            got = tftp_get(tftp_port, "vmlinux.bin")
            check("serve TFTP で vmlinux.bin が一致", got == kern_bytes)
            req = urllib.request.Request(
                f"http://127.0.0.1:{http_port}/root12.img.gz",
                headers={"Range": "bytes=1000-1999"})
            with urllib.request.urlopen(req, timeout=10) as resp:
                check("serve HTTP Range が一致",
                      resp.status == 206
                      and resp.read() == root_bytes[1000:2000])
        finally:
            proc.terminate()
            try:
                proc.wait(timeout=10)
            except subprocess.TimeoutExpired:
                proc.kill()

    print(f"== 結果: {PASS} PASS / {FAIL} FAIL ==")
    return 1 if FAIL else 0


if __name__ == "__main__":
    raise SystemExit(main())
