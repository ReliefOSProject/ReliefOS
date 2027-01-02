#!/usr/bin/env python3
"""Unit checks for evidence parsing in test_xorg_vm_qemu.py.

These tests deliberately avoid starting QEMU.  They cover the failure modes
where a broad OCR result or an unrelated log line could make the acceptance
script claim progress that was never observed.
"""
import sys
import unittest
from unittest.mock import Mock, patch
from tempfile import TemporaryDirectory
from pathlib import Path
from PIL import Image, ImageDraw

sys.path.insert(0, str(Path(__file__).resolve().parent))

from test_icewm_interactions_qemu import client_bounds

from test_xorg_qemu import log_check
from test_xorg_vm_qemu import (
    greeter_login, greeter_username, require_vt_handshake,
    session_uid, _session_st_visible, wait_session,
)


class GreeterStageTests(unittest.TestCase):
    def test_ly_user_selector_and_password_are_visible_together(self):
        text = "< reliefos >\nx11 < ReliefOS Desktop >\nlogin < test >\npassword _"
        self.assertEqual(greeter_username(text), "test")
        self.assertEqual(greeter_username(text.replace("test", "root_")), "root")
        self.assertEqual(greeter_username(text.replace("test", "qa_user")), "qa_user")

    def test_getty_or_partial_screen_is_not_a_greeter(self):
        for text in ("reliefos login:\nPassword:", "login < test >\npassword", "",
                     "x11 < ReliefOS Desktop >\nlogin < test >"):
            self.assertIsNone(greeter_username(text))

    @patch("test_xorg_vm_qemu.wait_ly", side_effect=["root", "test"])
    def test_switch_account_then_return_to_password(self, wait):
        probe = Mock()
        greeter_login(probe, Mock())
        self.assertEqual([call.args[0] for call in probe.key.call_args_list],
                         ["up", "right", "down", "ret"])
        probe.text.assert_called_once_with("test")

    @patch("test_xorg_vm_qemu.wait_ly", side_effect=["root", "root"])
    def test_missing_user_does_not_submit_credentials(self, wait):
        probe = Mock()
        with self.assertRaises(AssertionError):
            greeter_login(probe, Mock())
        probe.text.assert_not_called()


class EvidenceTests(unittest.TestCase):
    def test_a_fileman_list_cannot_hide_an_existing_terminal(self):
        class Process:
            def poll(self): return None
        class Display:
            def __init__(self, image): self.image = image
            def frame(self, name): return self.image
        frame = Image.new("RGB", (1920, 1080), "black")
        draw = ImageDraw.Draw(frame)
        draw.rectangle((0, 0, 714, 482), fill=(192, 192, 192))
        draw.rectangle((6, 26, 710, 478), fill="black")
        draw.rectangle((935, 165, 1669, 579), fill="white")
        wait_session(Display(frame), Process(), "desktop", timeout=.05)

    def test_default_st_is_visible_on_a_black_desktop(self):
        frame = Image.new("RGB", (1280, 800), "black")
        draw = ImageDraw.Draw(frame)
        draw.rectangle((0, 0, 711, 481), fill=(192, 192, 192))
        draw.rectangle((4, 4, 707, 21), fill=(0, 0, 128))
        draw.rectangle((6, 26, 705, 477), fill="black")
        draw.text((10, 30), "test@reliefos:~$", fill="white")
        self.assertTrue(_session_st_visible(frame))

    def test_black_background_and_console_text_are_not_a_session_window(self):
        frame = Image.new("RGB", (1280, 800), "black")
        self.assertFalse(_session_st_visible(frame))
        ImageDraw.Draw(frame).text((0, 0), "ReliefOS tty1 login:", fill="white")
        self.assertFalse(_session_st_visible(frame))

    def test_default_st_bounds_follow_move_resize_and_maximize(self):
        for bounds in ((6, 26, 706, 478), (126, 86, 826, 538),
                       (126, 86, 906, 586), (0, 24, 1280, 774)):
            with self.subTest(bounds=bounds):
                left, top, right, bottom = bounds
                frame = Image.new("RGB", (1280, 800), "black")
                draw = ImageDraw.Draw(frame)
                draw.rectangle((max(0, left - 6), max(0, top - 26),
                                right + 5, bottom + 3), fill=(192, 192, 192))
                draw.rectangle((left, top, right - 1, bottom - 1), fill="black")
                draw.text((left + 4, top + 4), "test@reliefos:~$", fill="white")
                # The native frame can join a thin black strip beside the title
                # to the client. Geometry must exclude that frame fringe.
                draw.line((left, max(1, top - 20), left, top), fill="black")
                self.assertEqual(client_bounds(frame), bounds)
        self.assertIsNone(client_bounds(Image.new("RGB", (1280, 800), "black")))

    def test_vt_evidence_requires_process_handshake(self):
        trace = "\n".join([
            "VT mode vt=1 mode=1 relsig=10 acqsig=12",
            "VT graphics vt=1 enabled=1",
            "VT switch request 1 -> 2",
            "VT release signal sent for vt=1",
            "VT active 2 graphics=0",
            "VT switch request 2 -> 1",
            "VT active 1 graphics=1",
            "VT acquire signal sent for vt=1",
        ])
        require_vt_handshake(trace)
        with self.assertRaises(AssertionError):
            require_vt_handshake("VT active 2 graphics=0")

    def test_session_uid_require_same_non_root_uid(self):
        processes = " 1000 742 ? icewm\n 1000 747 ? st\n"
        self.assertEqual(session_uid(processes), "1000")
        for bad in (processes.replace("1000", "0"), processes.replace("1000", "1050", 1),
                    "1000 733 tty1 icewm-session\n1000 747 ? st\n"):
            with self.assertRaises(AssertionError):
                session_uid(bad)

    def test_ly_log_requires_order_and_rejects_secrets(self):
        log = "validating account\nsetting vt to vt1\nicewm and st uid=1000\nlogged out\n"
        with TemporaryDirectory() as root:
            path = Path(root) / "evidence"
            path.write_text(log)
            self.assertEqual(log_check(path), [])
            for bad in (log.replace("1000", "0"), log.replace("logged out", ""),
                        "logged out\n" + log.split("logged out")[0], log + "executing: xauth"):
                path.write_text(bad)
                self.assertTrue(log_check(path))


if __name__ == "__main__":
    unittest.main()
