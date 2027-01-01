"""Boot the offline installer ISO without a NIC and check its live session."""

import argparse
import os
from pathlib import Path
import subprocess
import uuid

from qemu_control import qmp_quit
from test_arch_systemd_qemu import ROOT, Probe, wait_for
from test_installer_window_qemu import firmware_arguments, qemu_acceleration


def boot_installer(args, firmware, media):
    """Observe the default GUI after systemd has validated the boot medium."""
    output = args.output / media / firmware
    output.mkdir(parents=True, exist_ok=True)
    serial = output / "serial.log"
    serial.unlink(missing_ok=True)
    screenshot = output / "installer-screen.png"
    screenshot.unlink(missing_ok=True)
    qmp = Path(os.environ.get("RELIEFOS_QMP_DIR", ROOT.parent)).resolve() / (
        ".reliefos-installer-" + uuid.uuid4().hex[:12] + ".sock")
    if qmp.exists() or len(os.fsencode(qmp)) >= 104:
        raise ValueError("Choose an available short RELIEFOS_QMP_DIR on the project filesystem")
    command = [
        os.environ.get("QEMU", "qemu-system-x86_64"), *qemu_acceleration(args.accel),
        "-machine", "q35", "-m", str(args.memory_mib), "-smp", "2",
        *firmware_arguments(firmware, args.firmware_image),
        "-display", "none", "-serial", f"file:{serial}", "-monitor", "none",
        "-qmp", f"unix:{qmp},server=on,wait=off",
        "-nic", "none",
        "-no-reboot", "-no-shutdown",
    ]
    if media == "usb":
        command += [
            "-drive", f"if=none,id=installer_usb,format=raw,file={args.iso},readonly=on",
            "-device", "qemu-xhci,id=installer_xhci",
            "-device", "usb-storage,drive=installer_usb,bootindex=1",
        ]
    else:
        command += ["-cdrom", str(args.iso), "-boot", "order=d"]
    with (output / "qemu.log").open("w") as log:
        process = subprocess.Popen(command, cwd=ROOT, stdin=subprocess.DEVNULL, stdout=log, stderr=log)
        probe = None
        frame = None

        def connect():
            nonlocal probe
            try:
                probe = Probe(qmp, output)
            except (FileNotFoundError, ConnectionRefusedError):
                return False
            return True

        def language_page_visible():
            nonlocal frame
            frame = probe.frame("installer-startup")
            return probe.visible_page(frame) == 0

        try:
            wait_for(process, connect,
                     f"{firmware} installer QMP connection from {media}; see {output}", 15)
            # ExecStartPre validates the media before the service launches Xorg.
            # The guest's default /dev/console points to the graphical VT.
            wait_for(process, language_page_visible,
                     f"{firmware} installer language page from {media}; see {output}", args.timeout)
        finally:
            try:
                if frame is not None:
                    frame.save(screenshot)
            finally:
                if probe:
                    probe.close()
                if process.poll() is None:
                    qmp_quit(qmp, process)
                qmp.unlink(missing_ok=True)
    print(f"{firmware}: default graphical installer ready from {media}; screenshot {screenshot}")


def main():
    """Run the requested firmware smoke checks with separate serial logs."""
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--iso", required=True, type=lambda value: Path(value).resolve(strict=True))
    parser.add_argument("--output", required=True, type=lambda value: Path(value).resolve())
    parser.add_argument("--firmware", choices=("bios", "uefi", "both"), default="both")
    parser.add_argument("--media", choices=("optical", "usb", "both"), default="optical")
    parser.add_argument("--firmware-image", type=Path)
    parser.add_argument("--accel", choices=("auto", "kvm", "tcg"), default="auto")
    parser.add_argument("--memory-mib", type=int, default=4096)
    parser.add_argument("--timeout", type=int, default=240)
    args = parser.parse_args()
    firmwares = ("bios", "uefi") if args.firmware == "both" else (args.firmware,)
    media_types = ("optical", "usb") if args.media == "both" else (args.media,)
    for media in media_types:
        for firmware in firmwares:
            boot_installer(args, firmware, media)


if __name__ == "__main__":
    main()
