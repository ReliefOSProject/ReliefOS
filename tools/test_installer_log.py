"""Check the shared nonblocking log reader used by both installer frontends."""
from pathlib import Path
import os
import shlex
import shutil
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]


class InstallerLogTests(unittest.TestCase):
    def test_reader(self):
        with tempfile.TemporaryDirectory(prefix="installer-log-") as directory:
            binary = Path(directory) / "reader"
            subprocess.run([
                "cc", "-std=c11", "-Wall", "-Wextra", "-Werror", "-g", "-O1",
                "-fsanitize=address,undefined", "-fno-omit-frame-pointer", "-fno-pie", "-no-pie",
                "-Iuserland/apps/installer", "-Wl,--wrap=pread,--wrap=__pread_chk",
                "tools/tests/installer_log_test.c", "userland/apps/installer/installer_log.c",
                "-o", str(binary),
            ], cwd=ROOT, check=True)
            subprocess.run([binary, directory], check=True, timeout=10)

    @unittest.skipUnless(shutil.which("fltk-config") and shutil.which("xvfb-run"),
                         "FLTK and Xvfb are needed for GUI interaction")
    def test_gui_view(self):
        with tempfile.TemporaryDirectory(prefix="installer-log-gui-") as directory:
            work = Path(directory)
            obj, binary = work / "log.o", work / "view"
            subprocess.run(["cc", "-std=gnu11", "-Wall", "-Wextra", "-Werror",
                            "-c", str(ROOT / "userland/apps/installer/installer_log.c"),
                            "-o", str(obj)], check=True)
            flags = shlex.split(subprocess.check_output(["fltk-config", "--cxxflags", "--ldflags"], text=True))
            subprocess.run(["c++", "-std=c++17", "-Wall", "-Wextra", "-Werror",
                            "-I" + str(ROOT / "userland/apps/installer"),
                            str(ROOT / "tools/tests/installer_log_view_test.cpp"), str(obj),
                            *flags, "-o", str(binary)], check=True)
            for resolution in ("1024x768x24", "800x600x24"):
                subprocess.run(["xvfb-run", "-a", "-s", "-screen 0 " + resolution,
                                str(binary), str(work / "installer.log")], check=True, timeout=15)

    def test_desktop_lifetime(self):
        """Run the real shell entry with process fixtures, including WM failure."""
        for wm_fails in (False, True):
            with self.subTest(wm_fails=wm_fails), tempfile.TemporaryDirectory(prefix="installer-session-") as directory:
                work = Path(directory)
                wm, tray, client = work / "icewm", work / "tray", work / "installer"
                ready = work / "plymouth-ready"
                ready.write_text('#!/bin/sh\ntouch "$SESSION_TEST/ready"\n')
                wm.write_text("#!/bin/bash\n"
                              "[[ -f $SESSION_TEST/ready ]] || exit 1\n"
                              "echo $$ >\"$SESSION_TEST/wm.pid\"\n"
                              "if [[ $WM_FAILS == 1 ]]; then exit 1; fi\n"
                              "trap 'exit 0' TERM\nwhile :; do sleep 0.05; done\n")
                tray.write_text("#!/bin/bash\nset -eu\n"
                                "[[ $# == 1 && $1 == --tray ]]\n"
                                "echo $$ >\"$SESSION_TEST/tray.pid\"\n"
                                "trap 'exit 0' TERM\nwhile :; do sleep 0.05; done\n")
                client.write_text("#!/bin/bash\nset -eu\n"
                                  "[[ $1 == --graphical && $XDG_CURRENT_DESKTOP == ICEWM ]]\n"
                                  "[[ $ICEWM_PRIVCFG == /etc/reliefos/installer/icewm ]]\n"
                                  "sleep 0.15\necho completed >\"$SESSION_TEST/result\"\nexit 7\n")
                for executable in (wm, tray, client, ready):
                    executable.chmod(0o755)
                script = (ROOT / "system/installer/installer-session").read_text()
                script = script.replace("/usr/lib/reliefos/plymouth-ready", str(ready))
                for executable, replacement in (("icewm-session", wm),
                                                ("network-controller", tray),
                                                ("installer", client)):
                    script = script.replace("/usr/bin/" + executable, str(replacement))
                entry = work / "session"
                entry.write_text(script)
                entry.chmod(0o755)
                result = subprocess.run(["bash", entry, "--desktop"],
                                        env={**os.environ, "SESSION_TEST": directory, "WM_FAILS": str(int(wm_fails))},
                                        timeout=5)
                self.assertEqual(result.returncode, 7)
                self.assertEqual((work / "result").read_text(), "completed\n")
                for name in ("wm", "tray"):
                    with self.assertRaises(ProcessLookupError):
                        os.kill(int((work / (name + ".pid")).read_text()), 0)


if __name__ == "__main__":
    unittest.main()
