#!/usr/bin/env python3
"""Boot the Arch disk through GRUB, dracut and systemd on BIOS and UEFI."""
import argparse
from concurrent.futures import ThreadPoolExecutor
from contextlib import contextmanager
import io
import json
import os
from pathlib import Path
import re
import subprocess
import sys
import time
import uuid

from PIL import Image

from qmp_terminal_smoke import text_keys
from kernel_log import component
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


def screen_text(frame):
    """Recognize a captured screen, or allow a fresh sample after a timeout."""
    stream = io.BytesIO()
    frame.resize((frame.width * 2, frame.height * 2)).save(stream, format="PNG")
    try:
        return subprocess.check_output(
            ["tesseract", "stdin", "stdout", "--psm", "6"], input=stream.getvalue(),
            env={**os.environ, "OMP_THREAD_LIMIT": "1"},
            stderr=subprocess.DEVNULL, timeout=15).decode(errors="replace")
    except subprocess.TimeoutExpired as error:
        print(f"[arch-systemd] GRUB OCR timed out after {error.timeout}s; resampling",
              file=sys.stderr, flush=True)
        return ""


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
        if backing_format not in ("raw", "qcow2", "vmdk"):
            raise ValueError(f"Unsupported test disk format: {backing_format} ({backing})")
    subprocess.run(["qemu-img", "create", "-q", "-f", "qcow2", "-F", backing_format,
                    "-b", str(backing), str(overlay)], cwd=ROOT, check=True)


@contextmanager
def boot(args, firmware, output, fixture, *, overlay=None):
    """Start paused with a private overlay until the probe can intercept GRUB."""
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
               "-machine", "q35", "-m", str(getattr(args, "memory", 4096)),
               "-smp", str(getattr(args, "cpus", 2)),
               *firmware_arguments(firmware, args.firmware_image),
               "-display", "none", "-monitor", "none", "-serial", f"file:{serial}",
               "-qmp", f"unix:{qmp},server=on,wait=off", "-S",
               "-device", "VGA,xres=1280,yres=800",
               "-drive", f"file={overlay},format=qcow2,if=none,id=root",
               # systemd checks a command-line-mounted block filesystem before
               # mounting it read-only. Let fsck write to a temporary overlay.
               "-drive", f"file={fixture},format=raw,if=none,id=checks,snapshot=on",
               # Put the fixture after the root disk so OVMF connects its VirtIO driver.
               "-device", "virtio-blk-pci,drive=checks,bootindex=2",
               "-no-reboot", "-no-shutdown"]
    if getattr(args, "root_bus", "ahci") == "virtio":
        command += ["-device", "virtio-blk-pci,drive=root,bootindex=1"]
    else:
        command += ["-device", "ide-hd,drive=root,bus=ide.0,bootindex=1"]
    for index, (bus, image) in enumerate(getattr(args, "data_disk", ())):
        drive = f"scratch{index}"
        command += ["-drive", f"file={image},format=raw,if=none,id={drive}"]
        if bus == "nvme":
            command += ["-device", f"nvme,drive={drive},serial={drive}"]
        elif bus == "ahci":
            command += ["-device", f"ich9-ahci,id={drive}-controller",
                        "-device", f"ide-hd,drive={drive},bus={drive}-controller.0"]
        else:
            command += ["-device", f"virtio-blk-pci,drive={drive}"]
    devices = getattr(args, "network_device", ()) or ("e1000",)
    for index, model in enumerate(devices):
        network = (f"user,id=net{index},net=10.0.{index + 2}.0/24,"
                   f"dhcpstart=10.0.{index + 2}.15,ipv6-prefix=fec{index}::")
        command += ["-netdev", network, "-device", f"{model},netdev=net{index},id=nic{index},mac=52:54:00:a1:00:{index:02x}"]
    (output / "command.json").write_text(json.dumps(command, indent=2) + "\n")
    probe = None
    with (output / "qemu.log").open("w") as log:
        process = subprocess.Popen(command, cwd=ROOT, stdin=subprocess.DEVNULL,
                                   stdout=log, stderr=subprocess.STDOUT)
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


