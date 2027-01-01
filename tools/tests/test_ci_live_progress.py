"""Exercise the live archive and its console and Plymouth progress output."""
import os
from pathlib import Path
import subprocess
import tempfile
import unittest


ROOT = Path(__file__).resolve().parents[2]
SCRIPT = ROOT / "system/installer/90reliefos-live/live-root"
SETUP = SCRIPT.read_text().split('\nif plymouth_progress_available "$(</proc/cmdline)"', 1)[0]
SETUP = SETUP.replace("/dev/tty1 /dev/console", '"$TEST_TERMINAL"')
COMMANDS = SETUP + """
mktemp() { command mktemp -d "$TEST_WORK/progress.XXXXXXXX"; }
if plymouth_progress_available "$TEST_CMDLINE"; then use_splash=1; fi
prepare_startup "$1" "$2" "$3"
"""


class LiveRootTests(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.work = Path(temp.name)
        self.marker = self.work / "reference"
        self.marker.write_text("image-A")
        marker = self.work / "etc/reliefos/live-image"
        marker.parent.mkdir(parents=True)
        marker.write_text("image-A")
        self.systemd = self.work / "usr/lib/systemd/systemd"
        self.systemd.parent.mkdir(parents=True)
        self.systemd.touch(mode=0o755)
        self.archive = self.work / "live.tzst"
        self.target = self.work / "sysroot"
        self.target.mkdir()
        self.plymouth_log = self.work / "plymouth.log"
        self.bin = self.work / "bin"
        self.bin.mkdir()
        self.command("pv", """\
printf '%s\\n' 10 10 80 70 100 >&2
cat -- "${@: -1}"
exit "${TEST_PV_STATUS:-0}"
""")
        self.command("plymouth", """\
printf '%s\\n' "$*" >> "$TEST_WORK/plymouth.log"
[[ $1 != "${TEST_PLYMOUTH_FAIL:-}" ]]
""")

    def command(self, name, contents):
        path = self.bin / name
        path.write_text("#!/bin/bash\n" + contents)
        path.chmod(0o755)

    def make_archive(self):
        subprocess.run(["tar", "--zstd", "--xattrs", "-cf", str(self.archive), "etc", "usr"],
                       cwd=self.work, check=True)

    def extract(self, **env):
        result = subprocess.run(["bash", "-c", COMMANDS, "test", str(self.archive),
                                 str(self.target), str(self.marker)],
                                env={**os.environ, "PATH": f"{self.bin}:{os.environ['PATH']}",
                                     "TEST_WORK": str(self.work), "TEST_CMDLINE": "", "TEST_TERMINAL": "", **env},
                                capture_output=True, text=True, timeout=10)
        self.assertFalse(list(self.work.glob("progress.*")))
        return result

    def test_console_reports_monotonic_progress(self):
        self.make_archive()
        result = self.extract(TEST_CMDLINE="quiet splash plymouth.enable=0")
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertEqual(result.stdout.count("Loading startup files... 10%"), 1)
        self.assertIn("82%  Loading startup files... 80%", result.stdout)
        self.assertNotIn("Loading startup files... 70%", result.stdout)
        self.assertIn("100%  Starting system services", result.stdout)
        self.assertFalse(self.plymouth_log.exists())

    def test_console_uses_the_terminal_when_available(self):
        self.make_archive()
        master, slave = os.openpty()
        self.addCleanup(os.close, master)
        self.addCleanup(os.close, slave)
        os.set_blocking(master, False)
        result = self.extract(TEST_TERMINAL=os.ttyname(slave))
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertEqual(result.stdout, "")
        self.assertIn(b"100%  Starting system services...\x1b[K", os.read(master, 4096))

    def test_graphical_progress_uses_running_plymouth(self):
        self.make_archive()
        result = self.extract(TEST_CMDLINE="quiet splash")
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertEqual(result.stdout, "")
        calls = self.plymouth_log.read_text().splitlines()
        self.assertEqual(calls[0], "--ping")
        self.assertIn("update --status=reliefos-live-progress-82", calls)
        self.assertIn("display-message --text=Loading startup files... 80%", calls)
        self.assertIn("hide-message --text=Loading startup files... 80%", calls)
        self.assertIn("update --status=reliefos-live-progress-100", calls)

    def test_falls_back_when_plymouth_update_fails(self):
        self.make_archive()
        result = self.extract(TEST_CMDLINE="splash", TEST_PLYMOUTH_FAIL="update")
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertIn("100%  Starting system services", result.stdout)
        self.assertEqual(self.plymouth_log.read_text().splitlines(),
                         ["--ping", "update --status=reliefos-live-progress-35"])

    def test_only_a_complete_matching_root_can_switch(self):
        self.make_archive()
        result = self.extract(TEST_PV_STATUS="2")
        self.assertNotEqual(result.returncode, 0)
        self.assertNotIn("Starting system services", result.stdout)
        self.marker.write_text("image-B")
        result = self.extract()
        self.assertNotEqual(result.returncode, 0)
        self.assertNotIn("Starting system services", result.stdout)
        self.marker.write_text("image-A")
        self.archive.write_bytes(b"truncated archive")
        result = self.extract()
        self.assertNotEqual(result.returncode, 0)
        self.assertNotIn("Starting system services", result.stdout)

    def test_extraction_restores_extended_attributes(self):
        os.setxattr(self.systemd, "user.reliefos-fixture", b"preserved")
        self.make_archive()
        result = self.extract()
        self.assertEqual(result.returncode, 0, result.stderr)
        systemd = self.target / self.systemd.relative_to(self.work)
        self.assertEqual(os.getxattr(systemd, "user.reliefos-fixture"), b"preserved")
