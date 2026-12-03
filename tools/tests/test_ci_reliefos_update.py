#!/usr/bin/env python3
"""Check the console update entry without running a host package transaction."""

import os
from pathlib import Path
import subprocess
import tempfile
import unittest

UPDATE = Path(__file__).resolve().parents[2] / "packages/arch/reliefos-filesystem/reliefos-update"


class UpdateTests(unittest.TestCase):
    def setUp(self):
        directory = tempfile.TemporaryDirectory(prefix="reliefos-test-update-")
        self.addCleanup(directory.cleanup)
        self.work = Path(directory.name)
        self.log = self.work / "arguments"
        for name, script in {
            "id": 'printf "%s\\n" "$TEST_UID"',
            "paru": 'printf "%s\\n" "$@" > "$TEST_LOG"; exit 37',
        }.items():
            path = self.work / name
            path.write_text("#!/bin/sh\n" + script + "\n")
            path.chmod(0o755)

    def run_update(self, uid, *args):
        return subprocess.run(
            ["/bin/sh", str(UPDATE), *args], capture_output=True, text=True,
            env={**os.environ, "PATH": str(self.work), "TEST_UID": uid, "TEST_LOG": str(self.log)},
        )

    def test_regular_user_runs_full_paru_upgrade_and_gets_its_exit_status(self):
        result = self.run_update("1000")
        self.assertEqual(result.returncode, 37, result.stderr)
        self.assertEqual(self.log.read_text(), "-Syu\n")

    def test_root_cannot_start_an_aur_build(self):
        result = self.run_update("0")
        self.assertEqual(result.returncode, 1)
        self.assertIn("regular user", result.stderr)
        self.assertFalse(self.log.exists())

    def test_help_does_not_start_an_upgrade(self):
        result = self.run_update("1000", "--help")
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertIn("reliefos-update", result.stdout)
        self.assertFalse(self.log.exists())


if __name__ == "__main__":
    unittest.main()