def stage_grub_boot(fixture, *, previous=False, extra_arguments="", action="systemd"):
    """Place the full boot commands on the private FAT disk before opening it in QEMU."""
    selection = ["reliefos_prepare_boot"]
    if previous:
        selection = [
            "set reliefos_kernel=$reliefos_previous_directory/rntImage",
            "set reliefos_initramfs=$reliefos_previous_directory/initramfs.cpio",
            "set reliefos_selected=$reliefos_previous_slot",
            "set reliefos_selected_generation=$reliefos_previous_generation",
            "set reliefos_selected_initramfs=$reliefos_previous_initramfs",
        ]
    commands = (
            *selection,
            f"multiboot2 $reliefos_kernel root=$reliefos_root log=screen,serial "
            "reliefos.boot_slot=$reliefos_selected "
            "reliefos.boot_generation=$reliefos_selected_generation "
            "reliefos.boot_initramfs=$reliefos_selected_initramfs "
            "systemd.mount-extra=/dev/vda:/run/archcheck:vfat:ro "
            "systemd.unit=kernel-command-line.target "
            "systemd.run=/run/archcheck/entry.sh "
            "systemd.run_success_action=none systemd.run_failure_action=none "
            f"reliefos.test={action} {extra_arguments}",
            "module2 --nounzip $reliefos_initramfs initramfs",
            "set gfxpayload=keep",
            "boot",
    )
    subprocess.run(["mcopy", "-o", "-i", str(fixture), "-", "::/reliefos-qa.cfg"],
                   input=("\n".join(commands) + "\n").encode("ascii"), cwd=ROOT, check=True)


def require_grub(serial):
    if re.search(component("reliefnt") + "GRUB handoff ok", serial_text(serial)):
        raise AssertionError(f"GRUB started the default boot before the test could take control; see {serial}")


def wait_grub_menu(probe, serial, process, timeout):
    """Cancel GRUB's autoboot while the host recognizes the VGA menu."""
    probe.command("cont")
    with ThreadPoolExecutor(max_workers=1) as ocr:
        frame = None

        def menu_ready():
            nonlocal frame
            require_grub(serial)
            # A navigation key cancels the countdown. Keep sending it while
            # OCR is pending: an already captured menu may be seconds old.
            probe.key("home")
            if frame is not None:
                if not frame.done():
                    return False
                if re.search(r"Advanced\s+options|Select an operating system", frame.result(), re.I):
                    return True
            frame = ocr.submit(screen_text, probe.screenshot("menu"))
            return False

        wait_for(process, menu_ready, "GRUB menu", timeout)


def select_serial_diagnostics(probe, serial, process, timeout):
    """Boot the advanced entry with detailed serial logs and no splash."""
    wait_grub_menu(probe, serial, process, timeout)
    for key in ("down", "ret", "down", "ret"):
        probe.key(key)


def open_grub_prompt(probe, serial, process, timeout):
    """Open the command prompt after detecting the boot menu."""
    wait_grub_menu(probe, serial, process, timeout)
    probe.key("c")

    def prompt_ready():
        require_grub(serial)
        return re.search(r"\bgrub\s*>", screen_text(probe.screenshot("prompt")), re.I)

    wait_for(process, prompt_ready, "GRUB command prompt", timeout)


def launch_system(args, firmware, probe, serial, process):
    """Load the private boot script from FAT using short GRUB console commands."""
    open_grub_prompt(probe, serial, process, args.timeout)

    def enter_command(line, *, expect_prompt=True):
        offset = serial.stat().st_size if serial.exists() else 0
        probe.text(line)
        probe.key("ret")
        if expect_prompt:
            def prompt_returned():
                if not serial.exists():
                    return False
                with serial.open("rb") as console:
                    console.seek(offset)
                    reply = console.read()
                if b"\rerror:" in reply or b"\nerror:" in reply:
                    raise AssertionError(f"GRUB failed to run {line.split()[0]}; see {serial}")
                return b"grub>" in reply
            wait_for(process, prompt_returned, f"GRUB prompt after {line.split()[0]}", args.timeout)

    enter_command("terminal_output gfxterm serial")
    enter_command("search --no-floppy --file --set=qa /reliefos-qa.cfg")
    enter_command("source ($qa)/reliefos-qa.cfg", expect_prompt=False)
    wait_for(process, lambda: "PID 1 path=/init " in serial_text(serial),
                 "systemd PID 1", args.timeout)
    expected = "UEFI" if firmware == "uefi" else "legacy"
    text = serial_text(serial)
    assert re.search(component("boot") + f"firmware={expected}", text), "Unexpected firmware entry"
    assert re.search(component("boot") + r"selecting root source=initramfs(?:\s|$)", text), "Unexpected initial root"
    failure = r"Failed to mount [^\r\n]*(?:/sysroot|/boot|/run/archcheck)|Timed out waiting for device"
    wait_for(process, lambda: re.search(
            r"\[arch-test\] (?:target=(?:graphical|multi-user)\.target active|failed\b)|" + failure,
            serial_text(serial)),
                 "systemd startup", args.timeout)
    if match := re.search(r"(?:\[arch-test\] failed\b|" + failure + r")[^\r\n]*",
                          serial_text(serial)):
        raise AssertionError(f"{match.group()}; see {serial}")


