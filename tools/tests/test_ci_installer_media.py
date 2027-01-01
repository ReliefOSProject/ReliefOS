#!/usr/bin/env python3
"""Exercise installer-media discovery and diagnostics with isolated fixtures."""

import os
from pathlib import Path
import shlex
import shutil
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[2]
SESSION = ROOT / "system/installer/installer-session"


class InstallerMediaTests(unittest.TestCase):
    def test_desktop_runs_wifi_tray_through_installer_exit(self):
        for installer_status in (0, 17):
            with self.subTest(installer_status=installer_status), \
                    tempfile.TemporaryDirectory(prefix="installer-wifi-session-") as directory:
                work = Path(directory)
                source = SESSION.read_text()
                for executable in ("icewm-session", "network-controller", "installer"):
                    source = source.replace("/usr/bin/" + executable, str(work / executable))
                entry = work / "session"
                entry.write_text(source)
                entry.chmod(0o755)
                background = """#!/bin/bash
set -eu
name=${0##*/}
if [[ $name == network-controller ]]; then [[ $# == 1 && $1 == --tray ]]; fi
printf '%s\\n' "$$" > "$INSTALLER_SESSION_STATE/$name.pid"
trap 'printf "%s\\n" "$name" >> "$INSTALLER_SESSION_STATE/stopped"; exit 0' TERM
while :; do sleep 0.02; done
"""
                for name in ("icewm-session", "network-controller"):
                    executable = work / name
                    executable.write_text(background)
                    executable.chmod(0o755)
                installer = work / "installer"
                installer.write_text("""#!/bin/bash
set -eu
[[ $# == 1 && $1 == --graphical ]]
for attempt in {1..100}; do
    if [[ -s $INSTALLER_SESSION_STATE/icewm-session.pid &&
          -s $INSTALLER_SESSION_STATE/network-controller.pid ]]; then
        kill -0 "$(< "$INSTALLER_SESSION_STATE/icewm-session.pid")"
        kill -0 "$(< "$INSTALLER_SESSION_STATE/network-controller.pid")"
        exit "$INSTALLER_SESSION_STATUS"
    fi
    sleep 0.01
done
exit 98
""")
                installer.chmod(0o755)
                result = subprocess.run(["bash", str(entry), "--desktop"], text=True,
                                        capture_output=True, timeout=10, env={
                                            **os.environ, "INSTALLER_SESSION_STATE": str(work),
                                            "INSTALLER_SESSION_STATUS": str(installer_status),
                                            "DBUS_SESSION_BUS_ADDRESS": "",
                                        })
                self.assertEqual(result.returncode, installer_status, result.stderr)
                self.assertCountEqual((work / "stopped").read_text().splitlines(),
                                      ["icewm-session", "network-controller"])

    def run_session(self, directory, *, first_type="ext4", second_type=None,
                    valid_device="sdb", delay_second=False, fault="",
                    ventoy_status=None, argument="--mount-media"):
        work = Path(directory)
        devices = work / "dev"
        commands = work / "commands"
        media = work / "media"
        devices.mkdir()
        commands.mkdir()
        if fault != "no-devices":
            (devices / "sda").touch()
            if second_type and not delay_second:
                (devices / "sdb").touch()
        if ventoy_status is not None:
            (work / "VTOY").touch()

        source = SESSION.read_text()
        replacements = {
            "    media=/run/reliefosmedia": f"    media={media}",
            "    diagnostic_log=/var/log/installer-media.log":
                f"    diagnostic_log={work / 'diagnostics.log'}",
            "    deadline=$((SECONDS + 60))": "    deadline=$((SECONDS + 1))",
            "    if [[ -f /sys/firmware/acpi/tables/VTOY ]]; then":
                f"    if [[ -f {work / 'VTOY'} ]]; then",
            "    device_root=/dev": f"    device_root={devices}",
            # Only the isolated copy accepts regular-file device fixtures.
            "[[ -b $device ]]": "[[ -f $device ]]",
            "/usr/libexec/reliefos/ventoy-media": str(commands / "ventoy-media"),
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
            "if [[ $INSTALLER_TEST_FAULT == blkid ]]; then\n"
            "  printf 'fixture read error\\n' >&2\n"
            "  exit 8\n"
            "fi\n"
            "device=${!#}\n"
            "case ${device##*/} in\n"
            "  sda) filesystem=$INSTALLER_TEST_FIRST_TYPE ;;\n"
            "  sdb) filesystem=$INSTALLER_TEST_SECOND_TYPE ;;\n"
            "  *) exit 2 ;;\n"
            "esac\n"
            "if [[ ${device##*/} == sda && $INSTALLER_TEST_DELAY_SECOND == 1 && ! -e $INSTALLER_TEST_DEVICE_ROOT/sdb ]]; then\n"
            "  touch \"$INSTALLER_TEST_DEVICE_ROOT/sdb\"\n"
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
            "if [[ $INSTALLER_TEST_FAULT == mount ]]; then\n"
            "  printf 'fixture mount error\\n' >&2\n"
            "  exit 32\n"
            "fi\n"
            "mkdir -p \"$target/install/packages\"\n"
            "if [[ ${device##*/} == $INSTALLER_TEST_VALID_DEVICE ]]; then\n"
            "  printf 'ReliefOS offline installer v1\\n' >\"$target/reliefos.id\"\n"
            "  if [[ $INSTALLER_TEST_FAULT != packages ]]; then\n"
            "    printf 'package\\n' >\"$target/install/packages/packages.lst\"\n"
            "  fi\n"
            "fi\n"
        )
        umount = commands / "umount"
        umount.write_text(
            "#!/bin/bash\n"
            "set -eu\n"
            "[[ $# == 3 && $1 == -q && $2 == -- ]] || exit 2\n"
            "printf '%s\\n' \"$3\" >>\"$INSTALLER_TEST_UMOUNT_LOG\"\n"
            "if [[ $INSTALLER_TEST_FAULT == umount ]]; then\n"
            "  printf 'fixture unmount error\\n' >&2\n"
            "  exit 32\n"
            "fi\n"
            "rm -f -- \"$3/reliefos.id\" \"$3/install/packages/packages.lst\"\n"
        )
        lsblk = commands / "lsblk"
        lsblk.write_text(
            "#!/bin/bash\n"
            "if [[ $INSTALLER_TEST_FAULT == diagnostics ]]; then\n"
            "  printf 'fixture lsblk unavailable\\n' >&2\n"
            "  exit 1\n"
            "fi\n"
            "printf 'NAME SIZE TYPE FSTYPE LABEL MODEL TRAN\\n'\n"
            "printf '/dev/sda 32000000000 disk iso9660 RELIEFOS FixtureUSB usb\\n'\n"
        )
        dmesg = commands / "dmesg"
        dmesg.write_text(
            "#!/bin/bash\n"
            "if [[ $INSTALLER_TEST_FAULT == diagnostics ]]; then\n"
            "  printf 'fixture kernel log unavailable\\n' >&2\n"
            "  exit 1\n"
            "fi\n"
            "if [[ $INSTALLER_TEST_FAULT == journal-history ]]; then exit 0; fi\n"
            "printf '[usb] xHCI root_port=1 attach error=-110 stage=address\\n'\n"
            "printf '[    2.543210] xhci_hcd: port reset failed rc=-110\\n'\n"
            "if [[ $INSTALLER_TEST_FAULT == helper-noise ]]; then\n"
            "  for ((i=0; i<80; ++i)); do\n"
            "    printf '[reliefnt] exec pid=%s path=/usr/libexec/reliefos/ventoy-media pty=0 committed\\n' \"$i\"\n"
            "    printf '[reliefnt] scheduler task exited pid=%s name=ventoy-media code=2\\n' \"$i\"\n"
            "  done\n"
            "fi\n"
            "printf 'unrelated fixture message\\n'\n"
        )
        journalctl = commands / "journalctl"
        journalctl.write_text(
            "#!/bin/bash\n"
            "[[ $* == '-k -b --no-pager --quiet -o cat' ]] || exit 2\n"
            "if [[ $INSTALLER_TEST_FAULT == journal-history ]]; then\n"
            "  printf 'usb: storage cache-query lun=0 sense=6 page=3f rc=-71 bytes=68\\n'\n"
            "  printf 'reliefnt: exec pid=500 path=/usr/libexec/reliefos/ventoy-media pty=0 committed\\n'\n"
            "elif [[ $INSTALLER_TEST_FAULT == diagnostics ]]; then\n"
            "  exit 1\n"
            "fi\n"
        )
        ventoy = commands / "ventoy-media"
        ventoy.write_text(
            "#!/bin/bash\n"
            "printf 'fixture Ventoy handoff result\\n' >&2\n"
            "exit \"$INSTALLER_TEST_VENTOY_STATUS\"\n"
        )
        for command in (blkid, mount, umount, lsblk, dmesg, journalctl, ventoy):
            command.chmod(0o755)

        environment = {
            **os.environ,
            "PATH": f"{commands}:{os.environ['PATH']}",
            "INSTALLER_TEST_FIRST_TYPE": first_type,
            "INSTALLER_TEST_SECOND_TYPE": second_type or "",
            "INSTALLER_TEST_VALID_DEVICE": valid_device,
            "INSTALLER_TEST_DELAY_SECOND": "1" if delay_second else "0",
            "INSTALLER_TEST_FAULT": fault,
            "INSTALLER_TEST_VENTOY_STATUS": str(ventoy_status or 0),
            "INSTALLER_TEST_DEVICE_ROOT": str(devices),
            "INSTALLER_TEST_MOUNT_LOG": str(work / "mount.log"),
            "INSTALLER_TEST_UMOUNT_LOG": str(work / "umount.log"),
        }
        result = subprocess.run(
            ["bash", str(entry), argument],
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
            self.assertFalse((work / "diagnostics.log").exists())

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
            self.assertIn("unsupported filesystem ntfs", result.stderr)

    def test_failure_reports_and_saves_probe_errors_and_usb_diagnostics(self):
        cases = (
            ("blkid", "sda", "filesystem probe failed (blkid exit 8, fixture read error)"),
            ("mount", "sda", "could not mount iso9660 (fixture mount error)"),
            ("marker", "sdb", "missing or invalid reliefos.id (iso9660)"),
            ("packages", "sda", "missing or empty install/packages/packages.lst (iso9660)"),
            ("umount", "sdb", "could not unmount installation media (fixture unmount error)"),
            ("no-devices", "sda", "No candidate block device nodes appeared"),
        )
        for fault, valid_device, message in cases:
            with self.subTest(fault=fault), tempfile.TemporaryDirectory() as directory:
                result, work = self.run_session(
                    directory, first_type="iso9660", valid_device=valid_device, fault=fault,
                )
                self.assertEqual(result.returncode, 1, result.stderr)
                self.assertIn(message, result.stderr)
                self.assertIn("32000000000", result.stderr)
                self.assertIn("[usb] xHCI root_port=1 attach error=-110", result.stderr)
                self.assertNotIn("unrelated fixture message", result.stderr)
                self.assertIn("Alt+F2", result.stderr)
                self.assertEqual((work / "diagnostics.log").read_text(), result.stderr)

    def test_diagnostic_command_works_without_installation_media(self):
        with tempfile.TemporaryDirectory() as directory:
            result, work = self.run_session(directory, argument="--diagnose")
            self.assertEqual(result.returncode, 0, result.stderr)
            self.assertIn("Block devices", result.stdout)
            self.assertIn("[usb] xHCI", result.stdout)
            self.assertIn("xhci_hcd: port reset failed", result.stdout)
            self.assertFalse((work / "mount.log").exists())

    def test_diagnostic_command_reports_unavailable_tools(self):
        with tempfile.TemporaryDirectory() as directory:
            result, _ = self.run_session(directory, fault="diagnostics", argument="--diagnose")
            self.assertEqual(result.returncode, 0, result.stderr)
            self.assertIn("fixture lsblk unavailable", result.stdout)
            self.assertIn("fixture kernel log unavailable", result.stdout)
            self.assertIn("Alt+F2", result.stdout)

    def test_diagnostics_keep_driver_errors_when_helpers_fill_the_log(self):
        with tempfile.TemporaryDirectory() as directory:
            result, _ = self.run_session(directory, fault="helper-noise", argument="--diagnose")
            self.assertEqual(result.returncode, 0, result.stderr)
            self.assertIn("[usb] xHCI root_port=1 attach error=-110", result.stdout)
            self.assertNotIn("name=ventoy-media", result.stdout)
            self.assertNotIn("path=/usr/libexec/reliefos/ventoy-media", result.stdout)

    def test_diagnostics_include_kernel_history_from_the_boot_journal(self):
        with tempfile.TemporaryDirectory() as directory:
            result, _ = self.run_session(directory, fault="journal-history", argument="--diagnose")
            self.assertEqual(result.returncode, 0, result.stderr)
            self.assertIn("page=3f rc=-71 bytes=68", result.stdout)
            self.assertNotIn("path=/usr/libexec/reliefos/ventoy-media", result.stdout)

    def test_ventoy_failure_is_reported_without_falling_back_to_other_disks(self):
        for status in (1, 2):
            with self.subTest(status=status), tempfile.TemporaryDirectory() as directory:
                result, work = self.run_session(directory, ventoy_status=status)
                self.assertEqual(result.returncode, 1, result.stderr)
                self.assertIn("installation medium from Ventoy", result.stderr)
                self.assertEqual(result.stderr.count("fixture Ventoy handoff result"), 1)
                self.assertIn("[usb] xHCI", result.stderr)
                self.assertFalse((work / "mount.log").exists())
                self.assertEqual((work / "diagnostics.log").read_text(), result.stderr)

    def test_ventoy_success_does_not_collect_failure_diagnostics(self):
        with tempfile.TemporaryDirectory() as directory:
            result, work = self.run_session(directory, ventoy_status=0)
            self.assertEqual(result.returncode, 0, result.stderr)
            self.assertIn("fixture Ventoy handoff result", result.stderr)
            self.assertFalse((work / "diagnostics.log").exists())

    def test_root_shell_boot_entry_uses_an_available_vt(self):
        config = (ROOT / "boot/grub/arch-installer.cfg").read_text()
        self.assertIn('console=tty1 console=ttyS0 "$@"', config)
        entry = config.split('menuentry "Install ReliefOS (diagnostics and root shell)"', 1)[1]
        command = next(line.strip() for line in entry.splitlines()
                       if line.strip().startswith("reliefos_live_installer "))
        arguments = shlex.split(command)[1:]
        self.assertEqual(arguments, [
            "reliefos.installer=tty", "plymouth.enable=0", "systemd.show_status=yes",
            "systemd.debug_shell=/dev/tty2",
            "systemd.mask=getty@tty2.service",
        ])

        generator = Path("/usr/lib/systemd/system-generators/systemd-debug-generator")
        if not generator.is_file():
            self.skipTest("systemd debug generator is unavailable on this test host")
        with tempfile.TemporaryDirectory() as directory:
            outputs = [Path(directory) / name for name in ("normal", "early", "late")]
            for output in outputs:
                output.mkdir()
            result = subprocess.run(
                [str(generator), *map(str, outputs)],
                env={**os.environ, "SYSTEMD_PROC_CMDLINE": " ".join(arguments),
                     "SYSTEMD_IN_INITRD": "0"},
                capture_output=True, text=True, timeout=5,
            )
            self.assertEqual(result.returncode, 0, result.stderr)
            early = outputs[1]
            self.assertIn("TTYPath=/dev/tty2", (
                early / "debug-shell.service.d/50-tty.conf"
            ).read_text())
            self.assertTrue((early / "default.target.wants/debug-shell.service").is_symlink())
            self.assertEqual((early / "getty@tty2.service").readlink(), Path("/dev/null"))

    def test_plymouth_is_selected_for_graphical_profiles(self):
        manifest = ROOT / "tools/build/arch-guest-packages.sh"
        for profile in ("icewm", "xfce", "installer", "console"):
            with self.subTest(profile=profile):
                result = subprocess.run(
                    ["bash", "-c", 'source "$1" && reliefos_guest_packages "$2" && '
                     'printf "%s\\n" "${guest_packages[@]}"', "bash", str(manifest), profile],
                    check=True, capture_output=True, text=True,
                )
                self.assertEqual("extra/plymouth" in result.stdout.splitlines(), profile != "console")

    def test_file_manager_and_browser_are_installed_in_the_live_environment(self):
        manifest = ROOT / "tools/build/arch-guest-packages.sh"
        for profile in ("icewm", "xfce", "installer", "console"):
            with self.subTest(profile=profile):
                result = subprocess.run(
                    ["bash", "-c", 'source "$1" && reliefos_guest_packages "$2" && '
                     'printf "%s\\n" "${guest_packages[@]}"', "bash", str(manifest), profile],
                    check=True, capture_output=True, text=True,
                )
                packages = result.stdout.splitlines()
                for package in ("rpr/reliefos-fileman", "ladybird/ladybird"):
                    self.assertEqual(package in packages, profile != "console")
                    self.assertLessEqual(packages.count(package), 1)
                if profile == "installer":
                    self.assertIn("extra/shared-mime-info", packages)

    def test_installer_stages_application_shortcuts_and_browser_defaults(self):
        builder = (ROOT / "tools/build/arch-installer-build.sh").read_text()
        commands = [line for line in builder.splitlines()
                    if line.startswith("install ") and
                    ("/system/installer/icewm/" in line or "/mimeapps.list" in line)]
        self.assertEqual(len(commands), 2)
        with tempfile.TemporaryDirectory(prefix="installer-shortcuts-") as temporary:
            root = Path(temporary)
            subprocess.run(
                ["bash", "-eu", "-c", 'source_root=$1 root=$2\n' + "\n".join(commands),
                 "bash", str(ROOT), str(root)], check=True,
            )
            configuration = root / "etc/reliefos/installer/icewm"
            for name in ("preferences", "theme", "toolbar", "menu"):
                self.assertEqual((configuration / name).read_bytes(),
                                 (ROOT / "system/installer/icewm" / name).read_bytes())
            for name in ("toolbar", "menu"):
                launchers = [shlex.split(line) for line in (configuration / name).read_text().splitlines()]
                self.assertIn(["prog", "File Manager", "reliefos-fileman", "/usr/bin/fileman"], launchers)
                self.assertIn(["prog", "Ladybird", "org.ladybird.Ladybird", "/usr/bin/ladybird"], launchers)
            self.assertEqual((root / "etc/xdg/mimeapps.list").read_bytes(),
                             (ROOT / "packages/arch/reliefos-desktop/mimeapps.list").read_bytes())

    def test_live_desktop_shares_a_bus_and_preserves_installer_exit_status(self):
        if not shutil.which("dbus-run-session"):
            self.skipTest("dbus-run-session is unavailable on this test host")
        with tempfile.TemporaryDirectory(prefix="installer-session-") as temporary:
            work = Path(temporary)
            installer = work / "installer"
            installer.write_text(
                '#!/bin/sh\n'
                'test -n "$DBUS_SESSION_BUS_ADDRESS" || exit 99\n'
                'printf "%s\\n" "$XDG_CURRENT_DESKTOP" "$XDG_SESSION_TYPE"\n'
                'exit "$INSTALLER_TEST_STATUS"\n'
            )
            installer.chmod(0o755)
            session = work / "installer-session"
            source = SESSION.read_text()
            source = source.replace("/usr/bin/icewm-session &", "sleep 30 &")
            source = source.replace("/usr/bin/installer --graphical", shlex.quote(str(installer)))
            session.write_text(source)
            session.chmod(0o755)
            environment = dict(os.environ)
            environment.pop("DBUS_SESSION_BUS_ADDRESS", None)
            for status in (0, 7):
                with self.subTest(status=status):
                    result = subprocess.run(
                        [str(session), "--desktop"],
                        env={**environment, "INSTALLER_TEST_STATUS": str(status)},
                        capture_output=True, text=True, timeout=5,
                    )
                    self.assertEqual(result.returncode, status, result.stderr)
                    self.assertEqual(result.stdout.splitlines(), ["ICEWM", "x11"])

    def test_live_environment_enables_network_services(self):
        assembler = (ROOT / "tools/build/arch-rootfs-install.sh").read_text()
        commands = assembler.split(
            'systemctl --root="$root" enable reliefos-pacman-init.service', 1
        )[1].split("# The new guest", 1)[0]
        commands = 'systemctl --root="$root" enable reliefos-pacman-init.service' + commands
        fixture = r'''
root=/fixture
desktop=$1
systemctl() {
    if [[ $2 == is-enabled ]]; then printf 'enabled\n'; else printf '%s\n' "$*"; fi
}
'''
        for profile in ("installer", "console", "icewm", "xfce"):
            with self.subTest(profile=profile):
                result = subprocess.run(
                    ["bash", "-eu", "-c", fixture + commands, "bash", profile],
                    check=True, capture_output=True, text=True,
                )
                for service in ("systemd-networkd.service", "systemd-resolved.service",
                                "systemd-timesyncd.service"):
                    self.assertIn(service, result.stdout)
                self.assertEqual("reliefos-boot-confirm.service" in result.stdout,
                                 profile != "installer")

    def test_only_graphical_iso_entry_enables_the_splash(self):
        config = (ROOT / "boot/grub/arch-installer.cfg").read_text()
        graphical, console, diagnostic = [
            shlex.split(line)[1:] for line in config.splitlines()
            if line.strip().startswith("reliefos_live_installer ")
        ]
        self.assertIn("splash", graphical)
        self.assertIn("plymouth.graphical", graphical)
        self.assertNotIn("plymouth.enable=0", graphical)
        for arguments in (console, diagnostic):
            self.assertIn("plymouth.enable=0", arguments)
            self.assertNotIn("splash", arguments)

    def test_live_splash_precedes_media_discovery_and_survives_root_switch(self):
        init = (ROOT / "system/installer/live-init").read_text()
        staging = (ROOT / "tools/build/arch-live-initramfs.sh").read_text()
        self.assertIn('install -m644 "$root/etc/os-release" "$root$stage/etc/initrd-release"', staging)
        self.assertIn('ln -s initrd-release "$root$stage/etc/os-release"', staging)
        self.assertIn("/usr/bin/install", staging)
        self.assertLess(init.index("install -Dm644 /usr/share/plymouth/plymouthd.defaults /run/plymouth/plymouthd.defaults"),
                        init.index("plymouthd --mode=boot"))
        self.assertLess(init.index("\nstart_splash\n"), init.index("installer-session --mount-media"))
        self.assertLess(init.index("extract_startup /run/reliefosmedia/install/live.tzst /sysroot"),
                        init.index("plymouth update-root-fs --new-root-dir=/sysroot"))
        handoff = init.index(": > /run/reliefos-plymouth-handoff")
        self.assertLess(init.index("plymouth update-root-fs --new-root-dir=/sysroot"), handoff)
        self.assertLess(handoff, init.index("exec switch_root /sysroot"))
        self.assertIn('trap - ERR\n    stop_splash\n', init)

    def test_live_splash_waits_for_daemon_initialization(self):
        init = (ROOT / "system/installer/live-init").read_text()
        with tempfile.TemporaryDirectory(prefix="live-plymouth-start-") as temporary:
            work = Path(temporary)
            commands = work / "commands"
            commands.mkdir()
            cmdline = work / "cmdline"
            cmdline.write_text("quiet splash plymouth.graphical\n")
            calls = work / "calls"
            for name, content in {
                "install": "#!/bin/bash\nexit 0\n",
                "plymouthd": '#!/bin/bash\nsleep 6\nprintf "daemon-ready\\n" >> "$PLYMOUTH_TEST_STATE"\n',
                "plymouth": '#!/bin/bash\nif [[ $1 == show-splash ]]; then sleep 6; fi\n'
                            'printf "%s\\n" "$*" >> "$PLYMOUTH_TEST_STATE"\n',
            }.items():
                command = commands / name
                command.write_text(content)
                command.chmod(0o755)
            functions = []
            for name in ("stop_splash", "start_splash"):
                body = init.split(name + "() {", 1)[1].split("\n}\n", 1)[0]
                functions.append(name + "() {" + body + "\n}\n")
            source = "\n".join(functions).replace(
                "-c /dev/fb0", "-c /dev/null"
            ).replace("-c /dev/tty1", "-c /dev/null").replace(
                "-e /sys/class/graphics/fb0/dev", '-e "$PLYMOUTH_TEST_FRAMEBUFFER"'
            ).replace("< /proc/cmdline", '< "$PLYMOUTH_TEST_CMDLINE"')
            framebuffer = work / "framebuffer"
            def start():
                return subprocess.run(
                    ["bash", "-eu", "-c", source + '\nsplash_started=0\nstart_splash\nprintf "%s\\n" "$splash_started"\n'],
                    capture_output=True, text=True, timeout=30, env={
                        **os.environ, "PATH": str(commands) + os.pathsep + os.environ["PATH"],
                        "PLYMOUTH_TEST_STATE": str(calls), "PLYMOUTH_TEST_CMDLINE": str(cmdline),
                        "PLYMOUTH_TEST_FRAMEBUFFER": str(framebuffer),
                    },
                )

            result = start()
            self.assertEqual(result.returncode, 0, result.stderr)
            self.assertEqual(result.stdout, "0\n")
            self.assertIn("using text progress", result.stderr)
            self.assertFalse(calls.exists())

            framebuffer.touch()
            result = start()
            self.assertEqual(result.returncode, 0, result.stderr)
            self.assertEqual(result.stdout, "1\n")
            self.assertEqual(calls.read_text().splitlines(), ["daemon-ready", "show-splash"])

    def test_plymouth_theme_staging_preserves_upstream_service_modes(self):
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            subprocess.run(
                ["sh", str(ROOT / "tools/build/install-plymouth-theme.sh"), str(ROOT), str(root)],
                check=True,
            )
            theme = root / "usr/share/plymouth/themes/reliefos"
            self.assertEqual((theme / "logo.png").read_bytes(), (ROOT / "logo.png").read_bytes())
            self.assertIn("ModuleName=script", (theme / "reliefos.plymouth").read_text())
            ready = root / "usr/lib/reliefos/plymouth-ready"
            self.assertEqual(ready.read_bytes(), (ROOT / "system/plymouth/plymouth-ready").read_bytes())
            self.assertTrue(os.access(ready, os.X_OK))
            launcher = root / "usr/lib/reliefos/plymouth-start"
            self.assertEqual(launcher.read_bytes(), (ROOT / "system/plymouth/plymouth-start").read_bytes())
            self.assertTrue(os.access(launcher, os.X_OK))
            self.assertIn("/usr/lib/reliefos/plymouth-start",
                          (ROOT / "system/plymouth/dracut.conf").read_text())
            units = root / "usr/lib/systemd/system"
            for unit, mode in (("start", "boot"), ("halt", "shutdown"),
                               ("poweroff", "shutdown"), ("kexec", "shutdown"),
                               ("reboot", "reboot")):
                config = (units / f"plymouth-{unit}.service.d/50-reliefos.conf").read_text()
                self.assertIn("ConditionKernelCommandLine=plymouth.graphical", config)
                if unit != "start":
                    self.assertIn("After=reliefos-installer.service", config)
                self.assertIn(f"--mode={mode}", config)
                self.assertIn("--no-boot-log", config)
                self.assertNotIn("@MODE@", config)
                if unit == "start":
                    self.assertIn("ConditionPathExists=!/run/reliefos-plymouth-handoff", config)
                    self.assertIn("ExecStart=/usr/lib/reliefos/plymouth-start", config)
                    self.assertIn("--subsystem-match=graphics --subsystem-match=drm", config)
                    self.assertNotIn("--settle", config)

    def test_plymouth_boot_waits_for_fbdev_udev_only_when_no_drm_card_exists(self):
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            fbdev = root / "fb0"
            graphics = root / "graphics"
            graphics.mkdir()
            (graphics / "dev").write_text("29:0\n")
            drm = root / "drm"
            drm.mkdir()
            daemon = root / "plymouthd"
            daemon.write_text("#!/bin/sh\nprintf '%s\\n' \"$@\"\n")
            daemon.chmod(0o755)
            deadline = root / "timeout"
            deadline.write_text("#!/bin/sh\nprintf '%s\\n' \"$@\"\nexit \"${UDEV_STATUS:-0}\"\n")
            deadline.chmod(0o755)
            source = (ROOT / "system/plymouth/plymouth-start").read_text()
            for guest, host in (("/dev/fb0", fbdev), ("/sys/class/drm", drm),
                                ("/sys/class/graphics/fb0", graphics), ("/usr/bin/timeout", deadline),
                                ("/usr/bin/plymouthd", daemon)):
                source = source.replace(guest, str(host))

            def launch(udev_status="0"):
                return subprocess.run(["sh", "-c", source, "test", "--mode=boot"],
                                      capture_output=True, text=True, check=True,
                                      env={**os.environ, "UDEV_STATUS": udev_status})

            self.assertEqual(launch().stdout.splitlines(), ["--mode=boot"])
            fbdev.symlink_to("/dev/null")
            (drm / "card0-HDMI-A-1").mkdir()
            expected = ["-k", "1s", "3s", "/usr/bin/udevadm", "trigger", "--action=add",
                        "--settle", str(graphics), "--mode=boot"]
            self.assertEqual(launch().stdout.splitlines(), expected)
            failed = launch("124")
            self.assertEqual(failed.stdout.splitlines(), expected)
            self.assertIn("framebuffer udev event did not settle", failed.stderr)
            card = drm / "card1"
            card.mkdir()
            (card / "dev").write_text("226:1\n")
            self.assertEqual(launch().stdout.splitlines(), ["--mode=boot"])

    def test_default_iso_build_includes_root_shell_requirements(self):
        build = (ROOT / "tools/build/arch-installer-build.sh").read_text()
        self.assertIn('test -x "$root/usr/lib/systemd/system-generators/systemd-debug-generator"', build)
        self.assertIn('test -r "$root/usr/lib/systemd/system/debug-shell.service"', build)
        self.assertIn('test -x "$root/bin/bash"', build)
        self.assertIn('"$root/etc/systemd/system/debug-shell.service.d/terminal.conf"', build)
        self.assertIn("[Service]\nEnvironment=TERM=xterm\n", build)

    def test_live_startup_stages_time_zones_and_leaves_target_initramfs_on_media(self):
        with tempfile.TemporaryDirectory() as directory:
            work = Path(directory)
            root = work / "root"
            startup = work / "startup"
            relative = Path("usr/lib/reliefos")
            (root / relative / "installer-initramfs").mkdir(parents=True)
            (root / relative / "installer-initramfs/initramfs.cpio").write_bytes(b"target archive")
            (root / relative / "xorg-tty-wrapper").write_text("wrapper\n")
            timezone = Path("usr/share/zoneinfo/Etc/UTC")
            (root / timezone).parent.mkdir(parents=True)
            (root / timezone).write_bytes(b"TZif fixture")
            commands = work / "commands"
            commands.mkdir()
            mock_chroot = commands / "chroot"
            mock_chroot.write_text("#!/bin/sh\nexit 0\n")
            mock_chroot.chmod(0o755)
            subprocess.run(
                ["bash", str(ROOT / "tools/build/arch-live-startup.sh"), str(root), str(startup)],
                env={**os.environ, "PATH": f"{commands}:{os.environ['PATH']}", "SOURCE_DATE_EPOCH": "1"},
                check=True,
            )
            cache = startup / relative / "installer-initramfs"
            self.assertEqual(cache.readlink(), Path("/run/reliefoslive") / relative / cache.name)
            self.assertEqual((startup / relative / "xorg-tty-wrapper").read_text(), "wrapper\n")
            self.assertFalse((startup / timezone).is_symlink())
            self.assertEqual((startup / timezone).read_bytes(), b"TZif fixture")

    def test_installer_font_cache_uses_final_font_directory_timestamps(self):
        build = (ROOT / "tools/build/arch-installer-build.sh").read_text()
        timestamps = build.index('find "$root/usr/share/fonts" -exec touch -h -d "@$epoch" {} +')
        cache = build.index('chroot "$root" /usr/bin/fc-cache --force --system-only')
        startup = build.index('bash "$source_root/tools/build/arch-live-startup.sh"')
        archive = build.index('tar --sort=name --mtime="@$epoch"')
        self.assertLess(timestamps, cache)
        self.assertLess(cache, startup)
        self.assertLess(startup, archive)

    def test_live_payload_requires_matching_identity_and_both_runtime_archives(self):
        with tempfile.TemporaryDirectory() as directory:
            work = Path(directory)
            expected = work / "expected"
            medium = work / "media"
            (medium / "install").mkdir(parents=True)
            function = SESSION.read_text().split("valid_live_payload() {", 1)[1].split(
                "\n}\n", 1)[0]
            function = "valid_live_payload() {" + function.replace(
                "/etc/reliefos/live-image", str(expected)) + "\n}\n"

            def valid():
                return subprocess.run(["bash", "-eu", "-c", function +
                                       'valid_live_payload "$1"', "fixture", str(medium)],
                                      capture_output=True).returncode == 0

            self.assertTrue(valid())
            expected.write_text("image-a\n")
            self.assertFalse(valid())
            (medium / "install/root.sfs").write_bytes(b"squashfs fixture")
            self.assertFalse(valid())
            (medium / "install/live.id").write_text("image-b\n")
            self.assertFalse(valid())
            (medium / "install/live.tzst").write_bytes(b"startup fixture")
            self.assertFalse(valid())
            (medium / "install/live.id").write_text("image-a\n")
            self.assertTrue(valid())
            (medium / "install/live.tzst").write_bytes(b"")
            self.assertFalse(valid())
            (medium / "install/live.tzst").write_bytes(b"startup fixture")
            (medium / "install/root.sfs").write_bytes(b"")
            self.assertFalse(valid())

    def test_live_medium_cleanup_waits_for_runtime_unmount(self):
        with tempfile.TemporaryDirectory() as directory:
            work = Path(directory)
            for name, content in {
                "mountpoint": '#!/bin/bash\nexit "$LIVE_TEST_MOUNTED"\n',
                "umount": '#!/bin/bash\nprintf "%s\\n" "$*" > "$LIVE_TEST_LOG"\n',
            }.items():
                command = work / name
                command.write_text(content)
                command.chmod(0o755)
            log = work / "unmount.log"
            for mounted in (0, 1):
                with self.subTest(mounted=mounted):
                    log.unlink(missing_ok=True)
                    result = subprocess.run(["bash", str(SESSION), "--unmount-media"],
                                            env={**os.environ, "PATH": f"{work}:{os.environ['PATH']}",
                                                 "LIVE_TEST_MOUNTED": str(mounted),
                                                 "LIVE_TEST_LOG": str(log)},
                                            capture_output=True, text=True, timeout=5)
                    self.assertEqual(result.returncode, 0, result.stderr)
                    self.assertEqual(log.exists(), bool(mounted))
                    if mounted:
                        self.assertEqual(log.read_text(), "-q -- /run/reliefosmedia\n")

    def test_service_suppresses_unmounted_cleanup_noise(self):
        service = (ROOT / "system/installer/reliefos-installer.service").read_text()
        self.assertIn(
            "ExecStopPost=-/usr/libexec/reliefos/installer-session --unmount-media",
            service,
        )


if __name__ == "__main__":
    unittest.main()
