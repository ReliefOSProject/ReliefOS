#!/usr/bin/env python3
"""Check installer time-zone ordering, labels and environment cleanup."""
from pathlib import Path
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[1]


def main():
    with tempfile.TemporaryDirectory(prefix="reliefos-installer-timezone-") as directory:
        binary = Path(directory) / "installer-timezone"
        subprocess.run([
            "cc", "-std=gnu11", "-O1", "-g", "-Wall", "-Wextra", "-Werror",
            "-fsanitize=address,undefined", "-fno-sanitize-recover=all",
            "-fno-omit-frame-pointer", "-fno-pie", "-no-pie",
            "tools/tests/installer_timezone_test.c",
            "userland/apps/installer/installer_timezone.c", "-o", str(binary),
        ], cwd=ROOT, check=True)
        zoneinfo = Path(directory) / "zoneinfo"
        zoneinfo.mkdir()
        for region in ("Etc", "America", "Asia", "Europe", "Australia", "Pacific"):
            (zoneinfo / region).symlink_to(Path("/usr/share/zoneinfo") / region)
        (zoneinfo / "Invalid").write_text("This file is not a time zone.\n")
        (zoneinfo / "zone.tab").write_text(
            "# zone.tab fixture\n"
            "US\t+404251-0740023\tAmerica/New_York\n"
            "US\t+340308-1181434\tAmerica/Los_Angeles\tPacific\r\n"
            "NP\t+2743+08519\tAsia/Kathmandu\n"
            "DE\t+5230+01322\tEurope/Berlin\n"
            "AU\t-3352+15113\tAustralia/Sydney\n"
            "US\t+404251-0740023\tAmerica/New_York\n"
            "malformed line\n"
            "XX\t+0000+00000\tEtc/../Etc/UTC\n"
            "XX\t+0000+00000\tInvalid\n"
            "XX\t+0000+00000\tEurope/Does_Not_Exist\n"
            "XX\t+0000+00000\tEtc/UTC\0unwanted\n"
            "NZ\t-4357-17633\tPacific/Chatham"
        )
        subprocess.run([str(binary), str(zoneinfo)], check=True, timeout=10)


if __name__ == "__main__":
    main()