def verify(args, firmware, output, fixture):
    stage_grub_boot(fixture)
    with boot(args, firmware, output, fixture) as (probe, serial, process):
        launch_system(args, firmware, probe, serial, process)
        if getattr(args, "cycle_link", None) is not None:
            wait_for(process, lambda: "[ethernet-qa] ready for link down" in serial_text(serial),
                     "Ethernet link-down request", args.timeout)
            name = f"nic{args.cycle_link}"
            probe.command("set_link", {"name": name, "up": False})
            wait_for(process, lambda: "[ethernet-qa] link down" in serial_text(serial),
                     "guest observed carrier loss", args.timeout)
            probe.command("set_link", {"name": name, "up": True})
        marker = ("[arch-test] custom checks complete" if getattr(args, "guest_check", None)
                  else "[arch-systemd] report complete failures=0")
        wait_for(process, lambda: marker in serial_text(serial)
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
    parser.add_argument("--timeout", type=int, default=180)
    parser.add_argument("--cpus", type=int, default=2)
    parser.add_argument("--memory", type=int, default=4096, help="guest memory in MiB")
    parser.add_argument("--network-device", action="append",
                        choices=("e1000", "e1000e", "rtl8139", "vmxnet3"), default=[])
    parser.add_argument("--root-bus", choices=("ahci", "virtio"), default="ahci")
    parser.add_argument("--data-disk", nargs=2, action="append", default=[],
                        metavar=("BUS", "SCRATCH_RAW"))
    parser.add_argument("--cycle-link", type=int,
                        help="toggle this fixture NIC when the guest requests a carrier test")
    parser.add_argument("--guest-check", type=Path,
                        help="run a trusted shell fixture after the normal boot checks")
    parser.add_argument("--guest-file", action="append", type=Path, default=[],
                        help="copy a probe or fixture into the guest's temporary fixture directory")
    args = parser.parse_args()
    args.disk = args.disk.resolve(strict=True)
    if args.cpus < 1 or args.memory < 128 or len(args.network_device) > 8:
        parser.error("invalid guest resources or too many network devices")
    if args.cycle_link is not None and (not args.guest_check or
                                        not 0 <= args.cycle_link < len(args.network_device)):
        parser.error("--cycle-link requires a guest check and an explicit NIC")
    scratch_disks = set()
    for index, (bus, image) in enumerate(args.data_disk):
        image = Path(image).resolve(strict=True)
        if (bus not in ("ahci", "nvme", "virtio") or not image.is_file() or
                image.samefile(args.disk) or image.stat().st_nlink != 1 or "," in str(image) or image in scratch_disks or
                ROOT / "out" not in image.parents):
            parser.error("--data-disk requires a distinct scratch raw image under out/")
        scratch_disks.add(image)
        args.data_disk[index] = (bus, image)
    if args.guest_file and not args.guest_check:
        parser.error("--guest-file requires --guest-check")
    names = {"entry.sh", "check.sh", "extra.sh"}
    files = []
    for source in args.guest_file:
        name = source.name
        if not re.fullmatch(r"[A-Za-z0-9][A-Za-z0-9._+-]*", name) or name.lower() in names:
            parser.error(f"invalid or duplicate fixture name: {name}")
        names.add(name.lower())
        files.append((source.resolve(strict=True), name))
    if args.guest_check:
        files.append((args.guest_check.resolve(strict=True), "extra.sh"))
    if any(not source.is_file() for source, _ in files):
        parser.error("guest fixtures must be regular files")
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
        for source, name in files:
            subprocess.run(["mcopy", "-i", str(fixture), str(source), "::/" + name],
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
