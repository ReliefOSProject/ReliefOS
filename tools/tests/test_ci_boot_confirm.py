#!/usr/bin/env python3
"""Check the packaged systemd boot confirmation service and its ordering."""
import configparser
import os
from pathlib import Path
import shutil
import subprocess
import tempfile
import unittest


ROOT = Path(__file__).resolve().parents[2]
PACKAGE = ROOT / "packages/arch/reliefos-boot/PKGBUILD"


@unittest.skipUnless(shutil.which("systemctl") and shutil.which("systemd-analyze"),
                     "systemd tools are required to verify the boot service")
class BootConfirmServiceTests(unittest.TestCase):
    def setUp(self):
        directory = tempfile.TemporaryDirectory(prefix="reliefos-boot-confirm-")
        self.addCleanup(directory.cleanup)
        self.work = Path(directory.name)
        self.root = self.work / "root"
        self.root.mkdir()
        binary = self.work / "build/bin/kernel-bundle"
        binary.parent.mkdir(parents=True)
        binary.write_text("#!/bin/sh\nexit 0\n")
        binary.chmod(0o755)
        env = {**os.environ, "pkgdir": str(self.root), "RELIEFOS_SOURCE_ROOT": str(ROOT),
               "RELIEFOS_GLIBC_BUILD_ROOT": str(self.work / "build"),
               "RELIEFOS_KERNEL_PACKAGE_SEQUENCE": "1", "RELIEFOS_GLIBC_RUNTIME_VERSION": "1-1"}
        subprocess.run(["bash", "-c", 'source "$1"; package', "bash", str(PACKAGE)],
                       cwd=ROOT, env=env, check=True)
        self.unit = self.root / "usr/lib/systemd/system/reliefos-boot-confirm.service"

    def test_packaged_service_confirms_after_multi_user_with_mounted_boot(self):
        self.assertTrue(self.unit.is_file(), "boot confirmation service was not packaged")
        config = configparser.ConfigParser(interpolation=None)
        config.read(self.unit)
        self.assertIn("multi-user.target", config["Unit"]["Requires"].split())
        self.assertIn("multi-user.target", config["Unit"]["After"].split())
        self.assertIn("/boot", config["Unit"]["RequiresMountsFor"].split())
        self.assertEqual(config["Unit"]["ConditionPathIsMountPoint"], "/boot")
        self.assertEqual(config["Service"]["Type"], "oneshot")
        self.assertEqual(config["Service"]["ExecStart"],
                         "/usr/libexec/reliefos/kernel-bundle --confirm-running / /boot")
        self.assertIn("multi-user.target", config["Install"]["WantedBy"].split())

        # Use the actual unit for ordering, replacing only the executable path
        # because the package's executable is outside the host's unit namespace.
        unit_dir = self.work / "units"
        unit_dir.mkdir()
        unit = unit_dir / self.unit.name
        unit.write_text(self.unit.read_text().replace(
            "/usr/libexec/reliefos/kernel-bundle --confirm-running / /boot", "/usr/bin/true"))
        wants = unit_dir / "multi-user.target.wants"
        wants.mkdir()
        (wants / unit.name).symlink_to("../" + unit.name)
        env = {**os.environ, "SYSTEMD_UNIT_PATH": str(unit_dir) + ":"}
        result = subprocess.run(["systemd-analyze", "--man=no", "verify", str(unit), "multi-user.target"],
                                cwd=ROOT, env=env, text=True, capture_output=True)
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)

    def test_packaged_service_can_be_enabled_in_an_offline_root(self):
        self.assertTrue(self.unit.is_file(), "boot confirmation service was not packaged")
        subprocess.run(["systemctl", "--root", str(self.root), "--no-reload", "enable", self.unit.name],
                       cwd=ROOT, text=True, capture_output=True, check=True)
        result = subprocess.run(["systemctl", "--root", str(self.root), "is-enabled", self.unit.name],
                                cwd=ROOT, text=True, capture_output=True, check=True)
        self.assertEqual(result.stdout.strip(), "enabled")


if __name__ == "__main__":
    unittest.main()
