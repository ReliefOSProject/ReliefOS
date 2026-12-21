#!/usr/bin/env python3
"""Exercise boot preflight against real mount and filesystem state."""
import os
from pathlib import Path
import shutil
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[2]
SCRIPT = ROOT / "packages/arch/reliefos-boot/reliefos-boot-preflight"


class BootHookPackageTests(unittest.TestCase):
    def test_package_installs_boot_hooks_for_kernel_and_splash_changes(self):
        with tempfile.TemporaryDirectory(prefix="reliefos-boot-package-") as directory:
            work = Path(directory)
            executable = work / "glibc/bin/kernel-bundle"
            executable.parent.mkdir(parents=True)
            executable.write_text("#!/bin/bash\nexit 0\n")
            executable.chmod(0o755)
            package = work / "package"
            result = subprocess.run(
                ["bash", "-euc", 'source "$1"; package', "package",
                 str(ROOT / "packages/arch/reliefos-boot/PKGBUILD")],
                cwd=ROOT, text=True, capture_output=True,
                env={**os.environ, "RELIEFOS_SOURCE_ROOT": str(ROOT),
                     "RELIEFOS_GLIBC_BUILD_ROOT": str(work / "glibc"),
                     "RELIEFOS_GLIBC_RUNTIME_VERSION": "1.1-1",
                     "RELIEFOS_KERNEL_PACKAGE_SEQUENCE": "1", "pkgdir": str(package)})
            self.assertEqual(result.returncode, 0, result.stderr)
            hooks = package / "usr/share/libalpm/hooks"
            hook = hooks / "60-reliefos-boot-preflight.hook"
            self.assertTrue(hook.is_file(), "boot package lacks the PreTransaction hook")
            trigger, action = hook.read_text().split("[Action]\n")
            self.assertEqual(trigger.splitlines(), ["[Trigger]", "Operation = Install",
                             "Operation = Upgrade", "Type = Package", "Target = reliefos-kernel", "",
                             "[Trigger]", "Operation = Install", "Operation = Upgrade",
                             "Operation = Remove", "Type = Package", "Target = plymouth",
                             "Target = reliefos-desktop", ""])
            for line in ("When = PreTransaction", "Depends = reliefos-boot", "AbortOnFail",
                         "Exec = /usr/bin/reliefos-boot-preflight /boot 134217728"):
                self.assertIn(line, action.splitlines())
            self.assertEqual((hooks / "90-reliefos-boot-update.hook").read_bytes(),
                             (ROOT / "packages/arch/reliefos-boot/90-reliefos-boot-update.hook").read_bytes())
            self.assertEqual(trigger, (hooks / "90-reliefos-boot-update.hook").read_text().split("[Action]\n")[0])


class BootPreflightTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.boot = next((Path(path) for path in ("/dev/shm", "/tmp")
                         if subprocess.run(["findmnt", "-n", "-M", path],
                                           stdout=subprocess.DEVNULL,
                                           stderr=subprocess.DEVNULL).returncode == 0
                         and os.access(path, os.W_OK)), None)
        if cls.boot is None:
            raise unittest.SkipTest("no writable test mount is available")

    def setUp(self):
        self.temporary = tempfile.TemporaryDirectory(prefix="reliefos-preflight-commands-")
        self.addCleanup(self.temporary.cleanup)
        self.commands = Path(self.temporary.name)
        self.env = {**os.environ, "PATH": f"{self.commands}:{os.environ['PATH']}"}

    def command(self, name, body):
        path = self.commands / name
        path.write_text("#!/bin/bash\n" + body)
        path.chmod(0o755)

    def run_preflight(self, *args):
        return subprocess.run(["bash", str(SCRIPT), *map(str, args)], cwd=ROOT,
                              env=self.env, text=True, capture_output=True)

    def test_mounted_writable_filesystem_with_space_succeeds(self):
        result = self.run_preflight(self.boot, "1")
        self.assertEqual(result.returncode, 0, result.stderr)

    def test_unmounted_directory_is_rejected(self):
        with tempfile.TemporaryDirectory(dir=self.boot) as directory:
            result = self.run_preflight(directory, "1")
        self.assertNotEqual(result.returncode, 0)
        self.assertIn("mount", result.stderr.lower())

    def test_request_larger_than_available_space_is_rejected(self):
        result = self.run_preflight(self.boot, "1" + "0" * 40)
        self.assertNotEqual(result.returncode, 0)
        self.assertIn("space", result.stderr.lower())

    def test_invalid_byte_counts_and_relative_paths_are_rejected(self):
        for boot, size in ((self.boot, "-1"), (self.boot, "1.5"),
                           (self.boot, ""), (Path("relative"), "1")):
            with self.subTest(boot=boot, size=size):
                self.assertNotEqual(self.run_preflight(boot, size).returncode, 0)

    def test_read_only_mount_is_rejected(self):
        options = subprocess.run(["findmnt", "-rn", "-M", "/sys", "-o", "OPTIONS"],
                                 text=True, capture_output=True, check=True).stdout.split(",")
        if "ro" not in [option.strip() for option in options]:
            self.skipTest("/sys is not a read-only mount")
        result = self.run_preflight("/sys", "1")
        self.assertNotEqual(result.returncode, 0)
        self.assertIn("read-only", result.stderr.lower())

    def test_write_probe_is_synchronized_and_removed(self):
        record = self.commands / "probe"
        self.env["TEST_PROBE"] = str(record)
        self.command("sync", 'printf "%s\\n" "$3" > "$TEST_PROBE"\n'
                     f'exec "{shutil.which("sync")}" "$@"\n')
        result = self.run_preflight(self.boot, "0")
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertTrue(record.exists(), "write probe was never synchronized")
        probe = Path(record.read_text().strip())
        self.assertEqual(probe.parent, self.boot)
        self.assertTrue(probe.name.startswith(".reliefos-boot-preflight."))
        self.assertFalse(probe.exists())

    def test_synchronization_failure_aborts_and_removes_the_probe(self):
        record = self.commands / "probe"
        self.env["TEST_PROBE"] = str(record)
        self.command("sync", 'printf "%s\\n" "$3" > "$TEST_PROBE"\nexit 1\n')
        result = self.run_preflight(self.boot, "0")
        self.assertNotEqual(result.returncode, 0, result.stdout + result.stderr)
        self.assertIn("synchron", result.stderr.lower())
        self.assertFalse(Path(record.read_text().strip()).exists())

    def test_failed_write_is_rejected_and_the_probe_is_removed(self):
        record = self.commands / "probe"
        self.env["TEST_PROBE"] = str(record)
        self.command("mktemp", f'probe=$("{shutil.which("mktemp")}" "$@") || exit\n'
                     'rm -- "$probe"\nln -s /dev/full "$probe"\n'
                     'printf "%s\\n" "$probe" > "$TEST_PROBE"\nprintf "%s\\n" "$probe"\n')
        result = self.run_preflight(self.boot, "0")
        self.assertNotEqual(result.returncode, 0)
        self.assertIn("cannot write", result.stderr)
        self.assertFalse(Path(record.read_text().strip()).is_symlink())

    def test_free_space_boundary_including_zero_and_leading_zeros(self):
        for available, required, success in ((0, "0", True), (0, "1", False),
                                             (134217728, "0134217728", True),
                                             (134217727, "134217728", False)):
            with self.subTest(available=available, required=required):
                self.command("df", f"printf 'Avail\\n{available}\\n'\n")
                result = self.run_preflight(self.boot, required)
                self.assertEqual(result.returncode == 0, success, result.stdout + result.stderr)


if __name__ == "__main__":
    unittest.main()
