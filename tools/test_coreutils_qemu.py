#!/usr/bin/env python3
"""Verify the actual GNU coreutils on a packaged ReliefOS disk."""

import argparse
from pathlib import Path

from arch_guest import ROOT, run_guest


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--disk", type=Path, required=True)
    parser.add_argument("--output", type=Path, required=True)
    parser.add_argument("--firmwares", default="bios")
    args = parser.parse_args()
    output = args.output.resolve()
    output.mkdir(parents=True, exist_ok=False)
    check = ROOT / "tools/tests/coreutils_guest.sh"
    run_guest(args.disk, output / "guest", check, firmwares=args.firmwares)


if __name__ == "__main__":
    main()
