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
            "libreliefos": ("LICENSE", "NOTICE", "GBK-mapping-COPYRIGHT", "reliefnt/LICENSE", "reliefnt/NOTICE"),
            "reliefos-doom": ("DoomGeneric-COPYING", "FREEDOOM-COPYING.txt", "Nuked-OPL3-LICENSE"),
            "reliefos-reliefmath": ("LICENSE", "NOTICE", "STIX-OFL.txt"),
            "reliefos-reliefplayer": ("LICENSE", "NOTICE", "minimp3-NOTICE"),
            "reliefos-st": ("LICENSE",),
            "paru": ("LICENSE",),
        }
        files = required.get(package, ("LICENSE", "NOTICE"))
        missing = [name for name in files if prefix + name not in members]
        if missing:
            raise SystemExit(f"{package}: missing {', '.join(missing)}")
        print(f"{package}: required license files present")


if __name__ == "__main__":
    main()
