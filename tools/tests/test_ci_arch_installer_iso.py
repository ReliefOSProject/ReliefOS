#!/usr/bin/env python3
"""Check the offline installer's default graphical boot evidence."""

from contextlib import ExitStack
from pathlib import Path
import sys
from tempfile import TemporaryDirectory
from types import SimpleNamespace
import unittest
from unittest.mock import Mock, patch
from uuid import UUID

from PIL import Image, ImageDraw

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import test_arch_installer_iso as harness
from test_installer_responsiveness import SIDEBAR_ACTIVE, SIDEBAR_BLUE, SIDEBAR_ROW_TOP


class ArchInstallerBootTests(unittest.TestCase):
    def setUp(self):
        cleanup = ExitStack()
        self.addCleanup(cleanup.close)
        work = cleanup.enter_context(TemporaryDirectory())
        self.args = SimpleNamespace(output=Path(work), iso=Path(work) / "installer.iso",
                                    accel="tcg", memory_mib=1024, firmware_image=None, timeout=5)
        self.probe = object.__new__(harness.Probe)
        self.probe._reset_installer_geometry()
        self.probe.close = Mock()
        self.connect = cleanup.enter_context(patch.object(harness, "Probe", return_value=self.probe))
        self.qemu = cleanup.enter_context(patch.object(harness.subprocess, "Popen"))
        self.qemu.return_value.poll.return_value = None
        self.quit = cleanup.enter_context(patch.object(harness, "qmp_quit"))
        cleanup.enter_context(patch.object(harness, "firmware_arguments", return_value=[]))

    def assert_offline_default_boot(self, command):
        self.assertEqual(command[command.index("-nic") + 1], "none")
        self.assertNotIn("-append", command)
        self.assertNotIn("-kernel", command)

    def test_default_usb_boot_accepts_the_visible_first_page_without_serial_output(self):
        frame = Image.new("RGB", (1024, 768))
        draw = ImageDraw.Draw(frame)
        draw.rectangle((10, 20, 225, 715), fill=SIDEBAR_BLUE)
        first_row = 20 + SIDEBAR_ROW_TOP
        draw.rectangle((18, first_row, 216, first_row + 29), fill=SIDEBAR_ACTIVE)
        self.probe.frame = Mock(side_effect=[Image.new("RGB", frame.size), frame])
        self.connect.side_effect = [FileNotFoundError(), self.probe]

        harness.boot_installer(self.args, "uefi", "usb")

        command = self.qemu.call_args.args[0]
        self.assertIn("usb-storage,drive=installer_usb,bootindex=1", command)
        self.assertIn("readonly=on", command[command.index("-drive") + 1])
        self.assertNotIn("-cdrom", command)
        self.assert_offline_default_boot(command)
        result = self.args.output / "usb" / "uefi"
        self.assertFalse((result / "serial.log").exists())
        with Image.open(result / "installer-screen.png") as observed:
            self.assertEqual(observed.tobytes(), frame.tobytes())
        self.quit.assert_called_once()

    def test_a_blank_graphical_console_fails_even_with_the_old_serial_markers(self):
        frame = Image.new("RGB", (640, 480))
        self.probe.frame = Mock(return_value=frame)
        result = self.args.output / "optical" / "bios"

        def start(*args, **kwargs):
            (result / "serial.log").write_text(
                "Mounted ReliefOS installation medium\n[installer.elf] page=0\n")
            return process

        process = self.qemu.return_value
        self.qemu.side_effect = start
        self.args.timeout = 0.25

        with self.assertRaisesRegex(AssertionError, "bios installer language page from optical"):
            harness.boot_installer(self.args, "bios", "optical")

        command = self.qemu.call_args.args[0]
        self.assertEqual(command[command.index("-cdrom") + 1], str(self.args.iso))
        self.assertEqual(command[command.index("-boot") + 1], "order=d")
        self.assert_offline_default_boot(command)
        with Image.open(result / "installer-screen.png") as observed:
            self.assertIsNone(observed.getbbox())
        self.quit.assert_called_once()

    def test_refuses_an_occupied_monitor_path(self):
        token = UUID("12345678-1234-1234-1234-123456789abc")
        socket_path = self.args.output / f".reliefos-installer-{token.hex[:12]}.sock"
        socket_path.touch()
        with patch.dict(harness.os.environ, RELIEFOS_QMP_DIR=str(self.args.output)), \
                patch.object(harness.uuid, "uuid4", return_value=token):
            with self.assertRaisesRegex(ValueError, "RELIEFOS_QMP_DIR"):
                harness.boot_installer(self.args, "bios", "optical")
        self.assertTrue(socket_path.exists())
        self.qemu.assert_not_called()


if __name__ == "__main__":
    unittest.main()
