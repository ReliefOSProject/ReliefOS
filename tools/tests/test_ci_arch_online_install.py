#!/usr/bin/env python3
"""Check the online installer's pacman configuration and target setup."""

from pathlib import Path
import subprocess
import tempfile
import unittest


ROOT = Path(__file__).resolve().parents[2]
INSTALL = ROOT / "userland/apps/installer/arch-online-install.sh"


class ArchOnlineInstallTests(unittest.TestCase):
    def test_pacman_download_timeout_is_disabled_for_online_install(self):
        script = INSTALL.read_text()
        config = script.split('cat > "$work/pacman.conf" <<CONF\n', 1)[1].split(
            "\nCONF\n", 1
        )[0]
        self.assertIn("DisableDownloadTimeout", config)

    def test_install_retries_before_writing_and_propagates_hook_errors(self):
        source = INSTALL.read_text()
        helper = "install_packages() {\n" + source.split(
            "install_packages() {\n", 1)[1].split("\n}\n", 1)[0] + "\n}\n"
        fixture = r"""
work=$1
fault=$2
sleep() { :; }
stdbuf() {
    shift
    "$@"
}
fixture_pacman() {
    printf '%s\n' "$*" >> "$work/invocations"
    if [[ $fault == download && $(wc -l < "$work/invocations") == 1 ]]; then
        printf '%s\n' 'error: failed to commit transaction (failed to retrieve some files)'
        return 1
    fi
    printf '%s\n' ':: Processing package changes...' 'installing systemd...'
    if [[ $fault == hook ]]; then
        printf '%s\n' 'error: command failed to execute correctly'
    fi
}
pacman=(fixture_pacman)
guest_packages=(core/systemd)
install_packages
"""
        for fault, attempts, result in (("none", 1, 0), ("download", 2, 0), ("hook", 1, 1)):
            with self.subTest(fault=fault), tempfile.TemporaryDirectory() as directory:
                state = Path(directory)
                run = subprocess.run(
                    ["bash", "-eu", "-o", "pipefail", "-c", helper + fixture, "test",
                     directory, fault], capture_output=True, text=True)
                self.assertEqual(run.returncode, result, run.stderr)
                self.assertEqual((state / "invocations").read_text().splitlines(),
                                 [f"--logfile {state}/install-pacman.log -S core/systemd"] * attempts)
                self.assertTrue((state / "packages-downloaded").exists())
                self.assertIn("installing systemd...", run.stdout)

    def test_initialize_target_keyring_before_verifying_kernel_package(self):
        configure = INSTALL.read_text().split('            locale=$6\n', 1)[1]
        keyring = 'chroot "$root" /usr/libexec/reliefos/pacman-keyring'
        bundle = 'bundle=$(chroot "$root" /usr/bin/reliefos-mkbundle'
        self.assertIn(keyring, configure)
        self.assertLess(configure.index(keyring), configure.index(bundle))

    def test_clean_up_target_keyring_before_unmounting_its_devices(self):
        script = INSTALL.read_text()
        cleanup = script.split("        cleanup_mounts() {\n", 1)[1].split(
            "\n        }", 1
        )[0]
        output = subprocess.check_output(["bash", "-eu", "-c", """
            root=/target
            chroot() { printf 'chroot %s\n' "$*"; }
            umount() { printf 'umount %s\n' "$*"; }
            cleanup_mounts() {
        """ + cleanup + """
            }
            target_keyring_started=1
            mounted=(/target/run /target/dev)
            cleanup_mounts
        """], text=True)
        self.assertEqual(output.splitlines(), [
            "chroot /target /usr/bin/gpgconf --homedir /etc/pacman.d/gnupg --kill all",
            "umount -- /target/dev",
            "umount -- /target/run",
        ])


if __name__ == "__main__":
    unittest.main()
