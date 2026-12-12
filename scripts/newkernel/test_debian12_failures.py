import os
from pathlib import Path
import subprocess
import tempfile
import unittest


REPO = Path(__file__).resolve().parents[2]
SERVICES = Path("scripts/newkernel/debian12")


class Debian12FailureTests(unittest.TestCase):
    def setUp(self):
        temporary = tempfile.TemporaryDirectory()
        self.addCleanup(temporary.cleanup)
        self.work = Path(temporary.name)
        self.bin = self.work / "bin"
        self.bin.mkdir()

    def copy_script(self, path, replacements):
        destination = self.work / path
        destination.parent.mkdir(parents=True, exist_ok=True)
        source = (REPO / path).read_text()
        for original, updated in replacements.items():
            source = source.replace(original, str(updated))
        destination.write_text(source)
        return destination

    def mock(self, name, body):
        target = self.bin / name
        target.write_text("#!/bin/sh\n" + body)
        target.chmod(0o700)

    def run_script(self, shell, script, *args, **environment):
        env = {**os.environ, "PATH": f"{self.bin}{os.pathsep}{os.environ['PATH']}", **environment}
        return subprocess.run([shell, script, *args], env=env, capture_output=True, text=True, timeout=10)

    def assert_exit(self, result, expected):
        self.assertEqual(result.returncode, expected, f"{result.stdout}\n{result.stderr}")

    def test_make_failure_preserves_published_module_and_retry_replaces_it(self):
        kernel = self.work / "newkernel"
        out = kernel / "out/new"
        out.mkdir(parents=True)
        (out / "Module.symvers").touch()
        source = kernel / "xc4build/xc4drv/xcodedriver_src/Kernel_Src/kdrv"
        source.mkdir(parents=True)
        (source / "xcode4drv.ko").write_text("stale work module")
        published = out.parent / "xcode4drv.ko"
        published.write_text("last successful module")
        (self.work / "gpl_src").mkdir()
        (self.work / "gpl_src/AVDriver7GSP47.zip").touch()
        (kernel / "xc4drv").mkdir()
        (kernel / "xc4drv/Kbuild.in").touch()
        script = self.copy_script(Path("newkernel/xc4drv/build.sh"), {})
        self.mock("nproc", "echo 2\n")
        self.mock("make", """
for argument do
    case "$argument" in
        M=*) module_dir=${argument#M=} ;;
    esac
done
[ "${module_dir:-}" ] || exit 0
if [ "$MOCK_MAKE_EXIT" -ne 0 ]; then
    echo 'error: simulated module build failure' >&2
    exit "$MOCK_MAKE_EXIT"
fi
printf 'rebuilt module' > "$module_dir/xcode4drv.ko"
""")
        result = self.run_script("bash", script, MOCK_MAKE_EXIT="2")
        self.assert_exit(result, 2)
        self.assertIn("simulated module build failure", result.stderr)
        self.assertEqual(published.read_text(), "last successful module")
        self.assert_exit(self.run_script("bash", script, MOCK_MAKE_EXIT="0"), 0)
        self.assertEqual(published.read_text(), "rebuilt module")

    def mcu_fixture(self):
        sysfs_dir = self.work / "sysfs"
        sysfs_dir.mkdir()
        logfile = self.work / "mcu.log"
        script = self.copy_script(SERVICES / "nasne-mcu-wd", {
            "/sys/bus/i2c/devices/0-0010": sysfs_dir,
            "/var/log/nasne-mcu-wd.log": logfile,
        })
        return script, sysfs_dir, logfile

    def test_mcu_missing_or_malformed_status_fails(self):
        script, sysfs_dir, logfile = self.mcu_fixture()
        for status, message in ((None, "MCU のステータスが読めない"), ("00 zz\n", "MCU のステータスの形式が不正")):
            with self.subTest(status=status):
                if status is not None:
                    (sysfs_dir / "status").write_text(status)
                result = self.run_script("sh", script, "start")
                self.assert_exit(result, 1)
                self.assertIn(message, result.stderr)
                self.assertIn(message, logfile.read_text())
                self.assertFalse((sysfs_dir / "raw").exists())

    def test_mcu_failed_raw_write_reports_error_and_retry_succeeds(self):
        script, sysfs_dir, logfile = self.mcu_fixture()
        (sysfs_dir / "status").write_text("00 00 00 00 00 00\n")
        raw = sysfs_dir / "raw"
        raw.mkdir()
        result = self.run_script("sh", script, "start")
        self.assert_exit(result, 1)
        self.assertIn("ウォッチドッグの停止に失敗", result.stderr)
        self.assertNotIn("ウォッチドッグを止めた", logfile.read_text())
        raw.rmdir()
        self.assert_exit(self.run_script("sh", script, "start"), 0)
        self.assertEqual(raw.read_text(), "20 01\n")
        raw.unlink()
        (sysfs_dir / "status").write_text("00 80 00 00 00 00\n")
        self.assert_exit(self.run_script("sh", script, "start"), 0)
        self.assertFalse(raw.exists())

    def test_partial_tuner_node_creation_fails_and_retry_repairs_it(self):
        modules = self.work / "modules"
        modules.write_text("xcode4drv 42 0 - Live 0x0\n")
        devices = self.work / "devices"
        devices.write_text("251 boxster\n")
        devs = self.work / "vixs"
        devs.mkdir()
        for name in ("xcodedrv3", "xcodedrv4"):
            (devs / name).symlink_to("/dev/null")
        logfile = self.work / "driver.log"
        script = self.copy_script(SERVICES / "nasne-xcode4drv", {
            "/proc/modules": modules, "/proc/devices": devices,
            "/dev/vixs": devs, "/var/log/nasne-xcode4drv.log": logfile,
        })
        # Symlinks allow a character-device check without root. Stub chmod to leave /dev/null intact.
        self.mock("mknod", """
if [ "${1##*/}" = "$MOCK_FAILED_NODE" ]; then
    echo "mknod failed for ${1##*/}" >&2
    exit 1
fi
ln -s /dev/null "$1"
""")
        self.mock("chmod", '[ "$1" = 666 ] && [ -c "$2" ]\n')
        # stat -L -c '%t %T' <node>: report boxster major 251 (0xfb) and the minor from the node name,
        # except for $MOCK_WRONG_NODE, which reports a mismatching minor.
        self.mock("stat", """
for node do :; done
case "${node##*/}" in
    xcodedrv) minor=0 ;; xcodedrv2) minor=1 ;; xcodedrv3) minor=2 ;; xcodedrv4) minor=3 ;; *) exit 1 ;;
esac
[ -e "$node" ] || exit 1
if [ "${node##*/}" = "${MOCK_WRONG_NODE:-}" ] && [ ! -e "$node.recreated" ]; then minor=9; fi
printf 'fb %x\\n' "$minor"
""")
        result = self.run_script("sh", script, "start", MOCK_FAILED_NODE="xcodedrv2")
        self.assert_exit(result, 1)
        self.assertIn("デバイスノードの準備に失敗", result.stderr)
        self.assertIn("mknod failed for xcodedrv2", logfile.read_text())
        self.assertNotIn("\nOK\n", logfile.read_text())
        self.assertEqual({path.name for path in devs.iterdir()}, {"xcodedrv", "xcodedrv3", "xcodedrv4"})
        self.assertFalse((devs / "xcodedrv2").exists())
        result = self.run_script("sh", script, "status")
        self.assert_exit(result, 3)
        self.assertIn("xcodedrv2", result.stdout)
        self.assert_exit(self.run_script("sh", script, "start", MOCK_FAILED_NODE=""), 0)
        result = self.run_script("sh", script, "status")
        self.assert_exit(result, 0)
        self.assertEqual(result.stdout.strip(), "xcode4drv: loaded")
        # A character node with the wrong major/minor is reported by status and recreated by start.
        result = self.run_script("sh", script, "status", MOCK_WRONG_NODE="xcodedrv3")
        self.assert_exit(result, 3)
        self.assertIn("xcodedrv3", result.stdout)
        self.mock("mknod", """
ln -s /dev/null "$1"
: > "$1.recreated"
""")
        self.assert_exit(self.run_script("sh", script, "start", MOCK_WRONG_NODE="xcodedrv3"), 0)
        self.assertIn("xcodedrv3 の種別か番号が c 251:2 と違うので作り直す", logfile.read_text())
        self.assertTrue((devs / "xcodedrv3.recreated").exists())
        self.assert_exit(self.run_script("sh", script, "status", MOCK_WRONG_NODE="xcodedrv3"), 0)

    def test_install_now_returns_remote_service_failure(self):
        build = self.work / "newkernel/out"
        build.mkdir(parents=True)
        (build / "xcode4drv.ko").touch()
        tools = self.work / "tools"
        tools.mkdir()
        self.mock("nasne-recpt1", "exit 0\n")
        (tools / "nasne-recpt1").symlink_to(self.bin / "nasne-recpt1")
        script = self.copy_script(Path("scripts/newkernel/install_tv12.sh"), {"/tmp/xtools_install": tools})
        self.mock("scp", "exit 0\n")
        self.mock("driver-service", 'exit "$MOCK_SERVICE_EXIT"\n')
        self.mock("ssh", """
for remote do :; done
case "$remote" in
    '/etc/init.d/nasne-xcode4drv start'*)
        remote=$(printf '%s' "$remote" | sed 's|/etc/init.d/nasne-xcode4drv|driver-service|g; s|/var/log/nasne-xcode4drv.log|/dev/null|g')
        /bin/sh -c "$remote"
        ;;
esac
""")
        for status in ("1", "0"):
            with self.subTest(status=status):
                result = self.run_script("bash", script, "--now", NASNE_IP="test.invalid", MOCK_SERVICE_EXIT=status)
                self.assert_exit(result, int(status))


if __name__ == "__main__":
    unittest.main()
