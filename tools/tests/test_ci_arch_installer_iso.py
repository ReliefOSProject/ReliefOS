#!/usr/bin/env python3
"""Check offline installer boot evidence collected from the serial console."""

from pathlib import Path
import sys
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from test_arch_installer_iso import installer_started


class ArchInstallerBootTests(unittest.TestCase):
    def test_requires_both_the_medium_and_the_graphical_installer(self):
        mount = "installer-session[70]: Mounted ReliefOS installation medium on /run/reliefosmedia\n"
        page = "installer-session[79]: [installer.elf] page=0 mode=0\n"
        self.assertFalse(installer_started(mount))
        self.assertFalse(installer_started(page))
        self.assertTrue(installer_started(mount + page))

    def test_rejects_a_service_start_without_an_installer_page(self):
        text = "Mounted ReliefOS installation medium\nStarted ReliefOS installer session\n"
        self.assertFalse(installer_started(text))

    def test_accepts_colored_serial_output(self):
        text = "\x1b[32mMounted ReliefOS installation medium\x1b[0m\n[installer.elf] page=0 mode=0\n"
        self.assertTrue(installer_started(text))


if __name__ == "__main__":
    unittest.main()
