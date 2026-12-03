#!/usr/bin/env python3
"""Exercise the official certificate repair transaction on a disposable system."""

import argparse
from pathlib import Path

from arch_guest import run_guest


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--disk", type=Path, required=True, help="QA disk with working Arch mirror configuration")
    parser.add_argument("--output", type=Path, required=True)
    args = parser.parse_args()
    output = args.output.resolve()
    output.mkdir(parents=True, exist_ok=False)
    check = output / "repair-ca.sh"
    check.write_text("""set -euo pipefail
cert=/etc/ssl/certs/ca-certificates.crt
openssl x509 -in "$cert" -noout
backup=$(realpath "$cert")
case $backup in /etc/ca-certificates/extracted/*) ;; *) exit 1 ;; esac
: > "$backup"
! openssl x509 -in "$cert" -noout
/usr/libexec/reliefos/package-transaction repair-ca
openssl x509 -in "$cert" -noout
pacman -Q ca-certificates-utils ca-certificates-mozilla
""")
    run_guest(args.disk, output / "guest", check, timeout=360)


if __name__ == "__main__":
    main()
