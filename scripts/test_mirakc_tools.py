#!/usr/bin/env python3
"""nasne-mirakc-config と nasne-mirakc-recordings の試験(PC で動く)。  python3 scripts/test_mirakc_tools.py"""
import http.server
import importlib.machinery
import importlib.util
import json
import os
import subprocess
import sys
import tempfile
import threading
import unittest
import urllib.error
import urllib.request

DEB = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "packaging", "nasne-mirakc", "debian")
sys.dont_write_bytecode = True


def load(name):
    loader = importlib.machinery.SourceFileLoader(name.replace("-", "_"), os.path.join(DEB, name))
    mod = importlib.util.module_from_spec(importlib.util.spec_from_loader(loader.name, loader))
    loader.exec_module(mod)
    return mod


cfg = load("nasne-mirakc-config")
rec = load("nasne-mirakc-recordings")
EIT = os.path.join(DEB, "nasne-mirakc-eit")

# mirakc-arib の代わり: 入力の JSON 行をそのまま出し、"end" の行で先に終了する(集め終わった状態)。
FAKE = """#!/usr/bin/env python3
import sys
with open(__file__ + ".log", "a") as f:
    f.write(" ".join(sys.argv[1:]) + "\\n")
for line in sys.stdin:
    if line == "end\\n":
        break
    sys.stdout.write(line)
    sys.stdout.flush()
"""


def section(sid, nid=4, table=0x50):
    return json.dumps({"originalNetworkId": nid, "serviceId": sid, "tableId": table}) + "\n"


