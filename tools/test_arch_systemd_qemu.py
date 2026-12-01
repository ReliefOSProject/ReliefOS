#!/usr/bin/env python3
"""Boot the Arch disk through GRUB, dracut and systemd on BIOS and UEFI."""
import argparse
from contextlib import contextmanager
import io
import json
import os
from pathlib import Path
import re
import subprocess
import time
import uuid

from PIL import Image

from qmp_terminal_smoke import text_keys
from test_installer_accounts_qemu import Probe as AccountProbe
from test_installer_window_qemu import firmware_arguments, qemu_acceleration

ROOT = Path(__file__).resolve().parents[1]


class Probe(AccountProbe):
    def text(self, text):
        """Enter GRUB commands with enough time for each key release."""
        punctuation = {";": "semicolon", "(": "shift-9", ")": "shift-0",
                       "<": "shift-comma", ">": "shift-dot", "$": "shift-4", "?": "shift-slash",
                       "'": "apostrophe", '"': "shift-apostrophe", "!": "shift-1"}
        for character in text:
            key = punctuation.get(character, text_keys(character)[0])
            self.command("human-monitor-command", {"command-line": f"sendkey {key} 20"})
            time.sleep(.06)

    def screenshot(self, name):
        """Keep polling frames in memory and remove the temporary QMP image."""
        path = self.output / "frame.ppm"
        try:
            self.command("screendump", {"filename": str(path)})
            with Image.open(path) as source:
                return source.convert("RGB")
        finally:
            path.unlink(missing_ok=True)

    def screen_text(self):
        frame = self.screenshot("poll")
        stream = io.BytesIO()
        frame.resize((frame.width * 2, frame.height * 2)).save(stream, format="PNG")
        return subprocess.check_output(
            ["tesseract", "stdin", "stdout", "--psm", "6"], input=stream.getvalue(),
            stderr=subprocess.DEVNULL).decode(errors="replace")


def wait_for(process, predicate, description, timeout):
    """Require fresh observations before a bounded deadline."""
    deadline = time.monotonic() + timeout
    while time.monotonic() < deadline:
        if process.poll() is not None:
            raise RuntimeError(f"QEMU exited before {description}: {process.returncode}")
        if predicate():
            return
        time.sleep(.2)
    raise AssertionError(f"Timed out waiting for {description}")


def serial_text(serial):
    return serial.read_text(errors="replace") if serial.exists() else ""


def create_overlay(backing, overlay, *, backing_format=None):
    """Fork an immutable build artifact or installer target into a test disk."""
    if backing_format is None:
        info = json.loads(subprocess.check_output(
            ["qemu-img", "info", "--output=json", str(backing)], cwd=ROOT, text=True))
        backing_format = info.get("format")
        if backing_format not in ("raw", "qcow2"):
            raise ValueError(f"Unsupported test disk format: {backing_format} ({backing})")
    subprocess.run(["qemu-img", "create", "-q", "-f", "qcow2", "-F", backing_format,
                    "-b", str(backing), str(overlay)], cwd=ROOT, check=True)


