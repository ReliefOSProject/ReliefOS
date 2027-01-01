#!/usr/bin/env python3
"""Check required notices inside an official ReliefOS pacman package."""

import argparse
from pathlib import Path
import subprocess


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("archive", type=Path, nargs="+")
    args = parser.parse_args()
    for archive in args.archive:
        members = set(subprocess.check_output(["bsdtar", "-tf", archive], text=True).splitlines())
        info = subprocess.check_output(["bsdtar", "-xOf", archive, ".PKGINFO"], text=True)
        package = next(line.partition(" = ")[2] for line in info.splitlines()
                       if line.startswith("pkgname = "))
        prefix = f"usr/share/licenses/{package}/"
        required = {
            "libreliefos": ("LICENSE", "NOTICE", "GBK-mapping-COPYRIGHT", "reliefnt/LICENSE", "reliefnt/NOTICE",
                            "reliefnt/THIRD-PARTY.txt", "reliefnt/exceptions/Linux-syscall-note",
                            "reliefnt/preferred/GPL-2.0", "reliefnt/preferred/LGPL-2.0"),
            "reliefos-doom": ("DoomGeneric-COPYING", "FREEDOOM-COPYING.txt", "Nuked-OPL3-LICENSE"),
            "reliefos-reliefmath": ("LICENSE", "NOTICE", "STIX-OFL.txt"),
            "reliefos-reliefplayer": ("LICENSE", "NOTICE", "minimp3-NOTICE"),
            "reliefos-st": ("LICENSE",),
            "paru": ("LICENSE",),
        }
        files = required.get(package, ("LICENSE", "NOTICE"))
        if package.startswith("reliefos-kernel-"):
            # Kernel packages retain their notices inside the checksummed module tree.
            trees = [path.rsplit("/", 1)[0] for path in members
                     if path.startswith("usr/lib/modules/") and path.endswith("/rntImage")
                     and path.count("/") == 4]
            if len(trees) != 1:
                raise SystemExit(f"{package}: expected one versioned kernel tree")
            prefix = trees[0] + "/LICENSES/"
            files = ("LICENSE", "NOTICE", "THIRD-PARTY.txt", "uacpi.txt", "unifont.txt",
                     "preferred/GPL-2.0", "preferred/LGPL-2.0", "exceptions/Linux-syscall-note",
                     "realtek/OpenBSD-ISC.txt", "realtek/OpenBSD-BSD-4-Clause.txt",
                     "realtek/Realtek-firmware.txt", "realtek/Realtek-r8169-firmware.txt")
            config = subprocess.check_output(["bsdtar", "-xOf", archive, trees[0] + "/config"], text=True)
            enabled = {line.split("=", 1)[0] for line in config.splitlines() if line.endswith(("=m", "=y"))}
            if "CONFIG_IWLWIFI" in enabled:
                files += ("iwlwifi/LICENSE.iwm", "iwlwifi/LICENSE.bearssl")
            if "CONFIG_FW_LOADER" in enabled:
                files += ("firmware-loader/zstandard.txt",)
            if "CONFIG_SQUASHFS" in enabled:
                files += ("squashfs/zlib.txt", "squashfs/xz-embedded.txt", "squashfs/zstandard.txt",
                          "squashfs/lz4.txt", "squashfs/lzokay.txt")
            else:
                if "CONFIG_RD_GZIP" in enabled:
                    files += ("initramfs/zlib.txt",)
                if "CONFIG_RD_ZSTD" in enabled:
                    files += ("initramfs/zstandard.txt",)
        missing = [name for name in files if prefix + name not in members]
        if missing:
            raise SystemExit(f"{package}: missing {', '.join(missing)}")
        print(f"{package}: required license files present")


if __name__ == "__main__":
    main()
