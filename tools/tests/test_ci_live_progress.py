"""Exercise early live-image progress and preserve extraction failures."""
from pathlib import Path
import os
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[2]
FUNCTIONS = (ROOT / "system/installer/live-init").read_text().split("mountpoint -q /proc", 1)[0]


class LiveProgressTests(unittest.TestCase):
    def extract(self, *, pv_status=0, tar_status=0, graphical=False):
        with tempfile.TemporaryDirectory() as directory:
            work = Path(directory)
            archive = work / "live.tzst"
            archive.write_bytes(b"startup fixture")
            for name, script in {
                "pv": '#!/bin/bash\nprintf "10\\n10\\n80\\n80\\n100\\n100\\n" >&2\ncat "${@: -1}"\nexit "$PV_STATUS"\n',
                "tar": '#!/bin/bash\ncat > "$TEST_TMP/extracted"\nexit "$TAR_STATUS"\n',
                "plymouth": '#!/bin/bash\nprintf "%s\\n" "$*" >> "$TEST_TMP/plymouth.log"\n',
            }.items():
                path = work / name
                path.write_text(script)
                path.chmod(0o755)
            environment = dict(os.environ, PATH=f"{work}:/usr/bin:/bin", TEST_TMP=str(work),
                               PV_STATUS=str(pv_status), TAR_STATUS=str(tar_status))
            command = FUNCTIONS + """
trap - ERR
export PATH="$TEST_TMP:/usr/bin:/bin"
mktemp() { command mktemp -d "$TEST_TMP/progress.XXXXXXXX"; }
splash_started=$3
extract_startup "$1" "$2"
"""
            result = subprocess.run(["bash", "-c", command, "test", str(archive),
                                     str(work), str(int(graphical))], env=environment,
                                    capture_output=True, text=True, timeout=10)
            output = (work / "extracted").read_bytes()
            log = work / "plymouth.log"
            events = log.read_text() if log.exists() else ""
            self.assertFalse(list(work.glob("progress.*")), "progress FIFO was left behind")
            self.assertEqual(output, archive.read_bytes())
            return result, events

    def test_console_reports_actual_input_progress(self):
        result, _ = self.extract()
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertIn("Loading startup files... 80%", result.stdout)
        self.assertIn("95%", result.stdout)

    def test_graphical_progress_updates_plymouth(self):
        result, events = self.extract(graphical=True)
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertIn("update --status=reliefos-live-progress-83", events)
        self.assertIn("display-message --text=Loading startup files... 80%", events)
        self.assertEqual(events.count("display-message"), 3)

    def test_splash_policy_and_late_framebuffer_are_retryable(self):
        cases = (("quiet splash", 1), ("plymouth.graphical", 1),
                 ("quiet", 0), ("splash nosplash", 0),
                 ("splash plymouth.enable=0", 0), ("splash rd.plymouth=0", 0),
                 ("splash reliefos.installer=tty", 0))
        for cmdline, expected in cases:
            with self.subTest(cmdline=cmdline), tempfile.TemporaryDirectory() as temporary:
                work = Path(temporary)
                command_line = work / "cmdline"
                command_line.write_text(cmdline + "\n")
                functions = (FUNCTIONS.replace("< /proc/cmdline", '< "$TEST_CMDLINE"')
                             .replace("-c /dev/fb0", "-c /dev/null")
                             .replace("-c /dev/tty1", "-c /dev/null")
                             .replace("-e /sys/class/graphics/fb0/dev", '-e "$TEST_FRAMEBUFFER"'))
                script = functions + """
trap - ERR
install() { :; }
plymouthd() { [[ $XKB_CONFIG_ROOT == /usr/share/X11/xkb ]] && calls=$((calls + 1)); }
plymouth() { calls=$((calls + 1)); }
calls=0
start_splash
printf 'before=%s\\n' "$splash_started"
touch "$TEST_FRAMEBUFFER"
start_splash
start_splash
printf 'after=%s calls=%s\\n' "$splash_started" "$calls"
"""
                result = subprocess.run(["bash", "-eu", "-c", script], capture_output=True,
                                        text=True, timeout=10,
                                        env={**os.environ, "TEST_CMDLINE": str(command_line),
                                             "TEST_FRAMEBUFFER": str(work / "framebuffer")})
                self.assertEqual(result.returncode, 0, result.stderr)
                self.assertEqual(result.stdout,
                                 f"before=0\n" f"after={expected} calls={expected * 2}\n")

    def test_input_failure_stops_boot(self):
        result, _ = self.extract(pv_status=41)
        self.assertEqual(result.returncode, 41, result.stderr)

    def test_extraction_failure_stops_boot(self):
        result, _ = self.extract(tar_status=43)
        self.assertEqual(result.returncode, 43, result.stderr)


if __name__ == "__main__":
    unittest.main()
