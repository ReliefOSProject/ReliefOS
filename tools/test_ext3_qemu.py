#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
"""Use the installed e2fsprogs and a private ReliefOS guest to exercise ext3."""

import argparse
import os
from pathlib import Path
import struct
import subprocess

from arch_guest import ROOT, compile_guest, run_guest

LINUX_GUID = bytes.fromhex("af3dc60f838472478e793d69d8477de4")


def extract_partition(scratch, target):
    """Copy the sole test partition sparsely after validating its GPT extent."""
    with scratch.open("rb") as source:
        source.seek(1024)
        entry = source.read(128)
        if len(entry) != 128 or entry[:16] != LINUX_GUID:
            raise ValueError("scratch GPT does not contain a Linux partition")
        first, last = struct.unpack_from("<QQ", entry, 32)
        disk_bytes = scratch.stat().st_size
        if not first or last < first or (last + 1) * 512 > disk_bytes:
            raise ValueError("scratch GPT partition extent is invalid")
        length = (last - first + 1) * 512
        source.seek(first * 512)
        remaining = length
        with target.open("wb") as destination:
            while remaining:
                chunk = source.read(min(1024 * 1024, remaining))
                if not chunk:
                    raise ValueError("short scratch partition read")
                if any(chunk):
                    destination.write(chunk)
                else:
                    destination.seek(len(chunk), os.SEEK_CUR)
                remaining -= len(chunk)
            destination.truncate(length)
    return first, length


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--disk", type=Path, required=True)
    parser.add_argument("--output", type=Path, required=True)
    parser.add_argument("--modular", action="store_true")
    args = parser.parse_args()
    output = args.output.resolve()
    output.mkdir(parents=True, exist_ok=False)
    scratch = output / "ext3.raw"
    with scratch.open("xb") as stream:
        stream.truncate(384 * 1024**2)
    probe = output / "ext3-probe"
    compile_guest(probe, ["-static", "-no-pie", "-O2",
                          ROOT / "tools/tests/ext3_userland_guest.c"])
    script = output / "ext3-check.sh"
    script.write_text("set -euo pipefail\nchmod 0755 ./ext3-probe\n"
                      + ("modprobe ext3\n" if args.modular else "")
                      +
                      f"./ext3-probe /dev/vdb{' --modular' if args.modular else ''}\nsync\n")
    run_guest(args.disk, output / "guest", script, probe,
              data_disks=(("virtio", scratch),), timeout=360)
    filesystem = output / "ext3.img"
    extract_partition(scratch, filesystem)
    with (output / "e2fsck.log").open("w") as log:
        subprocess.run(["e2fsck", "-f", "-n", filesystem], stdout=log,
                       stderr=subprocess.STDOUT, check=True, cwd=ROOT)


if __name__ == "__main__":
    main()