class TestEit(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.fake = os.path.join(self.tmp.name, "mirakc-arib")
        with open(self.fake, "w") as f:
            f.write(FAKE)
        os.chmod(self.fake, 0o755)
        self.env = dict(os.environ, PATH=self.tmp.name + os.pathsep + os.environ["PATH"],
                        NASNE_MIRAKC_EIT_DIR=os.path.join(self.tmp.name, "cache"))

    def tearDown(self):
        self.tmp.cleanup()

    def run_eit(self, sid, text):
        """実際の TS は流れ続けるので、入力は閉じない。"end" の行が無い text は、そこで受信が切れた扱い。"""
        p = subprocess.Popen([sys.executable, EIT, f"--sids={sid}"], env=self.env,
                             stdin=subprocess.PIPE, stdout=subprocess.PIPE)
        p.stdin.write(text.encode())
        p.stdin.flush()
        if not text.endswith("end\n"):
            p.stdin.close()
        try:
            out = p.stdout.read()
            self.assertEqual(p.wait(timeout=30), 0)
        finally:
            p.kill()
            p.stdout.close()
            if not p.stdin.closed:
                p.stdin.close()
        return [(s["serviceId"], s["tableId"]) for s in map(json.loads, out.splitlines())]

    def cached(self):
        d = self.env["NASNE_MIRAKC_EIT_DIR"]
        return sorted(os.listdir(d)) if os.path.isdir(d) else []

    def test_first_collects_then_cache(self):
        ts = section(101) + section(151, table=0x60) + section(161, nid=6) + "end\n"
        self.assertEqual(self.run_eit(101, ts), [(101, 0x50)])
        self.assertEqual(self.cached(), ["4.jsonl"])
        self.assertEqual(self.run_eit(151, section(999) + "end\n"), [(151, 0x50)])

    def test_cut_stream_is_not_cached(self):
        self.assertEqual(self.run_eit(101, section(101)), [(101, 0x50)])
        self.assertEqual(self.cached(), [])

    def test_missing_service_is_collected(self):
        self.run_eit(101, section(101) + "end\n")
        self.assertEqual(self.run_eit(151, section(151) + "end\n"), [(151, 0x50)])

    def test_terrestrial_is_unchanged(self):
        self.run_eit(1024, section(1024, nid=0x7FE8))
        with open(self.fake + ".log") as f:
            self.assertEqual(f.read(), "collect-eits --sids=1024\n")
        self.assertEqual(self.cached(), [])

    def test_config_uses_it_for_satellite_only(self):
        self.assertIn("nasne-mirakc-eit{{#sids}} --sids={{{.}}}{{/sids}}", cfg.render([("BS", "BS15_0", 101, "a")]))
        self.assertNotIn("jobs:", cfg.render([("GR", "27", 1024, "a")]))

TSV = ("27\t1024\t地デジA\n27\t1025\t地デジA2\nBS15_0\t101\tNHK BS\nBS15_0\t102\tNHK BS2\n"
       "CS8_296\t296\tCS-a\nCS8_298\t298\tCS-b\n")


class TestConfig(unittest.TestCase):
    def rows(self, tsv=TSV, **kw):
        with tempfile.NamedTemporaryFile("w", encoding="utf-8", delete=False) as f:
            f.write(tsv)
        try:
            return cfg.load_services(f.name, **kw)
        finally:
            os.unlink(f.name)

    def test_default_has_terrestrial_and_bs(self):
        self.assertEqual([(r[0], r[2]) for r in self.rows()], [("GR", 1024), ("BS", 101)])

    def test_cs_and_all(self):
        self.assertEqual([r[2] for r in self.rows(cs=True)], [1024, 101, 296, 298])
        self.assertEqual(len(self.rows(all_services=True)), 6)

    def test_empty_name_gets_channel_name(self):
        rows = self.rows(all_services=True, tsv="27\t1024\t\nBS01_0\t151\t \nCS8_296\t296\t\n")
        self.assertEqual([r[3] for r in rows], ["27_1024", "BS01_0_151", "CS8_296"])

    def test_render(self):
        text = cfg.render(self.rows(cs=True))
        self.assertIn("type: BS\n    channel: 'BS15_0_101'", text)
        self.assertIn("type: CS\n    channel: 'CS8_296'", text)
        self.assertIn("types: [GR, BS, CS]", text)
        self.assertNotIn("--h264", text)
        self.assertIn("nasne-recpt1 --h264 {{{extra_args}}}", cfg.render(self.rows(), h264=True))


class Mirakc(http.server.BaseHTTPRequestHandler):
    def log_message(self, *a):
        pass

    def do_GET(self):
        data = {"/api/recording/recorders": [{"programId": 7}],
                "/api/recording/schedules": [{"state": "recording", "program": {"id": 7},
                                              "options": {"contentPath": "videos/now.m2ts"}}]}[self.path]
        body = json.dumps(data).encode()
        self.send_response(200)
        self.send_header("Content-Length", str(len(body)))
        self.end_headers()
        self.wfile.write(body)


def serve(cls, **attr):
    handler = type("H", (cls,), dict(attr, log_message=lambda *a: None))
    srv = http.server.ThreadingHTTPServer(("127.0.0.1", 0), handler)
    threading.Thread(target=srv.serve_forever, daemon=True).start()
    return srv, f"http://127.0.0.1:{srv.server_address[1]}"


class TestRecordings(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.root = os.path.join(self.tmp.name, "recording")
        os.makedirs(os.path.join(self.root, "videos"))
        for n in ("videos/done.m2ts", "videos/now.m2ts", "videos/<番組> 1.m2ts"):
            self.make(n)
        self.make("schedules.json")
        self.make("outside", self.tmp.name)
        self.m, self.murl = serve(Mirakc)
        self.w, self.wurl = serve(rec.Handler, root=self.root, mirakc=self.murl)

    def tearDown(self):
        for s in (self.m, self.w):
            s.shutdown()
            s.server_close()
        self.tmp.cleanup()

    def make(self, name, root=None):
        p = os.path.join(root or self.root, name)
        with open(p, "wb") as f:
            f.write(b"0123456789")
        os.utime(p, (1_000_000, 1_000_000))
        return p

    def names(self):
        return sorted(n for n, _, _ in rec.listing(self.root))

    def test_listing(self):
        self.assertEqual(self.names(), ["videos/<番組> 1.m2ts", "videos/done.m2ts", "videos/now.m2ts"])

    def test_delete_rules(self):
        rec.delete(self.root, "videos/done.m2ts", self.murl)
        self.assertNotIn("videos/done.m2ts", self.names())
        for bad in ("videos/now.m2ts", "../outside", "schedules.json", "/etc/passwd"):
            with self.assertRaises(rec.Refused):
                rec.delete(self.root, bad, self.murl)
        self.assertTrue(os.path.exists(os.path.join(self.tmp.name, "outside")))

    def test_fresh_file_is_kept(self):
        os.utime(os.path.join(self.root, "videos/done.m2ts"))
        with self.assertRaises(rec.Refused):
            rec.delete(self.root, "videos/done.m2ts", self.murl)

    def test_mirakc_stopped(self):
        rec.delete(self.root, "videos/now.m2ts", "http://127.0.0.1:1")

    def post(self, name, headers=None):
        h = {"Content-Type": "application/json", "X-Nasne": "1"} if headers is None else headers
        req = urllib.request.Request(self.wurl + "/delete", data=json.dumps({"name": name}).encode(), headers=h, method="POST")
        try:
            with urllib.request.urlopen(req) as r:
                return r.status
        except urllib.error.HTTPError as e:
            return e.code

    def test_web(self):
        with urllib.request.urlopen(self.wurl + "/") as r:
            page = r.read().decode()
        self.assertIn("&lt;番組&gt; 1.m2ts", page)
        self.assertNotIn("<番組>", page)
        req = urllib.request.Request(self.wurl + "/file?name=videos%2Fdone.m2ts", headers={"Range": "bytes=2-4"})
        with urllib.request.urlopen(req) as r:
            self.assertEqual((r.status, r.read()), (206, b"234"))
        self.assertEqual(self.post("videos/done.m2ts", {"Content-Type": "text/plain"}), 403)
        self.assertEqual(self.post("videos/done.m2ts", {"Content-Type": "application/json", "X-Nasne": "1", "Host": "evil.example"}), 403)
        self.assertEqual(self.post("videos/now.m2ts"), 409)
        self.assertEqual(self.post("videos/done.m2ts"), 200)
        self.assertNotIn("videos/done.m2ts", self.names())


if __name__ == "__main__":
    unittest.main()
