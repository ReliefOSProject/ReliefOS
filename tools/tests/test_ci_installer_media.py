#!/usr/bin/env python3
"""Exercise installer-media discovery with isolated block-device fixtures."""

import stat
import os
from pathlib import Path
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[2]
SESSION = ROOT / "system/installer/installer-session"


class InstallerMediaTests(unittest.TestCase):
    def make_device(self, path, minor):
        try:
            os.mknod(path, stat.S_IFBLK | 0o600, os.makedev(7, minor))
        except PermissionError as error:
            self.skipTest(f"block-device fixtures require CAP_MKNOD: {error}")

    def run_session(self, directory, *, first_type, second_type=None,
                    valid_device="sdb", delay_second=False):
        work = Path(directory)
        devices = work / "dev"
        commands = work / "commands"
        media = work / "media"
        devices.mkdir()
        commands.mkdir()
        self.make_device(devices / "sda", 251)
        if second_type and not delay_second:
            self.make_device(devices / "sdb", 252)

        source = SESSION.read_text()
        replacements = {
            "    media=/run/reliefosmedia": f"    media={media}",
            "    deadline=$((SECONDS + 60))": "    deadline=$((SECONDS + 3))",
            "    if [[ -f /sys/firmware/acpi/tables/VTOY ]]; then":
                f"    if [[ -f {work / 'VTOY'} ]]; then",
            "    device_root=/dev": f"    device_root={devices}",
        }
        for original, replacement in replacements.items():
            self.assertIn(original, source)
            source = source.replace(original, replacement, 1)
        entry = work / "installer-session"
        entry.write_text(source)

        blkid = commands / "blkid"
        blkid.write_text(
            "#!/bin/bash\n"
            "set -eu\n"
            "device=${!#}\n"
            "case ${device##*/} in\n"
            "  sda) filesystem=$INSTALLER_TEST_FIRST_TYPE ;;\n"
            "  sdb) filesystem=$INSTALLER_TEST_SECOND_TYPE ;;\n"
            "  *) exit 2 ;;\n"
            "esac\n"
            "if [[ ${device##*/} == sda && $INSTALLER_TEST_DELAY_SECOND == 1 && ! -e $INSTALLER_TEST_DEVICE_ROOT/sdb ]]; then\n"
            "  mknod \"$INSTALLER_TEST_DEVICE_ROOT/sdb\" b 7 252\n"
            "fi\n"
            "printf '%s\\n' \"$filesystem\"\n"
        )
        mount = commands / "mount"
        mount.write_text(
            "#!/bin/bash\n"
            "set -eu\n"
            "[[ $# == 7 && $1 == -t && $3 == -o && $5 == -- ]] || exit 2\n"
            "filesystem=$2 device=$6 target=$7\n"
            "printf '%s %s\\n' \"$filesystem\" \"$device\" >>\"$INSTALLER_TEST_MOUNT_LOG\"\n"
            "mkdir -p \"$target/install/packages\"\n"
            "if [[ ${device##*/} == $INSTALLER_TEST_VALID_DEVICE ]]; then\n"
            "  printf 'ReliefOS offline installer v1\\n' >\"$target/reliefos.id\"\n"
            "  printf 'package\\n' >\"$target/install/packages/packages.lst\"\n"
            "fi\n"
        )
        umount = commands / "umount"
        umount.write_text(
            "#!/bin/bash\n"
            "set -eu\n"
            "[[ $# == 3 && $1 == -q && $2 == -- ]] || exit 2\n"
            "printf '%s\\n' \"$3\" >>\"$INSTALLER_TEST_UMOUNT_LOG\"\n"
        )
        for command in (blkid, mount, umount):
            command.chmod(0o755)

        environment = {
            **os.environ,
            "PATH": f"{commands}:{os.environ['PATH']}",
            "INSTALLER_TEST_FIRST_TYPE": first_type,
            "INSTALLER_TEST_SECOND_TYPE": second_type or "",
            "INSTALLER_TEST_VALID_DEVICE": valid_device,
            "INSTALLER_TEST_DELAY_SECOND": "1" if delay_second else "0",
            "INSTALLER_TEST_DEVICE_ROOT": str(devices),
            "INSTALLER_TEST_MOUNT_LOG": str(work / "mount.log"),
            "INSTALLER_TEST_UMOUNT_LOG": str(work / "umount.log"),
        }
        result = subprocess.run(
            ["bash", str(entry), "--mount-media"],
            env=environment,
            capture_output=True,
            text=True,
            timeout=6,
        )
        return result, work

    def test_mounts_fat_media_by_signature_without_requiring_the_iso_label(self):
        with tempfile.TemporaryDirectory(prefix="installer-media-fat-") as directory:
            result, work = self.run_session(directory, first_type="ext4", second_type="vfat")
            self.assertEqual(result.returncode, 0, result.stderr)
            self.assertIn(f"from {work / 'dev/sdb'} (vfat)", result.stderr)
            self.assertEqual((work / "mount.log").read_text().splitlines(), [
                "vfat " + str(work / "dev/sdb"),
            ])
            self.assertFalse((work / "umount.log").exists())

    def test_mounts_a_directly_written_iso9660_image(self):
        with tempfile.TemporaryDirectory(prefix="installer-media-iso-") as directory:
            result, work = self.run_session(
                directory, first_type="iso9660", valid_device="sda"
            )
            self.assertEqual(result.returncode, 0, result.stderr)
            self.assertIn(f"from {work / 'dev/sda'} (iso9660)", result.stderr)
            self.assertEqual((work / "mount.log").read_text().splitlines(), [
                "iso9660 " + str(work / "dev/sda"),
            ])
            self.assertFalse((work / "umount.log").exists())

    def test_retries_after_a_usb_block_device_appears(self):
        with tempfile.TemporaryDirectory(prefix="installer-media-late-usb-") as directory:
            result, work = self.run_session(
                directory, first_type="ext4", second_type="vfat", delay_second=True
            )
            self.assertEqual(result.returncode, 0, result.stderr)
            self.assertIn("(vfat)", result.stderr)
            self.assertIn("vfat " + str(work / "dev/sdb"), (work / "mount.log").read_text())

    def test_ignores_unsupported_filesystems(self):
        with tempfile.TemporaryDirectory(prefix="installer-media-unsupported-") as directory:
            result, work = self.run_session(directory, first_type="ntfs")
            self.assertNotEqual(result.returncode, 0)
            self.assertIn("Could not find the ReliefOS installation medium", result.stderr)
            self.assertFalse((work / "mount.log").exists())

    def test_service_suppresses_unmounted_cleanup_noise(self):
        service = (ROOT / "system/installer/reliefos-installer.service").read_text()
        self.assertIn(
            "ExecStopPost=-/usr/bin/umount -q -- /run/reliefosmedia",
            service,
        )


if __name__ == "__main__":
    unittest.main()
