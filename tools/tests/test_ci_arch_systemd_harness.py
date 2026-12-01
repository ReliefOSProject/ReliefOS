#!/usr/bin/env python3
"""Check the real-disk systemd probe is started by the guest boot."""

import sys
from pathlib import Path
from tempfile import TemporaryDirectory
from types import SimpleNamespace
import unittest
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import test_arch_systemd_qemu as harness
import test_arch_kernel_upgrade_qemu as upgrade


class Probe:
    def __init__(self):
        self.lines = []
        self.keys = []

    def text(self, line):
        self.lines.append(line)

    def key(self, key):
        self.keys.append(key)


class ArchSystemdHarnessTests(unittest.TestCase):
    def test_upgrade_accepts_a_qcow2_install_target(self):
        with TemporaryDirectory() as directory:
            work = Path(directory)
            args = SimpleNamespace(disk=work / "target.qcow2")
            with (patch.object(upgrade, "run_phase"),
                  patch.object(upgrade.subprocess, "check_output",
                               return_value='{"format": "qcow2"}'),
                  patch.object(upgrade.subprocess, "run") as run):
                upgrade.verify(args, "bios", work / "bios", work / "checks.fat")

        first_overlay = run.call_args_list[0].args[0]
        self.assertEqual(first_overlay[first_overlay.index("-F") + 1], "qcow2")

    def test_each_phase_is_started_by_a_boot_service(self):
        probe = Probe()
        args = SimpleNamespace(timeout=30)
        serial = "[boot] firmware=legacy\n[boot] selecting root source=initramfs\n"
        with patch.object(harness, "wait_for"), patch.object(harness, "serial_text", return_value=serial):
            harness.launch_system(args, "bios", probe, None, None, action="upgrade")

        command = next(line for line in probe.lines if line.startswith("multiboot2 "))
        self.assertIn("systemd.mount-extra=/dev/vda:/run/archcheck:vfat:ro", command)
        self.assertIn("systemd.unit=kernel-command-line.target", command)
        self.assertIn("systemd.run=/run/archcheck/entry.sh", command)
        self.assertIn("systemd.run_success_action=none", command)
        self.assertIn("systemd.run_failure_action=none", command)
        self.assertIn("reliefos.test=upgrade", command)
        self.assertNotIn("$reliefos_root_policy", command)
        self.assertNotIn("ctrl-alt-f6", probe.keys)

    def test_direct_boot_keeps_a_fallback_archive(self):
        probe = Probe()
        args = SimpleNamespace(timeout=30)
        serial = "[boot] firmware=legacy\n[boot] selecting root source=direct ext4 modules=1\n"
        with patch.object(harness, "wait_for"), patch.object(harness, "serial_text", return_value=serial):
            harness.launch_system(args, "bios", probe, None, None, direct_root=True)

        command = next(line for line in probe.lines if line.startswith("multiboot2 "))
        self.assertIn("$reliefos_root_policy", command)
        self.assertIn("module2 $reliefos_initramfs initramfs", probe.lines)


if __name__ == "__main__":
    unittest.main()
