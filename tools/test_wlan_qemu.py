#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
"""Boot a disposable ReliefNT guest with the QEMU virtual Wi-Fi station."""

import argparse
import json
import os
from pathlib import Path
import shutil
import socket
import subprocess
import uuid

from arch_guest_network import echo_peers
from qemu_control import qmp_quit
from test_installer_window_qemu import wait_log
from test_virtgpu_qemu import copy_runtime

ROOT = Path(__file__).resolve().parents[1]
KERNEL = ROOT / "kernel/reliefnt"

INIT = """#!/bin/busybox sh
export PATH=/bin:/usr/bin
exec >/dev/ttyS0 2>&1
iw list && iw dev && /wlan-probe wlan0
status=$?
printf '[wlan-qa] DONE status=%d\n' "$status"
busybox poweroff -f
"""

DHCP = """#!/bin/busybox sh
case "$1" in
    deconfig) exec /bin/busybox ip -4 addr flush dev "$interface" ;;
    bound|renew)
        test "$ip" = 10.0.2.15 && test "$subnet" = 255.255.255.0 || exit 1
        exec /bin/busybox ip -4 addr replace "$ip/24" dev "$interface"
        ;;
esac
"""


def run(command, **kwargs):
    """Run an explicitly scoped build helper."""
    subprocess.run(command, check=True, cwd=kwargs.pop("cwd", ROOT), **kwargs)


def boot_iso(kernel, output, compiler):
    """Create a compact Multiboot2 ISO from the just-built kernel and guest probes."""
    root = output / "initramfs"
    for directory in ("usr/bin", "usr/lib", "dev", "proc", "sys", "run", "tmp"):
        (root / directory).mkdir(parents=True, exist_ok=True)
    for name, target in (("bin", "usr/bin"), ("lib", "usr/lib"), ("lib64", "usr/lib")):
        (root / name).symlink_to(target)
    copy_runtime(root, [Path("/")], ["iw", "ld-linux-x86-64.so.2"])
    busybox = shutil.which("busybox")
    if busybox is None:
        raise FileNotFoundError("a statically linked host busybox with udhcpc is required")
    shutil.copy2(busybox, root / "usr/bin/busybox")
    for name, source in (("init", INIT), ("dhcp", DHCP)):
        path = root / name
        path.write_text(source, encoding="ascii")
        path.chmod(0o755)
    run([compiler, "-std=c11", "-Wall", "-Wextra", "-Werror", "-O2", "-static", "-no-pie",
         KERNEL / "tools/tests/wlan_guest.c", "-o", root / "wlan-probe"])

    boot = output / "iso/boot"
    (boot / "grub").mkdir(parents=True)
    shutil.copy2(kernel, boot / "kernel.sys")
    (boot / "grub/grub.cfg").write_text(
        "set timeout=0\nserial --unit=0 --speed=115200\nterminal_output serial\n"
        "menuentry 'ReliefNT WLAN QA' {\n"
        "    multiboot2 /boot/kernel.sys root=/ rdinit=/init log=serial\n"
        "    module2 /boot/guest.cpio initramfs\n}\n", encoding="ascii")
    names = [".", *sorted(str(path.relative_to(root)) for path in root.rglob("*"))]
    with (boot / "guest.cpio").open("wb") as archive:
        run(["cpio", "--quiet", "--null", "-o", "--format=newc", "--owner=0:0"],
            cwd=root, input=("\0".join(names) + "\0").encode(), stdout=archive)
    image = output / "wlan.iso"
    with (output / "image.log").open("w") as log:
        run(["grub-mkrescue", "-o", image, boot.parent], stdout=log, stderr=log)
    return image


