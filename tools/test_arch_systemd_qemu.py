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

from test_installer_accounts_qemu import Probe as AccountProbe
from test_installer_window_qemu import firmware_arguments, qemu_acceleration

ROOT = Path(__file__).resolve().parents[1]


class Probe(AccountProbe):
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


@contextmanager
def boot(args, firmware, output, fixture):
    """Write only a private overlay and keep one latest system screenshot."""
    output.mkdir()
    overlay = output / "disk.qcow2"
    subprocess.run(["qemu-img", "create", "-q", "-f", "qcow2", "-F", "raw", "-b",
                    str(args.disk), str(overlay)], cwd=ROOT, check=True)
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
                if probe and process.poll() is None:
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
                overlay.unlink(missing_ok=True)


def verify(args, firmware, output, fixture):
    with boot(args, firmware, output, fixture) as (probe, serial, process):
        wait_for(process, lambda: re.search(r"ReliefOS|Advanced options", probe.screen_text()),
                 "GRUB menu", args.timeout)
        probe.key("c")
        # Retain the production slot selection and trial-consumption function.
        # The disposable guest alone enables a root debug shell on VT6.
        for line in (
            "terminal_output console serial",
            "reliefos_prepare_boot",
            "multiboot2 $reliefos_kernel root=$reliefos_root log=screen,serial "
            "reliefos.boot_slot=$reliefos_selected "
            "reliefos.boot_generation=$reliefos_selected_generation "
            "reliefos.boot_initramfs=$reliefos_selected_initramfs "
            "systemd.debug_shell=tty6 systemd.mask=getty@tty6.service "
            "rd.systemd.debug_shell=tty1 rd.systemd.mask=getty@tty1.service "
            "rd.systemd.mask=emergency.service",
            "module2 $reliefos_initramfs initramfs",
            "set gfxpayload=keep",
            "boot",
        ):
            probe.text(line)
            probe.key("ret")
        wait_for(process, lambda: "PID 1 path=/init" in serial_text(serial),
                 "dracut PID 1", args.timeout)
        expected = "UEFI" if firmware == "uefi" else "legacy"
        text = serial_text(serial)
        assert f"[boot] firmware={expected}" in text, "Unexpected firmware entry"
        assert "[boot] selecting root source=initramfs" in text, "Initramfs was bypassed"
        wait_for(process, lambda: "Startup finished in" in serial_text(serial)
                 or "Failed to mount" in serial_text(serial),
                 "systemd startup", args.timeout)
        if "Failed to mount" in serial_text(serial):
            probe.text("journalctl -b -u sysroot.mount --no-pager > /dev/console")
            probe.key("ret")
            probe.text("cat /run/systemd/generator/sysroot.mount > /dev/console")
            probe.key("ret")
            raise AssertionError("Initrd mount failed; see serial.log diagnostics")
        probe.key("ctrl-alt-f6")
        wait_for(process, lambda: "#" in probe.screen_text(), "VT6 debug shell", 20)
        probe.text("mkdir -p /run/archcheck; mount -t vfat -o ro /dev/vda /run/archcheck && bash /run/archcheck/check.sh")
        probe.key("ret")
        wait_for(process, lambda: "[arch-systemd] report complete failures=0" in serial_text(serial)
                 or "[arch-systemd] failed line=" in serial_text(serial),
                 "real ext4/systemd checks", args.timeout)
        text = serial_text(serial)
        assert "[arch-systemd] failed line=" not in text, "Guest checks failed"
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
    parser.add_argument("--timeout", type=int, default=180)
    args = parser.parse_args()
    args.disk = args.disk.resolve(strict=True)
    args.output = args.output.resolve()
    args.output.mkdir(parents=True, exist_ok=False)
    args.screenshot = (args.screenshot or args.output / "systemd-screen-latest.png").resolve()
    args.screenshot.parent.mkdir(parents=True, exist_ok=True)
    firmwares = args.firmwares.split(",")
    if any(firmware not in ("bios", "uefi") for firmware in firmwares):
        parser.error("--firmwares must contain bios and/or uefi")
    fixture = args.output / "checks.fat"
    with fixture.open("xb") as stream:
        stream.truncate(8 * 1024**2)
    results = []
    try:
        subprocess.run(["mkfs.fat", str(fixture)], cwd=ROOT, check=True)
        subprocess.run(["mcopy", "-i", str(fixture),
                        str(ROOT / "tests/integration/arch-systemd-boot.sh"), "::/check.sh"],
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
