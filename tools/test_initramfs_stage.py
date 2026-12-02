#!/usr/bin/env python3
"""Exercise the production dracut entry point and archive validation."""
from pathlib import Path
import os
import subprocess
import unittest

import test_kernel_modules_stage as fixtures

ROOT = Path(__file__).resolve().parents[1]
SCRIPT = ROOT / "packages/arch/reliefos-boot/reliefos-mkinitramfs"


class Initramfs(unittest.TestCase):
    def setUp(self):
        self.fixture = fixtures.ModulesStage("test_real_metadata_dependency_closure_and_stale_output")
        self.fixture.setUp()
        self.addCleanup(self.fixture.doCleanups)
        self.fixture.stage()
        self.archive = self.fixture.work / "valid.cpio"
        fixtures.make_initramfs(self.archive)
        payload = self.fixture.work / "payload"
        cli = fixtures.bundle_cli()
        fixtures.make_bundle(self.fixture, payload, self.archive, cli)
        self.modules, self.environment = fixtures.installed_fixture(self.fixture, payload, self.archive, cli)
        self.output = self.fixture.work / "generated.cpio"

    def run_generator(self, archive=None, environment=None):
        arguments = ["bash", str(SCRIPT)]
        if archive is not None:
            arguments.extend(["--from-archive", str(archive)])
        arguments.extend([str(self.modules), str(self.output)])
        return subprocess.run(arguments, env=environment or self.environment, text=True, capture_output=True)

    def test_dracut_and_prepared_archive(self):
        (self.modules / "unowned.ko").unlink()
        for archive in (None, self.archive):
            with self.subTest(archive=archive):
                result = self.run_generator(archive)
                self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
                self.assertEqual(self.output.read_bytes(), self.archive.read_bytes())
                listing = subprocess.run(["cpio", "--quiet", "-it"], input=self.output.read_bytes(),
                                         capture_output=True, check=True)
                self.assertIn(b"init", listing.stdout.splitlines())

    def test_rejected_archives_and_dracut_failure_preserve_existing_output(self):
        self.output.write_bytes(b"previous initramfs")
        invalid = self.fixture.work / "invalid.cpio"
        invalid.write_bytes(b"invalid archive")
        empty = self.fixture.work / "empty.cpio"
        empty.write_bytes(b"")
        link = self.fixture.work / "link.cpio"
        link.symlink_to(self.archive)
        no_init = self.fixture.work / "no-init.cpio"
        directory = self.fixture.work / "no-init"
        directory.mkdir()
        (directory / "other").write_text("other\n")
        with no_init.open("wb") as output:
            subprocess.run(["cpio", "--quiet", "-o", "-H", "newc"], input=b"other\n",
                           cwd=directory, stdout=output, check=True)
        for archive in (invalid, empty, link, no_init):
            with self.subTest(archive=archive):
                result = self.run_generator(archive)
                self.assertNotEqual(result.returncode, 0, result.stdout + result.stderr)
                self.assertEqual(self.output.read_bytes(), b"previous initramfs")
        result = self.run_generator(environment={**self.environment, "TEST_DRACUT_FAILURE": "1"})
        self.assertNotEqual(result.returncode, 0, result.stdout + result.stderr)
        self.assertEqual(self.output.read_bytes(), b"previous initramfs")

    def test_invalid_kernel_configuration_is_rejected(self):
        config = self.modules / "config"
        config.write_text(config.read_text().replace("CONFIG_BLK_DEV_INITRD=y", "CONFIG_BLK_DEV_INITRD=n"))
        result = self.run_generator(self.archive)
        self.assertNotEqual(result.returncode, 0, result.stdout + result.stderr)
        self.assertFalse(self.output.exists())


if __name__ == "__main__":
    unittest.main()
