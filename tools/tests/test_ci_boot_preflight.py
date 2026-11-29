#!/usr/bin/env python3
"""Exercise boot preflight against real mount and filesystem state."""
import os
from pathlib import Path
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[2]
SCRIPT = ROOT / "packages/arch/reliefos-boot/reliefos-boot-preflight"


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

    def run_preflight(self, *args):
        return subprocess.run(["bash", str(SCRIPT), *map(str, args)], cwd=ROOT,
                              text=True, capture_output=True)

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


if __name__ == "__main__":
    unittest.main()