@contextmanager
def boot(args, firmware, output, fixture, *, overlay=None):
    """Boot with a private overlay and capture a screenshot only when requested."""
    output.mkdir()
    temporary_overlay = overlay is None
    if temporary_overlay:
        overlay = output / "disk.qcow2"
        create_overlay(args.disk, overlay)
    qmp = Path(os.environ.get("RELIEFOS_QMP_DIR", ROOT.parent)).resolve() / (
        ".reliefos-arch-" + uuid.uuid4().hex[:12] + ".sock")
    if qmp.exists() or len(os.fsencode(qmp)) >= 104:
        raise ValueError("Choose an available short RELIEFOS_QMP_DIR on the project filesystem")
    serial = output / "serial.log"
    command = [os.environ.get("QEMU", "qemu-system-x86_64"), *qemu_acceleration(args.accel),
               "-machine", "q35", "-m", "4096", "-smp", "2",
               *firmware_arguments(firmware, args.firmware_image),
               "-display", "none", "-serial", f"file:{serial}",
               "-qmp", f"unix:{qmp},server=on,wait=off",
               "-device", "VGA,xres=1280,yres=800",
               "-drive", f"file={overlay},format=qcow2,if=none,id=root",
               "-device", "ide-hd,drive=root,bus=ide.0,bootindex=1",
               "-drive", f"file={fixture},format=raw,if=none,id=checks,readonly=on",
               "-device", "virtio-blk-pci,drive=checks",
               "-netdev", "user,id=net0,ipv4=on,ipv6=on", "-device", "e1000,netdev=net0",
               "-no-reboot", "-no-shutdown"]
    (output / "command.json").write_text(json.dumps(command, indent=2) + "\n")
    probe = None
    with (output / "qemu.log").open("w") as log:
        process = subprocess.Popen(command, cwd=ROOT, stdout=log, stderr=log)
        try:
            wait_for(process, qmp.exists, "QMP socket", 15)
            probe = Probe(qmp, output)
            yield probe, serial, process
        finally:
            try:
                if probe and args.screenshot and process.poll() is None:
                    temporary = args.screenshot.with_suffix(".pending.png")
                    probe.screenshot("latest").save(temporary)
                    temporary.replace(args.screenshot)
                    print(f"Latest screenshot: {args.screenshot}", flush=True)
            finally:
                if probe:
                    probe.close()
                if process.poll() is None:
                    process.terminate()
                    try:
                        process.wait(timeout=5)
                    except subprocess.TimeoutExpired:
                        process.kill()
                        process.wait()
                qmp.unlink(missing_ok=True)
                if temporary_overlay:
                    overlay.unlink(missing_ok=True)


def launch_system(args, firmware, probe, serial, process, *, previous=False,
                  extra_arguments="", action="systemd", direct_root=False):
    """Boot checked production slot metadata and the disposable guest checks."""
    wait_for(process, lambda: re.search(r"ReliefOS|Advanced options", probe.screen_text()),
                 "GRUB menu", args.timeout)
    probe.key("c")
    selection = ["reliefos_prepare_boot"]
    if previous:
        selection = [
            "set reliefos_kernel=$reliefos_previous_directory/kernel.sys",
            "set reliefos_initramfs=$reliefos_previous_directory/initramfs.cpio",
            "set reliefos_selected=$reliefos_previous_slot",
            "set reliefos_selected_generation=$reliefos_previous_generation",
            "set reliefos_selected_initramfs=$reliefos_previous_initramfs",
        ]
    root_policy = "$reliefos_root_policy " if direct_root else ""
    for line in (
            "terminal_output gfxterm serial",
            *selection,
            f"multiboot2 $reliefos_kernel root=$reliefos_root {root_policy}log=screen,serial "
            "reliefos.boot_slot=$reliefos_selected "
            "reliefos.boot_generation=$reliefos_selected_generation "
            "reliefos.boot_initramfs=$reliefos_selected_initramfs "
            "systemd.mount-extra=/dev/vda:/run/archcheck:vfat:ro "
            "systemd.unit=kernel-command-line.target "
            "systemd.run=/run/archcheck/entry.sh "
            "systemd.run_success_action=none systemd.run_failure_action=none "
            f"reliefos.test={action} "
            "rd.systemd.debug_shell=tty1 rd.systemd.mask=getty@tty1.service "
            "rd.systemd.mask=emergency.service " + extra_arguments,
            "module2 $reliefos_initramfs initramfs",
            "set gfxpayload=keep",
            "boot",
    ):
        probe.text(line)
        probe.key("ret")
    pid1 = "/sbin/init" if direct_root else "/init"
    wait_for(process, lambda: f"PID 1 path={pid1} " in serial_text(serial),
                 "systemd PID 1", args.timeout)
    expected = "UEFI" if firmware == "uefi" else "legacy"
    text = serial_text(serial)
    assert f"[boot] firmware={expected}" in text, "Unexpected firmware entry"
    root_source = "direct ext4" if direct_root else "initramfs"
    assert re.search(rf"\[boot\] selecting root source={root_source}(?:\s|$)", text), "Unexpected initial root"
    wait_for(process, lambda: re.search(
            r"Startup finished in|Reached target .*Graphical Interface|Failed to mount",
            serial_text(serial)),
                 "systemd startup", args.timeout)
    if "Failed to mount" in serial_text(serial):
        probe.text("journalctl -b -u sysroot.mount --no-pager > /dev/console")
        probe.key("ret")
        probe.text("cat /run/systemd/generator/sysroot.mount > /dev/console")
        probe.key("ret")
        raise AssertionError("Initrd mount failed; see serial.log diagnostics")


