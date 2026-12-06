#!/usr/bin/env python3
"""Check the real-disk systemd probe is started by the guest boot."""

from concurrent.futures import Future
from contextlib import redirect_stderr
import io
import subprocess
import sys
from pathlib import Path
from tempfile import TemporaryDirectory
from threading import Barrier
from types import SimpleNamespace
import unittest
from unittest.mock import Mock, call, patch

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import test_arch_systemd_qemu as harness
import test_arch_kernel_upgrade_qemu as upgrade


class Probe:
    def __init__(self):
        self.keys = []
        self.commands = []

    def key(self, key):
        self.keys.append(key)

    def text(self, text):
        self.commands.append(text)


class ArchSystemdHarnessTests(unittest.TestCase):
    def launch(self, root_source, **options):
        probe = Probe()
        args = SimpleNamespace(timeout=30)
        process = SimpleNamespace()
        boot_log = f"[boot] firmware=legacy\n[boot] selecting root source={root_source}\n"
        with TemporaryDirectory() as directory:
            serial = Path(directory) / "serial.log"
            serial.write_text(boot_log)
            fixture = Path(directory) / "checks.fat"
            with patch.object(harness.subprocess, "run") as mcopy:
                harness.stage_grub_boot(fixture, **options)
            with (patch.object(harness, "open_grub_prompt"),
                  patch.object(harness, "wait_for")):
                harness.launch_system(args, "bios", probe, serial, process,
                                      direct_root=options.get("direct_root", False))
        self.assertEqual(mcopy.call_args.args[0][-2:], ["-", "::/reliefos-qa.cfg"])
        self.assertEqual(probe.commands, ["terminal_output gfxterm serial",
                                         "search --no-floppy --file --set=qa /reliefos-qa.cfg",
                                         "source ($qa)/reliefos-qa.cfg"])
        self.assertEqual(probe.keys, ["ret", "ret", "ret"])
        commands = mcopy.call_args.kwargs["input"].decode("ascii").splitlines()
        self.assertEqual(commands[-1], "boot")
        return probe, commands

    def test_cancels_grub_autoboot_while_ocr_is_still_pending(self):
        probe = Mock(spec=harness.Probe)
        process = Mock()
        ocr = Future()

        def wait(_, poll, description, __):
            if description == "GRUB menu":
                self.assertFalse(poll())
                probe.key.assert_called_once_with("home")
                self.assertFalse(poll())
                self.assertEqual(probe.key.call_args_list, [call("home"), call("home")])
                ocr.set_result("ReliefOS\nAdvanced options")
                self.assertTrue(poll())
            else:
                self.assertEqual(description, "GRUB command prompt")
                self.assertEqual(probe.key.call_args_list, [call("home")] * 3 + [call("c")])
                self.assertTrue(poll())

        with TemporaryDirectory() as directory:
            serial = Path(directory) / "serial.log"
            with (patch.object(harness, "ThreadPoolExecutor") as pool,
                  patch.object(harness, "screen_text", return_value="Minimal BASH-like editing\ngrub>"),
                  patch.object(harness, "wait_for", side_effect=wait)):
                submit = pool.return_value.__enter__.return_value.submit
                submit.return_value = ocr
                harness.open_grub_prompt(probe, serial, process, 30)
                submit.assert_called_once()
        probe.command.assert_called_once_with("cont")

    def test_retries_ocr_timeouts_in_both_grub_screens(self):
        probe = Mock(spec=harness.Probe)
        probe.screenshot.return_value = harness.Image.new("RGB", (64, 64))
        process = Mock()
        process.poll.return_value = None
        reads = [subprocess.TimeoutExpired("tesseract", 15), b"Advanced options",
                 subprocess.TimeoutExpired("tesseract", 15), b"grub>"]
        with TemporaryDirectory() as directory:
            serial = Path(directory) / "serial.log"
            with (patch.object(harness.subprocess, "check_output", side_effect=reads),
                  redirect_stderr(io.StringIO()) as log):
                harness.open_grub_prompt(probe, serial, process, 10)

        self.assertEqual(probe.screenshot.call_args_list, [call("menu"), call("menu"),
                                                          call("prompt"), call("prompt")])
        self.assertEqual(log.getvalue().count("GRUB OCR timed out"), 2)

    def test_default_kernel_handoff_fails_before_waiting_for_grub_prompt(self):
        probe = Mock(spec=harness.Probe)
        process = Mock()
        process.poll.return_value = None
        with TemporaryDirectory() as directory:
            serial = Path(directory) / "serial.log"
            serial.write_text("[reliefnt] GRUB handoff ok bootloader=GRUB 2.16 cmdline=root=PARTUUID=test\n")
            with self.assertRaisesRegex(AssertionError, "GRUB started the default boot"):
                harness.open_grub_prompt(probe, serial, process, 30)
        probe.key.assert_not_called()

    def test_firmwares_boot_independent_copies_of_one_signed_upgrade(self):
        with TemporaryDirectory() as directory:
            work = Path(directory)
            fixture = work / "checks.fat"
            fixture.write_text("shared seed")
            args = SimpleNamespace(disk=work / "target.qcow2", parallel_firmwares=False)
            with (patch.object(upgrade, "run_phase") as phase,
                  patch.object(upgrade.subprocess, "check_output",
                               return_value='{"format": "qcow2"}'),
                  patch.object(upgrade.subprocess, "run") as run):
                result = upgrade.verify(args, ["bios", "uefi"], work, fixture)

        calls = [call.args for call in phase.call_args_list]
        self.assertEqual([(call[1], call[-1]) for call in calls],
                         [("bios", "upgrade")] +
                         [(firmware, action) for firmware in ("bios", "uefi")
                          for action in ("new", "previous", "unconfirmed", "fallback")])
        self.assertNotEqual(calls[1][-2], calls[5][-2])
        self.assertEqual([item["passed"] for item in result], [True, True])
        commands = [call.args[0] for call in run.call_args_list]
        self.assertEqual(len(commands), 5)
        self.assertEqual(commands[0][commands[0].index("-F") + 1], "qcow2")
        self.assertTrue(all(command[command.index("-b") + 1] == str(calls[0][-2])
                            for command in commands[1:]))

    def test_each_phase_is_started_by_a_boot_service(self):
        probe, commands = self.launch("initramfs", action="upgrade")
        command = next(line for line in commands if line.startswith("multiboot2 "))
        self.assertIn("systemd.mount-extra=/dev/vda:/run/archcheck:vfat:ro", command)
        self.assertIn("systemd.unit=kernel-command-line.target", command)
        self.assertIn("systemd.run=/run/archcheck/entry.sh", command)
        self.assertIn("systemd.run_success_action=none", command)
        self.assertIn("systemd.run_failure_action=none", command)
        self.assertIn("reliefos.test=upgrade", command)
        self.assertNotIn("$reliefos_root_policy", command)
        self.assertNotIn("ctrl-alt-f6", probe.keys)

    def test_parallel_upgrade_boots_use_private_fixtures_and_collect_both_results(self):
        ready = Barrier(2, timeout=2)
        observed = {"bios": [], "uefi": []}

        def run_phase(args, firmware, output, fixture, overlay, action):
            if action == "upgrade":
                self.assertEqual(observed, {"bios": [], "uefi": []})
                return
            self.assertEqual(fixture.read_text(), "shared seed")
            observed[firmware].append((fixture, overlay, action))
            if action == "new":
                ready.wait()
            if firmware == "bios" and action == "fallback":
                raise RuntimeError("BIOS failed")

        with TemporaryDirectory() as directory:
            work = Path(directory)
            fixture = work / "checks.fat"
            fixture.write_text("shared seed")
            args = SimpleNamespace(disk=work / "target.qcow2", parallel_firmwares=True)
            with (patch.object(upgrade, "run_phase", side_effect=run_phase),
                  patch.object(upgrade, "create_overlay")):
                results = upgrade.verify(args, ["bios", "uefi"], work, fixture)

        self.assertEqual(results, [{"firmware": "bios", "passed": False, "error": "BIOS failed"},
                                   {"firmware": "uefi", "passed": True}])
        self.assertEqual(len({checks for boots in observed.values() for checks, _, _ in boots}), 2)
        for boots in observed.values():
            self.assertEqual([action for _, _, action in boots], ["new", "previous", "unconfirmed", "fallback"])
            self.assertEqual(boots[0][1], boots[1][1])
            self.assertEqual(boots[2][1], boots[3][1])
            self.assertNotEqual(boots[0][1], boots[2][1])

    def test_direct_boot_keeps_a_fallback_archive(self):
        _, commands = self.launch("direct ext4 modules=1", direct_root=True)
        command = next(line for line in commands if line.startswith("multiboot2 "))
        self.assertIn("$reliefos_root_policy", command)
        self.assertIn("module2 --nounzip $reliefos_initramfs initramfs", commands)

    def test_upgrade_uses_previous_slot_and_leaves_trial_unconfirmed_when_requested(self):
        _, previous = self.launch("initramfs", action="previous", previous=True)
        self.assertIn("set reliefos_kernel=$reliefos_previous_directory/kernel.sys", previous)
        _, unconfirmed = self.launch("initramfs", action="unconfirmed",
                                     extra_arguments="systemd.mask=reliefos-boot-confirm.service")
        command = next(line for line in unconfirmed if line.startswith("multiboot2 "))
        self.assertIn("reliefos.test=unconfirmed systemd.mask=reliefos-boot-confirm.service", command)


if __name__ == "__main__":
    unittest.main()
