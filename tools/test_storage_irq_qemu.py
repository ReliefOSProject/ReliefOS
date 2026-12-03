#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
"""Exercise concurrent AHCI and NVMe I/O on two disposable ext4 disks."""

import argparse
from pathlib import Path
import subprocess

from arch_guest import ROOT, compile_guest, run_guest


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--disk", type=Path, required=True,
                        help="packaged disk bootable from VirtIO")
    parser.add_argument("--output", type=Path, required=True)
    parser.add_argument("--modular", action="store_true")
    parser.add_argument("--cpus", type=int, default=2)
    args = parser.parse_args()
    output = args.output.resolve()
    output.mkdir(parents=True, exist_ok=False)
    data = []
    for bus in ("ahci", "nvme"):
        image = output / f"{bus}.raw"
        with image.open("xb") as stream:
            stream.truncate(128 * 1024**2)
        subprocess.run(["mke2fs", "-q", "-F", "-t", "ext4", "-L", f"IRQ_{bus}", image],
                       check=True, cwd=ROOT)
        data.append((bus, image))
    probe = output / "storage-probe"
    compile_guest(probe, ["-static", "-no-pie", "-O2",
                          ROOT / "kernel/reliefnt/tools/tests/storage_irq_guest.c"])
    check = output / "storage-check.sh"
    check.write_text("""set -euo pipefail
chmod 0755 ./storage-probe
mkdir -p ahci nvme
mount LABEL=IRQ_ahci ahci
mount LABEL=IRQ_nvme nvme
./storage-probe "$PWD/nvme/payload" & nvme_pid=$!
./storage-probe "$PWD/ahci/payload" & ahci_pid=$!
wait "$nvme_pid"
wait "$ahci_pid"
sha256sum ahci/payload nvme/payload > checksums
umount nvme ahci
""" + ("""modprobe -r nvme ahci
modprobe ahci
modprobe nvme
udevadm settle
mount LABEL=IRQ_ahci ahci
mount LABEL=IRQ_nvme nvme
sha256sum -c checksums
umount nvme ahci
printf '[storage-qa] modular I/O round trip complete\\n'
""" if args.modular else "") + """cat /proc/interrupts /proc/diskstats
printf '[storage-qa] concurrent I/O complete\\n'
""")
    run_guest(args.disk, output / "guest", check, probe, cpus=args.cpus,
              timeout=360, data_disks=data, root_bus="virtio")


if __name__ == "__main__":
    main()
