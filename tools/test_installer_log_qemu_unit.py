#!/usr/bin/env python3
"""Check the installer completion channel without starting a guest."""
from pathlib import Path
import tempfile
import unittest
from unittest.mock import patch

from test_installer_accounts_qemu import assert_desktop_profile, wait_install


class Running:
    def poll(self):
        return None


class FinishProbe:
    def frame(self, name):
        return object()

    def visible_page(self, frame):
        return 10


class InstallerLogTests(unittest.TestCase):
    def check_result(self, previous, current, *, tty=False):
        with tempfile.TemporaryDirectory() as directory:
            serial = Path(directory) / "serial.log"
            serial.write_text(previous + current)
            offset = len(previous.encode())
            with patch("test_installer_accounts_qemu.time.monotonic", side_effect=(0, 0, 1, 3)), \
                 patch("test_installer_accounts_qemu.time.sleep"), \
                 patch("test_installer_accounts_qemu.tui_ocr", return_value="installationresult\ninstallationsuccessfully"):
                return wait_install(FinishProbe(), serial, Running(), start_offset=offset,
                                    tty=tty, timeout=2)

    def test_current_transaction_succeeds_with_both_frontends(self):
        for tty in (False, True):
            with self.subTest(tty=tty):
                self.check_result("earlier boot\n", "[installer] transaction result=0 success=1\n", tty=tty)

    def test_previous_success_does_not_complete_a_new_transaction(self):
        with self.assertRaisesRegex(AssertionError, "timed out"):
            self.check_result("[installer] transaction result=0 success=1\n", "waiting\n")

    def test_missing_and_partial_result_do_not_succeed(self):
        for current in ("Installation finished\n", "[installer] transaction result=0 success=1"):
            with self.subTest(current=current), self.assertRaisesRegex(AssertionError, "timed out"):
                self.check_result("", current)

    def test_failed_transaction_rejected_even_with_successful_finish_screen(self):
        for current in ("[installer] transaction result=-5 success=0\n",
                        "[installer] transaction result=0 success=0\n",
                        "[installer] transaction result=5 success=1\n"):
            with self.subTest(current=current), self.assertRaisesRegex(AssertionError, "transaction failed"):
                self.check_result("[installer] transaction result=0 success=1\n", current)


class DesktopProfileTests(unittest.TestCase):
    base = {"glibc-2.42-1", "systemd-258-1", "pacman-7.0-1", "linux-firmware-intel-1-1",
            "iw-1-1", "wpa_supplicant-1-1", "iwd-1-1"}
    graphical = {"reliefos-desktop-5.4.1-19", "reliefos-network-controller-1-1",
                 "xorg-server-26.1.0-5", "ly-1.4.1-1", "icewm-3.8.0-1"}

    def check_profile(self, packages, session, *, console):
        directories = {
            "/var/lib/pacman/local": packages,
            "/usr/bin": set(),
            "/usr/lib/reliefos/apps": set(),
        }
        with patch("test_installer_accounts_qemu.debugfs_directory_names",
                   side_effect=lambda image, path: directories[path]), \
             patch("test_installer_accounts_qemu.debugfs_output", return_value=session):
            assert_desktop_profile(Path("target.ext4"), console)

    def test_console_profile_uses_pacman_without_desktop_packages(self):
        self.check_profile(self.base, "", console=True)

    def test_icewm_profile_uses_pacman_packages_and_session(self):
        self.check_profile(self.base | self.graphical, "icewm\n", console=False)

    def test_console_profile_rejects_graphical_packages(self):
        with self.assertRaisesRegex(AssertionError, "Console image includes"):
            self.check_profile(self.base | {"ly-1.4.1-1"}, "", console=True)

    def test_desktop_rejects_obsolete_manager(self):
        with self.assertRaisesRegex(AssertionError, "Obsolete display manager"):
            self.check_profile(self.base | self.graphical | {"xorg-xdm-1.1.17-1"},
                               "icewm\n", console=False)


if __name__ == "__main__":
    unittest.main(verbosity=2)
