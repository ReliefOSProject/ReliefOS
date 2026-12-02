#!/usr/bin/env python3
"""Exercise production boot-pair staging with a checked Arch kernel bundle."""
import hashlib
from pathlib import Path
import subprocess
import unittest

import test_kernel_modules_stage as fixtures


class KernelPayload(unittest.TestCase):
    def setUp(self):
        self.fixture = fixtures.ModulesStage("test_real_metadata_dependency_closure_and_stale_output")
        self.fixture.setUp()
        self.addCleanup(self.fixture.doCleanups)
        self.fixture.stage()
        archive = self.fixture.work / "initramfs.cpio"
        fixtures.make_initramfs(archive)
        self.bundle = self.fixture.work / "bundle"
        fixtures.make_bundle(self.fixture, self.bundle, archive)
        self.version = self.bundle / "usr/lib/reliefos/kernel" / fixtures.RELEASE
        self.output = self.fixture.work / "boot"
        self.output.mkdir()
        self.command = [str(self.fixture.binary), "boot-payload", str(self.version / "boot.env"),
                        str(self.version / "kernel.sys"), str(self.version / "initramfs.cpio"),
                        str(self.output)]

    def test_pairing_and_failed_update_preserves_boot_products(self):
        subprocess.run(self.command, check=True)
        archive = self.version / "initramfs.cpio"
        digest = hashlib.sha256(archive.read_bytes()).hexdigest()
        version = self.output / "reliefos/versions" / fixtures.RELEASE / digest
        self.assertEqual((version / "kernel.sys").read_bytes(), (self.version / "kernel.sys").read_bytes())
        self.assertEqual((version / "initramfs.cpio").read_bytes(), archive.read_bytes())
        before = {path.relative_to(self.output): path.read_bytes()
                  for path in self.output.rglob("*") if path.is_file()}
        self.assertTrue(before)

        for name in ("kernel.sys", "initramfs.cpio", "boot.env"):
            with self.subTest(name=name):
                member = self.version / name
                original = member.read_bytes()
                member.write_bytes(original + b"damaged")
                result = subprocess.run(self.command, text=True, capture_output=True)
                self.assertNotEqual(result.returncode, 0, result.stdout + result.stderr)
                self.assertEqual(before, {path.relative_to(self.output): path.read_bytes()
                                          for path in self.output.rglob("*") if path.is_file()})
                member.write_bytes(original)


if __name__ == "__main__":
    unittest.main()
