"""Boot the signed online installer ISO and check that its live session starts."""

import argparse
import os
from pathlib import Path
import re
import subprocess

from test_arch_systemd_qemu import ROOT, firmware_arguments, qemu_acceleration, serial_text, wait_for


def installer_started(serial_output):
    """Recognize the mounted installer medium and the first graphical page."""
    text = re.sub(r"\x1b\[[0-?]*[ -/]*[@-~]", "", serial_output).lower()
    return ("mounted reliefos installation medium" in text and
            "[installer.elf] page=0" in text)


def boot_installer(args, firmware):
    """Require systemd to mount the boot medium and launch the installer service."""
    output = args.output / firmware
    output.mkdir(parents=True, exist_ok=True)
    serial = output / "serial.log"
    serial.unlink(missing_ok=True)
    command = [
        os.environ.get("QEMU", "qemu-system-x86_64"), *qemu_acceleration(args.accel),
        "-machine", "q35", "-m", "4096", "-smp", "2",
        *firmware_arguments(firmware, args.firmware_image),
        "-display", "none", "-serial", f"file:{serial}",
        "-cdrom", str(args.iso), "-boot", "order=d",
        "-netdev", "user,id=net0", "-device", "e1000,netdev=net0",
        "-no-reboot", "-no-shutdown",
    ]
    with (output / "qemu.log").open("w") as log:
        process = subprocess.Popen(command, cwd=ROOT, stdout=log, stderr=log)
        try:
            wait_for(process, lambda: installer_started(serial_text(serial)),
                     f"{firmware} online installer", args.timeout)
        finally:
            if process.poll() is None:
                process.terminate()
                try:
                    process.wait(timeout=5)
                except subprocess.TimeoutExpired:
                    process.kill()
                    process.wait(timeout=5)
    print(f"{firmware}: systemd mounted the ISO and started the installer")


def main():
    """Run the requested firmware smoke checks with separate serial logs."""
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--iso", required=True, type=lambda value: Path(value).resolve(strict=True))
    parser.add_argument("--output", required=True, type=lambda value: Path(value).resolve())
    parser.add_argument("--firmware", choices=("bios", "uefi", "both"), default="both")
    parser.add_argument("--firmware-image", type=Path)
    parser.add_argument("--accel", choices=("auto", "kvm", "tcg"), default="auto")
    parser.add_argument("--timeout", type=int, default=240)
    args = parser.parse_args()
    firmwares = ("bios", "uefi") if args.firmware == "both" else (args.firmware,)
    for firmware in firmwares:
        boot_installer(args, firmware)


if __name__ == "__main__":
    main()
