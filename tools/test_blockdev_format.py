#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
"""Check real filesystem creation, large-volume work and final sync failures."""
import argparse
import json
import os
from pathlib import Path
import shutil
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[1]
FILESYSTEMS = {"fat32": (1, "fsck.fat"), "ext2": (2, "e2fsck"),
               "ext3": (6, "e2fsck"), "ext4": (5, "e2fsck"), "exfat": (4, "fsck.exfat")}


def compile_probe(binary, source):
    subprocess.run(["cc", "-std=c11", "-D_GNU_SOURCE", "-O2", "-g", "-Wall", "-Wextra",
                    "-Werror", "-Wno-address-of-packed-member", "-Iuserland/runtime/include",
                    "-Iinclude", "-Ikernel/reliefnt/include/uapi", "-Iuserland/runtime/src",
                    "-Wl,--wrap=ioctl,--wrap=fsync,--wrap=write",
                    "tools/tests/blockdev_format_test.c", str(source), "-o", str(binary)],
                   cwd=ROOT, check=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--large", action="store_true", help="also check sparse 128 GiB and 1 TiB volumes")
    parser.add_argument("--source", type=Path, default=ROOT / "userland/runtime/src/blockdev.c")
    parser.add_argument("--report", type=Path)
    args = parser.parse_args()
    temporary = Path(os.environ.get("TMPDIR", ROOT / "out/tmp"))
    temporary.mkdir(parents=True, exist_ok=True)
    reports = []
    with tempfile.TemporaryDirectory(prefix="blockdev-format-", dir=temporary) as directory:
        work = Path(directory)
        binary = work / "probe"
        compile_probe(binary, args.source)
        cases = [(name, 256, "") for name in FILESYSTEMS]
        cases += [("exfat", 256, mode) for mode in ("short", "fail-sync")]
        cases += [(name, 256, "long-label") for name in ("ext2", "ext4")]
        if args.large:
            cases += [(name, size, "") for name in ("fat32", "ext4", "exfat")
                      for size in (128 * 1024, 1024 * 1024)]
        for name, size, mode in cases:
            image = work / "volume.img"
            filesystem, checker = FILESYSTEMS[name]
            result = subprocess.run([str(binary), str(filesystem), str(size), str(image),
                                     *([mode] if mode else [])], check=True, text=True,
                                    capture_output=True, timeout=180)
            line = next(line for line in result.stdout.splitlines() if line.startswith("FORMAT_RESULT "))
            report = json.loads(line.removeprefix("FORMAT_RESULT "))
            report.update(name=name, mode=mode)
            if mode != "fail-sync":
                executable = shutil.which(checker) or f"/usr/sbin/{checker}"
                options = ["-f", "-n"] if name.startswith("ext") else ["-n"]
                subprocess.run([executable, *options, str(image)], check=True,
                               stdout=subprocess.PIPE, stderr=subprocess.STDOUT, timeout=180)
                report["fsck"] = "passed"
            if size >= 128 * 1024 and name == "ext4":
                # Upstream can allocate a 1 GiB journal at these capacities.
                # The bound catches eagerly written multi-GiB inode tables.
                assert report["allocated_bytes"] < 2 * 1024 * 1024 * 1024, report
            if size == 1024 * 1024 and name == "fat32":
                assert report["allocated_bytes"] < 512 * 1024 * 1024, report
            if name == "exfat":
                assert report["write_bytes"] < report["allocated_bytes"] + 128 * 1024, report
            reports.append(report)
            print("PASS", name, size, mode or "normal", json.dumps(report), flush=True)
            image.unlink()
    if args.report:
        args.report.write_text(json.dumps(reports, indent=2) + "\n")


if __name__ == "__main__":
    main()
