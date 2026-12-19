#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
"""Run the native sandbox probe in a disposable diskless ReliefNT guest."""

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
export TMPDIR=/tmp
/landlock-probe
status=$?
if [ "$status" -eq 0 ] && [ -x /usr/bin/reliefos-sandbox ]; then
    /bin/busybox sh /sandbox-launcher.sh /usr/bin/reliefos-sandbox /usr/bin/busybox
    status=$?
fi
if [ "$status" -eq 0 ] && [ -x /usr/bin/reliefos-sandbox-probe ]; then
    /usr/bin/reliefos-sandbox-probe --ignore-sigchld /usr/bin/reliefos-sandbox -- /usr/bin/busybox sh -c 'exit 37'
    if [ "$?" -eq 37 ]; then
        printf '[sandbox-probe] PASS inherited SIGCHLD handling\\n'
        /usr/bin/reliefos-sandbox -- /usr/bin/reliefos-sandbox-probe
        status=$?
    else
        status=1
    fi
fi
if [ "$status" -eq 0 ] && [ -x /usr/bin/reliefos-sandbox-alpm-probe ]; then
    work=$(busybox mktemp -d /tmp/sandbox-alpm-XXXXXX)
    if [ -n "$work" ] && busybox chmod 755 "$work" &&
       busybox mkdir "$work/download" "$work/outside" "$work/db" &&
       busybox chown 61199:61199 "$work/download" &&
       busybox chmod 777 "$work/outside" &&
       printf untouched > "$work/outside/existing" &&
       busybox chmod 666 "$work/outside/existing"; then
        /usr/bin/reliefos-sandbox-alpm-probe "$work/download" "$work/outside" "$work/db" alpm
        status=$?
        [ "$(busybox cat "$work/outside/existing")" = untouched ] || status=1
    else
        status=1
    fi
    [ -z "$work" ] || busybox rm -rf "$work"
fi
printf '[sandbox-qa] DONE status=%d\\n' "$status"
busybox poweroff -f
"""


def run(command, **kwargs):
    """Run a scoped image helper and propagate failures."""
    subprocess.run(command, check=True, cwd=kwargs.pop("cwd", ROOT), **kwargs)


def copy_program(source, destination, root):
    """Copy one production program and the dynamic dependencies reported by its loader."""
    shutil.copy2(source, destination)
    libraries = subprocess.run(["ldd", str(source)], check=True, text=True,
                               stdout=subprocess.PIPE, cwd=ROOT).stdout
    for name in set(re.findall(r"(/[^\s()]+)", libraries)):
        dependency = root / name.lstrip("/")
        dependency.parent.mkdir(parents=True, exist_ok=True)
        shutil.copy2(Path(name).resolve(), dependency)


def boot_iso(kernel, probe, output, launcher=None, launcher_probe=None, alpm_probe=None):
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
    if launcher:
        copy_program(launcher, root / "usr/bin/reliefos-sandbox", root)
        shutil.copy2(ROOT / "tests/integration/sandbox-launcher.sh", root / "sandbox-launcher.sh")
    if launcher_probe:
        copy_program(launcher_probe, root / "usr/bin/reliefos-sandbox-probe", root)
    if alpm_probe:
        copy_program(alpm_probe, root / "usr/bin/reliefos-sandbox-alpm-probe", root)
        (root / "etc").mkdir(exist_ok=True)
        (root / "etc/passwd").write_text("root:x:0:0:root:/root:/bin/sh\nalpm:x:61199:61199:QA:/nonexistent:/bin/false\n")
        (root / "etc/group").write_text("root:x:0:\nalpm:x:61199:\n")
        (root / "etc/nsswitch.conf").write_text("passwd: files\ngroup: files\n")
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
    parser.add_argument("--launcher", type=Path)
    parser.add_argument("--launcher-probe", type=Path)
    parser.add_argument("--alpm-probe", type=Path)
    parser.add_argument("--accel", choices=("kvm", "tcg"),
                        default="kvm" if os.access("/dev/kvm", os.R_OK | os.W_OK) else "tcg")
    args = parser.parse_args()
    if args.launcher_probe and not args.launcher:
        parser.error("--launcher-probe requires --launcher")
    output = args.output.resolve()
    output.mkdir(parents=True, exist_ok=False)
    image = boot_iso(args.kernel.resolve(), args.probe.resolve(), output,
                     args.launcher.resolve() if args.launcher else None,
                     args.launcher_probe.resolve() if args.launcher_probe else None,
                     args.alpm_probe.resolve() if args.alpm_probe else None)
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
                    contents = serial.read_text(errors="replace")
                    markers = [(args.launcher, "[sandbox-launcher] ALL PASS"),
                               (args.launcher_probe, "[sandbox-probe] ALL PASS"),
                               (args.alpm_probe, "[sandbox-alpm] ALL PASS")]
                    for enabled, marker in markers:
                        if enabled and marker not in contents:
                            raise RuntimeError(f"missing sandbox acceptance marker {marker}")
                finally:
                    if guest.poll() is None:
                        qmp_quit(qmp, guest)
    finally:
        qmp.unlink(missing_ok=True)
    print(f"PASS QEMU sandbox native probe, logs in {output}")


if __name__ == "__main__":
    main()
