"""Validate online installer input and target account setup."""
import errno
import os
from pathlib import Path
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]


class InstallerSetupTests(unittest.TestCase):
    def test_xorg_home_succeeds_without_retired_apps(self):
        with tempfile.TemporaryDirectory(prefix="reliefos-xorg-home-") as temporary:
            root = Path(temporary)
            executable = root / "xorg-home"
            subprocess.run([
                "cc", "-std=gnu11", "-O1", "-g", "-fsanitize=address,undefined",
                "-ffunction-sections", "-fdata-sections", "-Wl,--gc-sections",
                "-Ikernel/reliefnt/include", "-Iinclude", "-Ikernel/reliefnt/include/uapi",
                "-idirafter", "userland/runtime/include",
                "tools/tests/installer_xorg_home_test.c",
                "-o", str(executable),
            ], cwd=ROOT, check=True)
            (root / "home").mkdir()
            (root / "etc/skel").mkdir(parents=True)
            for name in (".bash_profile", ".bashrc", ".inputrc"):
                (root / "etc/skel" / name).write_text("# shell defaults\n")
            # The X11 payload supplies st and the ported apps without the
            # retired private windowd application set.
            for program in ("usr/bin/st", "usr/bin/fileman",
                            "usr/bin/taskmgr"):
                path = root / program
                path.parent.mkdir(parents=True, exist_ok=True)
                path.write_text("X11 application fixture\n")
                path.chmod(0o755)
            result = subprocess.run([executable, root], capture_output=True, text=True, timeout=10)
            self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
            home = root / "home/test"
            for directory in (home,):
                self.assertTrue(directory.is_dir())
                self.assertEqual(directory.stat().st_mode & 0o777, 0o700)
                self.assertEqual(directory.stat().st_uid, os.getuid())
            for name in (".bash_profile", ".bashrc", ".inputrc"):
                self.assertEqual((home / name).read_text(), "# shell defaults\n")
            self.assertFalse(any((home / name).exists() for name in ("desktop", "documents", "downloads")))
            # Arch's bash package does not provide an .inputrc skeleton.
            (root / "etc/skel/.inputrc").unlink()
            (home / ".inputrc").unlink()
            result = subprocess.run([executable, root], capture_output=True, text=True, timeout=10)
            self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
            self.assertFalse((home / ".inputrc").exists())

    def test_console_home_does_not_create_desktop_shortcuts(self):
        with tempfile.TemporaryDirectory(prefix="reliefos-console-home-") as temporary:
            root = Path(temporary)
            executable = root / "console-home"
            subprocess.run([
                "cc", "-std=gnu11", "-O1", "-g", "-fsanitize=address,undefined",
                "-ffunction-sections", "-fdata-sections", "-Wl,--gc-sections",
                "-Ikernel/reliefnt/include", "-Iinclude", "-Ikernel/reliefnt/include/uapi",
                "-idirafter", "userland/runtime/include",
                "tools/tests/installer_console_home_test.c", "-o", str(executable),
            ], cwd=ROOT, check=True)
            (root / "home").mkdir()
            (root / "etc/skel").mkdir(parents=True)
            for name in (".bash_profile", ".bashrc", ".inputrc"):
                (root / "etc/skel" / name).write_text("# shell defaults\n")
            subprocess.run([str(executable), root], check=True, timeout=10)
            self.assertFalse((root / "home/test/desktop").exists())
            self.assertEqual((root / "home/test/.bashrc").read_text(), "# shell defaults\n")

    def test_wizard_model(self):
        """The GUI and TUI share the same explicit routes and navigation locks."""
        with tempfile.TemporaryDirectory(prefix="reliefos-installer-model-") as temporary:
            executable = Path(temporary) / "wizard-model"
            subprocess.run([
                "cc", "-std=c11", "-O1", "-g", "-Wall", "-Wextra", "-Werror",
                "-fsanitize=address,undefined", "-fno-omit-frame-pointer", "-fno-pie", "-no-pie",
                "tools/tests/installer_wizard_model_test.c", "userland/apps/installer/model.c",
                "-o", str(executable),
            ], cwd=ROOT, check=True)
            subprocess.run([str(executable)], check=True, timeout=10)

    def test_tty_input(self):
        from test_installer_swap_tty import compile_fixture, fixture_environment
        with tempfile.TemporaryDirectory(prefix="reliefos-login-input-") as temporary:
            executable = Path(temporary) / "login-input"
            compile_fixture(executable)
            subprocess.run([str(executable)], check=True, timeout=10, env=fixture_environment(temporary))

    def test_setup_validation(self):
        with tempfile.TemporaryDirectory(prefix="reliefos-components-test-") as temporary:
            root = Path(temporary)
            executable = root / "setup"
            subprocess.run([
                "cc", "-std=gnu11", "-O1", "-g",
                "-fsanitize=address,undefined", "-fno-omit-frame-pointer",
                "-ffunction-sections", "-fdata-sections", "-Wl,--gc-sections",
                "-Ikernel/reliefnt/include", "-Iinclude", "-Ikernel/reliefnt/include/uapi",
                "-idirafter", "userland/runtime/include", "tools/tests/installer_setup_validation_test.c",
                "userland/apps/installer/installer_setup.c", "userland/auth/standard_accounts.c",
                "userland/runtime/src/auth_password.c", "-o", str(executable),
            ], cwd=ROOT, check=True)
            subprocess.run([str(executable)], check=True, timeout=30)

if __name__ == "__main__":
    unittest.main()