def exercise(image, output, backend, accel, port):
    """Exercise AP loss/restore through one isolated VM and one private Ethernet peer."""
    qmp = ROOT.parent / f".reliefos-qmp-wlan-{uuid.uuid4().hex[:10]}.sock"
    serial = output / "serial.log"
    ap_log = output / "ap.log"
    memory = output / "wlan.bar"
    host, guest = socket.socketpair(socket.AF_UNIX, socket.SOCK_DGRAM)
    with host, guest, ap_log.open("w") as log, (output / "qemu.log").open("w") as qemu_log:
        with subprocess.Popen([backend, memory, str(host.fileno())], cwd=ROOT,
                              stdin=subprocess.PIPE, stdout=log, stderr=log,
                              pass_fds=(host.fileno(),)) as ap:
            try:
                wait_log(ap_log, "[wlan-ap] ready", ap, timeout=10)
                command = [
                    "qemu-system-x86_64", "-machine", f"pc,accel={accel}",
                    "-cpu", "host" if accel == "kvm" else "max", "-m", "512", "-smp", "2",
                    "-display", "none", "-monitor", "none", "-nic", "none", "-no-reboot",
                    "-serial", f"file:{serial}", "-qmp", f"unix:{qmp},server=on,wait=off",
                    "-object", f"memory-backend-file,id=radio,size=64K,share=on,mem-path={memory}",
                    "-device", "ivshmem-plain,memdev=radio", "-cdrom", image, "-boot", "d",
                    "-netdev", f"dgram,id=air,local.type=fd,local.str={guest.fileno()}",
                    "-netdev", f"user,id=lan,restrict=on,ipv6=off,guestfwd=tcp:10.0.2.100:44100-tcp:127.0.0.1:{port}",
                    "-netdev", "hubport,id=ap,hubid=0,netdev=air",
                    "-netdev", "hubport,id=uplink,hubid=0,netdev=lan",
                ]
                with subprocess.Popen(command, cwd=ROOT, stdout=qemu_log, stderr=qemu_log,
                                      pass_fds=(guest.fileno(),)) as qemu:
                    try:
                        wait_log(serial, "[wlan-qa] request AP loss", qemu, timeout=60)
                        ap.stdin.write(b"d")
                        ap.stdin.flush()
                        wait_log(serial, "[wlan-qa] request AP restore", qemu, timeout=20)
                        ap.stdin.write(b"r")
                        ap.stdin.flush()
                        wait_log(serial, "[wlan-qa] DONE status=0", qemu, timeout=30)
                    finally:
                        if qemu.poll() is None:
                            qmp_quit(qmp, qemu)
            finally:
                ap.stdin.close()
                try:
                    ap.wait(timeout=5)
                except subprocess.TimeoutExpired:
                    ap.terminate()
                    ap.wait(timeout=5)
                qmp.unlink(missing_ok=True)
            if ap.returncode:
                raise RuntimeError(f"virtual AP failed, see {ap_log}")
    result = serial.read_text(errors="replace")
    if "Connected to 02:51:41:00:00:01" not in result or result.count("DHCP and TCP echo passed") != 2:
        raise AssertionError(f"incomplete guest WLAN coverage in {serial}")


def main():
    """Build the probe image, run the scenario and keep its logs."""
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--kernel", required=True, type=Path, help="kernel.sys with CONFIG_QEMU_WLAN=y")
    parser.add_argument("--output", required=True, type=Path)
    parser.add_argument("--compiler", default="cc")
    parser.add_argument("--accel", choices=("kvm", "tcg"),
                        default="kvm" if os.access("/dev/kvm", os.R_OK | os.W_OK) else "tcg")
    args = parser.parse_args()
    output = args.output.resolve()
    output.mkdir(parents=True, exist_ok=False)
    backend = output / "wlan-ap"
    run([args.compiler, "-std=c11", "-Wall", "-Wextra", "-Werror", "-O2", f"-I{KERNEL / 'include'}",
         KERNEL / "tools/tests/qemu_wlan_ap.c", "-o", backend])
    image = boot_iso(args.kernel.resolve(), output, args.compiler)
    with echo_peers() as (port, counts):
        exercise(image, output, backend, args.accel, port)
        report = counts.copy()
    if report["tcp4"] < 2 * len(b"ReliefNT wireless data round-trip\n\0") or any(
        key.endswith("_errors") for key in report
    ):
        raise AssertionError(f"incomplete isolated TCP exchange {report}")
    (output / "echo.json").write_text(json.dumps(report, indent=2) + "\n", encoding="ascii")
    print(f"PASS QEMU WLAN association and data path, logs in {output}")


if __name__ == "__main__":
    main()
