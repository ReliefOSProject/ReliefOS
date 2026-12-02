#!/usr/bin/env python3
"""Verify standard account creation, password locks and PAM session identity in a QA guest."""

import argparse
from pathlib import Path

from arch_guest import run_guest


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--disk", type=Path, required=True)
    parser.add_argument("--output", type=Path, required=True)
    args = parser.parse_args()
    output = args.output.resolve()
    output.mkdir(parents=True, exist_ok=False)
    check = output / "pam-check.sh"
    check.write_text("""set -euo pipefail
pacman -Qo /usr/bin/su /usr/bin/passwd /usr/lib/security/pam_unix.so
useradd --create-home --shell /bin/bash reliefosqa
printf 'reliefosqa:%s\\n' 'disposable-Vm!974' | chpasswd
passwd -S reliefosqa | grep -Eq '^reliefosqa P '
uid=$(id -u reliefosqa)
test "$uid" -gt 0
test "$(su - reliefosqa -c 'id -u')" -eq "$uid"
test "$(su - reliefosqa -c 'printf "%s" "$HOME"')" = /home/reliefosqa
passwd -l reliefosqa
passwd -S reliefosqa | grep -Eq '^reliefosqa L '
passwd -u reliefosqa
passwd -S reliefosqa | grep -Eq '^reliefosqa P '
userdel -r reliefosqa
printf '[pam-qa] standard account and session checks complete\\n'
""")
    run_guest(args.disk, output / "guest", check)


if __name__ == "__main__":
    main()
