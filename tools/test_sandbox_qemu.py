#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
"""Run the native sandbox probe in a disposable diskless ReliefNT guest."""

import argparse
import os
from pathlib import Path
import shutil
import subprocess
import uuid

from qemu_control import qmp_quit
from test_installer_window_qemu import wait_log

ROOT = Path(__file__).resolve().parents[1]
INIT = """#!/bin/busybox sh
export PATH=/bin:/usr/bin
exec >/dev/ttyS0 2>&1
busybox mount -t proc proc /proc
export TMPDIR=/tmp
/landlock-probe
status=$?
printf '[sandbox-qa] DONE status=%d\\n' "$status"
busybox poweroff -f
"""


def run(command, **kwargs):
    """Run a scoped image helper and propagate failures."""
    subprocess.run(command, check=True, cwd=kwargs.pop("cwd", ROOT), **kwargs)


def boot_iso(kernel, probe, output):
    """Package an existing kernel and static native probe without a guest disk."""
    root = output / "initramfs"
    for directory in ("usr/bin", "usr/lib", "dev", "proc", "sys", "run", "tmp"):
        (root / directory).mkdir(parents=True, exist_ok=True)
    for name, target in (("bin", "usr/bin"), ("lib", "usr/lib"), ("lib64", "usr/lib")):
        (root / name).symlink_to(target)
    busybox = shutil.which("busybox")
    if busybox is None:
        raise FileNotFoundError("a static busybox is required")
    shutil.copy2(busybox, root / "usr/bin/busybox")
    shutil.copy2(probe, root / "landlock-probe")
    (root / "init").write_text(INIT, encoding="ascii")
    (root / "init").chmod(0o755)
    boot = output / "iso/boot"
    (boot / "grub").mkdir(parents=True)
    shutil.copy2(kernel, boot / "kernel.sys")
    (boot / "grub/grub.cfg").write_text(
        "set timeout=0\nserial --unit=0 --speed=115200\nterminal_output serial\n"
        "menuentry 'ReliefNT sandbox QA' {\n"
        "    multiboot2 /boot/kernel.sys root=/ rdinit=/init log=serial\n"
        "    module2 /boot/guest.cpio initramfs\n}\n", encoding="ascii")
    names = [".", *sorted(str(path.relative_to(root)) for path in root.rglob("*"))]
    with (boot / "guest.cpio").open("wb") as archive:
        run(["cpio", "--quiet", "--null", "-o", "--format=newc", "--owner=0:0"],
            cwd=root, input=("\0".join(names) + "\0").encode(), stdout=archive)
    image = output / "sandbox.iso"
    with (output / "image.log").open("w") as log:
        run(["grub-mkrescue", "-o", image, boot.parent], stdout=log, stderr=log)
    return image


def main():
    """Boot one owned VM, require probe success and keep all diagnostic logs."""
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--kernel", type=Path, required=True)
    parser.add_argument("--probe", type=Path, required=True)
    parser.add_argument("--output", type=Path, required=True)
    parser.add_argument("--accel", choices=("kvm", "tcg"),
                        default="kvm" if os.access("/dev/kvm", os.R_OK | os.W_OK) else "tcg")
    args = parser.parse_args()
    output = args.output.resolve()
    output.mkdir(parents=True, exist_ok=False)
    image = boot_iso(args.kernel.resolve(), args.probe.resolve(), output)
    serial = output / "serial.log"
    qmp = ROOT.parent / f".reliefos-qmp-sandbox-{uuid.uuid4().hex[:10]}.sock"
    command = ["qemu-system-x86_64", "-machine", f"pc,accel={args.accel}",
               "-cpu", "host" if args.accel == "kvm" else "max", "-m", "512", "-smp", "2",
               "-display", "none", "-monitor", "none", "-nic", "none", "-no-reboot",
               "-serial", f"file:{serial}", "-qmp", f"unix:{qmp},server=on,wait=off",
               "-cdrom", image, "-boot", "d"]
    try:
        with (output / "qemu.log").open("w") as log:
            with subprocess.Popen(command, cwd=ROOT, stdout=log, stderr=log) as guest:
                try:
                    wait_log(serial, "[sandbox-qa] DONE status=0", guest, timeout=60)
                finally:
                    if guest.poll() is None:
                        qmp_quit(qmp, guest)
    finally:
        qmp.unlink(missing_ok=True)
    print(f"PASS QEMU sandbox native probe, logs in {output}")


if __name__ == "__main__":
    main()
