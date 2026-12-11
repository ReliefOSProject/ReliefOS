#!/usr/bin/env python3
"""Check the online installer's pacman configuration and target setup."""

from pathlib import Path
import shlex
import shutil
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
        self.assertIn("ParallelDownloads = 10", config)

    def test_xj380layer_is_selected_only_when_requested(self):
        packages = ROOT / "tools/build/arch-guest-packages.sh"
        preflight = INSTALL.read_text().split("# shellcheck source=/dev/null\n", 1)[1].split(
            "\nrpr_config=", 1
        )[0]
        preflight = preflight.replace("/usr/libexec/reliefos/arch-guest-packages",
                                      shlex.quote(str(packages)))
        command = ('fail() { exit 2; }\ndesktop=$3\n' + preflight
                   + '\nprintf "%s\\n" "${guest_packages[@]}"')
        for desktop in ("icewm", "xfce", "console"):
            argv = ["bash", "-eu", "-c", command, "test", "prepare", "/work",
                    desktop, "automatic", "/target", "C", "Etc/UTC"]
            with self.subTest(desktop=desktop):
                default = subprocess.check_output(argv, text=True).splitlines()
                selected = subprocess.check_output(argv + ["1"], text=True).splitlines()
                self.assertNotIn("rpr/reliefos-xj380layer", default)
                self.assertEqual(subprocess.check_output(argv + ["0"], text=True).splitlines(), default)
                self.assertEqual(selected, default + ["rpr/reliefos-xj380layer"])
                self.assertEqual(subprocess.run(argv + ["2"]).returncode, 2)

    def test_new_target_enables_parallel_downloads(self):
        source = INSTALL.read_text()
        expression = source.split("            sed -i -E 's/^[[:space:]]*#?", 1)[1].split("'", 1)[0]
        expression = "s/^[[:space:]]*#?" + expression
        for line in ("#ParallelDownloads = 5", "  # ParallelDownloads = 5", "ParallelDownloads = 5"):
            with self.subTest(line=line):
                config = ("[options]\n" + line + "\nDownloadUser = alpm\n"
                          "#DisableSandboxFilesystem\n#DisableSandboxSyscalls\n"
                          "SigLevel = Required DatabaseOptional\n[core]\n")
                output = subprocess.check_output(["sed", "-E", expression], input=config, text=True)
                self.assertEqual(output, "[options]\nDisableSandboxFilesystem\nParallelDownloads = 10\n"
                                 "DownloadUser = alpm\n#DisableSandboxSyscalls\n"
                                 "SigLevel = Required DatabaseOptional\n[core]\n")
                self.assertEqual(subprocess.check_output(["sed", "-E", expression], input=output, text=True), output)

    def test_install_retries_before_writing_and_propagates_hook_errors(self):
        source = INSTALL.read_text()
        helper = "install_packages() {\n" + source.split(
            "install_packages() {\n", 1)[1].split("\n}\n", 1)[0] + "\n}\n"
        collector = ROOT / "userland/apps/installer/arch-package-progress.awk"
        helper = helper.replace("/usr/libexec/reliefos/arch-package-progress.awk",
                                shlex.quote(str(collector)))
        gawk = shutil.which("gawk")
        self.assertIsNotNone(gawk, "the Arch progress collector requires GNU awk")
        fixture = r"""work=$1
export FIXTURE_WORK=$work FIXTURE_FAULT=$2
export PATH="$work/bin:$PATH"
sleep() { :; }
pacman=("$work/pacman fixture")
guest_packages=(core/systemd)
install_packages
"""
        pacman = r"""#!/bin/bash
set -eu
work=$FIXTURE_WORK
fault=$FIXTURE_FAULT
[[ -t 1 ]] || exit 70
printf '%s\n' "$*" >> "$work/invocations"
if [[ $fault == command ]]; then exit 9; fi
if [[ $fault == download_all || ( $fault == download && $(wc -l < "$work/invocations") == 1 ) ]]; then
    printf '%s\n' 'error: failed to commit transaction (failed to retrieve some files)'
    exit 1
fi
printf '%s\n' ':: Processing package changes...' 'installing systemd...'
printf '(1/1) installing systemd [###] 100%%\r\n'
if [[ $fault == hook ]]; then
    printf '%s\n' ':: Running post-transaction hooks...' 'error: command failed to execute correctly'
fi
"""
        cases = (("none", 1, 0), ("download", 2, 0), ("hook", 1, 1),
                 ("download_all", 3, 2), ("command", 1, 1))
        for fault, attempts, result in cases:
            with self.subTest(fault=fault), tempfile.TemporaryDirectory(prefix="online install ") as directory:
                state = Path(directory)
                (state / "package-count").write_text("1\n")
                (state / "bin").mkdir()
                (state / "bin/awk").symlink_to(gawk)
                executable = state / "pacman fixture"
                executable.write_text(pacman)
                executable.chmod(0o755)
                run = subprocess.run(
                    ["bash", "-eu", "-o", "pipefail", "-c", helper + fixture, "test",
                     directory, fault], capture_output=True, text=True, timeout=15)
                self.assertEqual(run.returncode, result, run.stdout + run.stderr)
                self.assertEqual((state / "invocations").read_text().splitlines(),
                                 [f"--logfile {state}/install-pacman.log -S core/systemd"] * attempts)
                transaction_started = fault in ("none", "download", "hook")
                self.assertEqual((state / "packages-downloaded").exists(), transaction_started)
                if transaction_started:
                    self.assertIn("installing systemd...", run.stdout)
                    self.assertIn("@reliefos-package 3 1 1 0 0 100 100\tsystemd\t", run.stdout)
                if fault == "hook":
                    self.assertIn("error: command failed to execute correctly", run.stdout)

    def test_join_target_keyring_before_announcing_boot_bundle(self):
        configure = INSTALL.read_text().split('            locale=$6\n', 1)[1]
        keyring = 'chroot "$root" /usr/libexec/reliefos/pacman-keyring'
        bundle = 'bundle=$(chroot "$root" /usr/bin/reliefos-mkbundle'
        wait = 'wait "$keyring_pid"'
        ready = '> "$work/kernel"'
        self.assertIn('reliefos-mkinitramfs --supports-local-queries', configure)
        self.assertLess(configure.index(keyring), configure.index(bundle))
        self.assertLess(configure.index(bundle), configure.index(wait))
        self.assertLess(configure.index(wait), configure.index(ready))

    def test_clean_up_target_keyring_before_unmounting_its_devices(self):
        script = INSTALL.read_text()
        cleanup = script.split("        cleanup_mounts() {\n", 1)[1].split(
            "\n        }", 1
        )[0]
        output = subprocess.check_output(["bash", "-eu", "-c", """
            root=/target
            wait() { printf 'wait %s\n' "$*"; }
            chroot() { printf 'chroot %s\n' "$*"; }
            umount() { printf 'umount %s\n' "$*"; }
            cleanup_mounts() {
        """ + cleanup + """
            }
            target_keyring_started=1
            keyring_pid=42
            mounted=(/target/run /target/dev)
            cleanup_mounts
        """], text=True)
        self.assertEqual(output.splitlines(), [
            "wait 42",
            "chroot /target /usr/bin/gpgconf --homedir /etc/pacman.d/gnupg --kill all",
            "umount -- /target/dev",
            "umount -- /target/run",
        ])


if __name__ == "__main__":
    unittest.main()
