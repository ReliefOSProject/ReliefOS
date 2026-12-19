#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
"""Run ReliefNT's native splice probe in an owned diskless system image."""

import argparse
import os
from pathlib import Path
import re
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
busybox chmod 1777 /tmp
export TMPDIR=/tmp
/splice-probe
status=$?
printf '[splice-qa] DONE status=%d\\n' "$status"
busybox poweroff -f
"""


def run(command, **kwargs):
    """Run a scoped packaging helper with a stable working directory."""
    subprocess.run(command, check=True, cwd=kwargs.pop("cwd", ROOT), **kwargs)


def boot_iso(kernel, probe, output):
    """Package existing production outputs with a static init and no guest disk."""
    root = output / "initramfs"
    for directory in ("usr/bin", "usr/lib", "dev", "proc", "sys", "run", "tmp"):
        (root / directory).mkdir(parents=True, exist_ok=True)
    for name, target in (("bin", "usr/bin"), ("lib", "usr/lib"), ("lib64", "usr/lib")):
        (root / name).symlink_to(target)
    busybox = shutil.which("busybox")
    if busybox is None:
        raise FileNotFoundError("a static busybox is required")
    shutil.copy2(busybox, root / "usr/bin/busybox")
    shutil.copy2(probe, root / "splice-probe")
    (root / "init").write_text(INIT, encoding="ascii")
    (root / "init").chmod(0o755)
    boot = output / "iso/boot"
    (boot / "grub").mkdir(parents=True)
    shutil.copy2(kernel, boot / "kernel.sys")
    (boot / "grub/grub.cfg").write_text(
        "set timeout=0\nserial --unit=0 --speed=115200\nterminal_output serial\n"
        "menuentry 'ReliefNT splice QA' {\n"
        "    multiboot2 /boot/kernel.sys root=/ rdinit=/init log=serial\n"
        "    module2 /boot/guest.cpio initramfs\n}\n", encoding="ascii")
    names = [".", *sorted(str(path.relative_to(root)) for path in root.rglob("*"))]
    with (boot / "guest.cpio").open("wb") as archive:
        run(["cpio", "--quiet", "--null", "-o", "--format=newc", "--owner=0:0"],
            cwd=root, input=("\0".join(names) + "\0").encode(), stdout=archive)
    image = output / "splice.iso"
    with (output / "image.log").open("w") as log:
        run(["grub-mkrescue", "-o", image, boot.parent], stdout=log, stderr=log)
    return image


def main():
    """Require native success and retain logs before stopping only this VM."""
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--kernel", type=Path, required=True)
    parser.add_argument("--probe", type=Path, required=True)
    parser.add_argument("--output", type=Path, required=True)
    parser.add_argument("--accel", choices=("kvm", "tcg"),
                        default="kvm" if os.access("/dev/kvm", os.R_OK | os.W_OK) else "tcg")
    args = parser.parse_args()
    output = args.output.resolve()
    output.mkdir(parents=True, exist_ok=False)
    image = boot_iso(args.kernel.resolve(strict=True), args.probe.resolve(strict=True), output)
    serial = output / "serial.log"
    qmp = ROOT.parent / f".reliefos-qmp-splice-{uuid.uuid4().hex[:10]}.sock"
    command = ["qemu-system-x86_64", "-machine", f"pc,accel={args.accel}",
               "-cpu", "host" if args.accel == "kvm" else "max", "-m", "512", "-smp", "2",
               "-display", "none", "-monitor", "none", "-nic", "none", "-no-reboot",
               "-serial", f"file:{serial}", "-qmp", f"unix:{qmp},server=on,wait=off",
               "-cdrom", image, "-boot", "d"]
    try:
        with (output / "qemu.log").open("w") as log:
            with subprocess.Popen(command, cwd=ROOT, stdout=log, stderr=log) as guest:
                try:
                    wait_log(serial, "[splice-qa] DONE status=", guest, timeout=60)
                    contents = serial.read_text(errors="replace")
                    if ("[splice-qa] DONE status=0" not in contents or
                            re.search(r"\[splice-probe\] DONE checks=\d+ failures=0", contents) is None or
                            "[splice-probe] FAIL" in contents):
                        raise RuntimeError(f"native splice probe failed, see {serial}")
                finally:
                    if guest.poll() is None:
                        qmp_quit(qmp, guest)
    finally:
        qmp.unlink(missing_ok=True)
    print(f"PASS QEMU native splice probe, logs in {output}")


if __name__ == "__main__":
    main()