def verify(args, firmware, output, fixture):
    with boot(args, firmware, output, fixture) as (probe, serial, process):
        launch_system(args, firmware, probe, serial, process, direct_root=args.direct_root)
        wait_for(process, lambda: "[arch-systemd] report complete failures=0" in serial_text(serial)
                 or "[arch-systemd] failed line=" in serial_text(serial)
                 or "[arch-test] failed" in serial_text(serial),
                 "real ext4/systemd checks", args.timeout)
        text = serial_text(serial)
        assert "[arch-systemd] failed line=" not in text, "Guest checks failed"
        assert "[arch-test] failed" not in text, "Guest entry failed"
        assert "KERNEL PANIC" not in text and "Kernel Panic" not in text, "Kernel panic"
        probe.key("ctrl-alt-f1")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--disk", type=Path, required=True)
    parser.add_argument("--output", type=Path, required=True)
    parser.add_argument("--screenshot", type=Path)
    parser.add_argument("--firmwares", default="bios,uefi")
    parser.add_argument("--firmware-image", type=Path)
    parser.add_argument("--accel", choices=("auto", "kvm", "tcg"), default="auto")
    parser.add_argument("--direct-root", action="store_true",
                        help="require the GRUB direct ext4 boot path")
    parser.add_argument("--timeout", type=int, default=180)
    args = parser.parse_args()
    args.disk = args.disk.resolve(strict=True)
    args.output = args.output.resolve()
    args.output.mkdir(parents=True, exist_ok=False)
    if args.screenshot:
        args.screenshot = args.screenshot.resolve()
        args.screenshot.parent.mkdir(parents=True, exist_ok=True)
    firmwares = args.firmwares.split(",")
    if any(firmware not in ("bios", "uefi") for firmware in firmwares):
        parser.error("--firmwares must contain bios and/or uefi")
    fixture = args.output / "checks.fat"
    with fixture.open("xb") as stream:
        stream.truncate(64 * 1024**2)
    results = []
    try:
        subprocess.run(["mkfs.fat", "-F", "32", str(fixture)], cwd=ROOT, check=True)
        subprocess.run(["mcopy", "-i", str(fixture),
                        str(ROOT / "tests/integration/arch-systemd-boot.sh"), "::/check.sh"],
                       cwd=ROOT, check=True)
        subprocess.run(["mcopy", "-i", str(fixture),
                        str(ROOT / "tests/integration/arch-systemd-entry.sh"), "::/entry.sh"],
                       cwd=ROOT, check=True)
        for firmware in firmwares:
            record = {"firmware": firmware, "passed": False}
            try:
                verify(args, firmware, args.output / firmware, fixture)
                record["passed"] = True
            except Exception as error:
                record["error"] = str(error)
            results.append(record)
            print(json.dumps(record), flush=True)
            (args.output / "results.json").write_text(json.dumps(results, indent=2) + "\n")
    finally:
        fixture.unlink(missing_ok=True)
    return 0 if results and all(record["passed"] for record in results) else 1


if __name__ == "__main__":
    raise SystemExit(main())
