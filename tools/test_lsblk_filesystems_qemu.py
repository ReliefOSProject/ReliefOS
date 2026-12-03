#!/usr/bin/env python3
"""Check filesystem metadata and block-device DAC in the packaged guest."""
import argparse
from pathlib import Path
import tempfile

from arch_guest import ROOT, compile_guest, run_guest


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--image", type=Path, required=True, help="production boot disk")
    parser.add_argument("--smp", type=int, choices=(1, 2), default=2)
    args = parser.parse_args()
    output = ROOT / "out/tmp"
    output.mkdir(parents=True, exist_ok=True)
    work = Path(tempfile.mkdtemp(prefix="lsblk-filesystems-", dir=output))
    probe = work / "block-metadata.elf"
    compile_guest(probe, ["-O2", "-Wall", "-Wextra", ROOT / "tools/tests/block_metadata_guest.c"])
    check = work / "check.sh"
    check.write_text(r"""#!/bin/bash
set -euo pipefail
export LC_ALL=C
trap 'printf "lsblk check failed at line %s\\n" "$LINENO" >&2; lsblk -f >&2' ERR
mount_device() {
    findmnt --evaluate --nofsroot -n -o SOURCE --mountpoint "$1"
}

esp=$(mount_device /boot)
root=$(mount_device /)
probe=/run/arch-fixture/block-metadata.elf
chmod 755 "$probe"
"$probe" "$esp" "$root"
for entry in "$esp:/boot:vfat" "$root:/:ext4"; do
    IFS=: read -r device mountpoint expected_type <<< "$entry"
    test "$(lsblk -dnro FSTYPE "$device")" = "$expected_type"
    for pair in FSVER:VERSION LABEL:LABEL UUID:UUID; do
        IFS=: read -r column tag <<< "$pair"
        expected=$(blkid -p -s "$tag" -o value "$device" || test "$?" = 2)
        test "$(lsblk -dnro "$column" "$device")" = "$expected"
    done
    partition_id=$(lsblk -dnro PARTUUID "$device")
    test -n "$partition_id"
    test "/dev/disk/by-partuuid/$partition_id" -ef "$device"
    lsblk -dno MOUNTPOINTS "$device" | sed 's/^[[:space:]]*//; s/[[:space:]]*$//' |
        grep -Fx "$mountpoint"
    test -n "$(lsblk -dnro FSAVAIL "$device")"
    [[ $(lsblk -dnro FSUSE% "$device") == *% ]]
done
lsblk -f
printf 'PASS lsblk metadata and usage\n'
""", encoding="utf-8")
    run_guest(args.image, work / "vm", check, probe, cpus=args.smp)


if __name__ == "__main__":
    main()
