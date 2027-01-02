#!/usr/bin/env python3
"""Validate evidence emitted by a Ly/Xorg guest run."""
from pathlib import Path
import argparse
import re
import sys

ROOT = Path(__file__).resolve().parents[1]
EVENTS = [
    re.compile(r"(?m)^validating account\s*$"),
    re.compile(r"(?m)^setting vt to vt1\s*$"),
    re.compile(r"(?m)^icewm and st uid=[1-9]\d*\s*$"),
    re.compile(r"(?m)^logged out\s*$"),
]


def source_check():
    errors = []
    required = {
        "Documentation/admin-guide/desktop.rst": ["IceWM", "make rootfs", "QEMU", "ly@tty1.service"],
        "packages/arch/reliefos-desktop/ly.ini": ["xorg-login-server", "default_input = password"],
        "packages/arch/reliefos-desktop/ly-systemd.conf": ["/usr/bin/ly-dm", "plymouth-quit.service"],
        "packages/arch/reliefos-desktop/xorg-login-server": ["/usr/bin/Xorg", "-keeptty"],
        "packages/arch/reliefos-desktop/desktop-session": ["icewm-session", "startxfce4",
                                                       "xdg-user-dirs-update"],
        "packages/arch/reliefos-desktop/icewm-startup": ["--autostart", "--environment ICEWM"],
        "packages/arch/reliefos-desktop/PKGBUILD": ["ly>=1.4.1", "xdg-user-dirs", "icewm"],
        "system/xorg/icewm/menu": ["menu-pinned.sh"],
        "system/xorg/icewm/menu-pinned.sh": ["fileman", "calc"],
        "system/xorg/icewm/theme": ["Theme="],
    }
    for relative, needles in required.items():
        path = ROOT / relative
        if not path.is_file():
            errors.append(f"missing contract file: {relative}")
            continue
        text = path.read_text()
        for needle in needles:
            if needle not in text:
                errors.append(f"{relative}: missing {needle}")
    xorg_conf = ROOT / "system/xorg/xorg.conf"
    if xorg_conf.is_file():
        config = xorg_conf.read_text()
        device = re.search(r'(?ims)^Section\s+"Device"\s*\n(.*?)^EndSection\s*$', config)
        if not device:
            errors.append("system/xorg/xorg.conf: missing a Device section for stock Xorg auto-configuration")
        else:
            device_text = device.group(1)
            if re.search(r"(?im)^\s*Driver\s+", device_text):
                errors.append("system/xorg/xorg.conf: Device must leave driver selection to Xorg auto-configuration")
            if re.search(r'(?im)^\s*Option\s+"(?:kmsdev|fbdev)"', device_text):
                errors.append("system/xorg/xorg.conf: Device must not force a device path")
            for option in ('Option "SWcursor" "true"', 'Option "PageFlip" "false"'):
                if option not in device_text:
                    errors.append(f"system/xorg/xorg.conf: Device missing fixed-profile option {option}")
        if 'Option "IgnoreAbsoluteAxes" "false"' not in config:
            errors.append("system/xorg/xorg.conf: preserve absolute pointer resynchronization")
    session = ROOT / "packages/arch/reliefos-desktop/desktop-session"
    if session.is_file() and "/var/log/" in session.read_text():
        errors.append("desktop-session must not write root-only logs")
    return errors


def log_check(path):
    text = path.read_text()
    errors = []
    cursor = 0
    for event in EVENTS:
        match = event.search(text, cursor)
        if not match:
            errors.append(f"missing or out-of-order event: {event.pattern}")
            continue
        cursor = match.end()
    if re.search(r"(?i)(?:password|passwd|cookie|authorization|xauth|executing:)", text):
        errors.append("log contains password or authorization material")
    if re.search(r"icewm and st uid=0\b", text):
        errors.append("IceWM must run as a non-root user")
    return errors


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--source-only", action="store_true")
    parser.add_argument("--log", type=Path)
    parser.add_argument("--image", type=Path)
    args = parser.parse_args()
    errors = source_check()
    if args.log:
        if not args.log.is_file():
            errors.append(f"QEMU log does not exist: {args.log}")
        else:
            errors.extend(log_check(args.log))
    if args.image and not args.image.is_file():
        errors.append(f"QEMU image does not exist: {args.image}")
    if not args.source_only and not args.log:
        errors.append("a QEMU evidence log is required unless --source-only is used")
    if errors:
        print("xorg-qemu contract: FAIL")
        for error in errors:
            print(f"  {error}")
        return 1
    print("xorg-qemu contract: PASS")
    if args.log:
        print(f"  evidence: {args.log}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
