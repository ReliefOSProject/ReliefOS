#!/usr/bin/env python3
"""Check the online installer's pacman configuration and target setup."""

from pathlib import Path
import subprocess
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
