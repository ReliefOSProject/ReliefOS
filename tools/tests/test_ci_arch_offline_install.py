#!/usr/bin/env python3
"""Check the offline installer's media preflight and target setup."""

from pathlib import Path
import os
import shlex
import shutil
import subprocess
import tempfile
import unittest


ROOT = Path(__file__).resolve().parents[2]
INSTALL = ROOT / "userland/apps/installer/arch-offline-install.sh"


class ArchOfflineInstallTests(unittest.TestCase):
    def test_all_profiles_share_intel_firmware_and_wireless_tools(self):
        manifest = ROOT / "tools/build/arch-guest-packages.sh"
        for profile in ("console", "icewm", "xfce", "installer"):
            with self.subTest(profile=profile):
                packages = subprocess.check_output([
                    "bash", "-eu", "-c", 'source "$1"; reliefos_guest_packages "$2"; '
                    'printf "%s\\n" "${guest_packages[@]}"', "test", str(manifest), profile,
                ], text=True).splitlines()
                for package in ("core/linux-firmware-intel", "core/iw", "core/wpa_supplicant", "extra/iwd"):
                    self.assertEqual(packages.count(package), 1)
                self.assertEqual(packages.count("rpr/reliefos-network-controller"),
                                 0 if profile == "console" else 1)
                self.assertEqual(packages.count("extra/ly"), int(profile in ("icewm", "xfce")))
                self.assertNotIn("extra/xorg-xdm", packages)

    def test_ly_migration_respects_the_selected_display_manager(self):
        hook = (ROOT / "packages/arch/reliefos-desktop/reliefos-desktop.install").read_text()
        # Rebase the two package-created symlinks. Exercise dangling links, as
        # pacman can remove the old unit before post_upgrade runs.
        hook = hook.replace("/etc/systemd/system/", '"$tree"/')
        driver = """
            tree=$1
            systemctl() {
                [ "$*" = "--root=/ add-wants graphical.target ly@tty1.service" ] || exit 2
                [ "$fail" = no ] || return 1
                touch "$tree/ly-enabled"
            }
            post_upgrade
        """
        xdm = "/usr/lib/systemd/system/xdm.service"
        other = "/usr/lib/systemd/system/sddm.service"
        for alias, wanted, fail, enable in ((xdm, False, False, True), (None, True, False, True),
                                            (xdm, True, False, True), (other, True, False, False),
                                            (None, False, False, False), (xdm, True, True, False)):
            with self.subTest(alias=alias, wanted=wanted, fail=fail), tempfile.TemporaryDirectory() as tmp:
                root = Path(tmp)
                manager = root / "display-manager.service"
                link = root / "graphical.target.wants/xdm.service"
                link.parent.mkdir()
                if alias:
                    manager.symlink_to(alias)
                if wanted:
                    link.symlink_to(xdm)
                result = subprocess.run(["sh", "-c", hook + driver, "test", tmp],
                                        env=dict(os.environ, fail="yes" if fail else "no"),
                                        capture_output=True, text=True)
                self.assertEqual(result.returncode, int(fail), result.stderr)
                self.assertEqual((root / "ly-enabled").exists(), enable)
                self.assertEqual(link.is_symlink(), wanted and fail)
                if alias == other or fail:
                    self.assertEqual(os.readlink(manager), alias)
                else:
                    self.assertFalse(manager.is_symlink())

    def test_iwd_module_override_preserves_local_changes(self):
        recipe = ROOT / "packages/arch/reliefos-filesystem"
        with tempfile.TemporaryDirectory(prefix="iwd-defaults-") as temporary:
            stage = Path(temporary)
            backups = subprocess.check_output([
                "bash", "-eu", "-c", 'source "$1/PKGBUILD"; '
                'export RELIEFOS_SOURCE_ROOT=$2; srcdir=$1; startdir=$1; pkgdir=$3; '
                'package; printf "%s\\n" "${backup[@]}"',
                "test", str(recipe), str(ROOT), str(stage),
            ], text=True).splitlines()
            self.assertIn("etc/modules-load.d/pkcs8.conf", backups)
            configuration = stage / "etc/modules-load.d/pkcs8.conf"
            self.assertEqual(configuration.read_bytes(), (recipe / "pkcs8.conf").read_bytes())
            modules = [line for line in configuration.read_text().splitlines()
                       if line and not line.startswith("#")]
            self.assertEqual(modules, [])

    def test_pacman_configuration_uses_only_the_media_cache(self):
        script = INSTALL.read_text()
        config = script.split('cat > "$work/pacman.conf" <<CONF\n', 1)[1].split(
            "\nCONF\n", 1
        )[0]
        self.assertEqual([line for line in config.splitlines() if line.startswith("Server ")],
                         ["Server = file://$work/cache"] * 4)
        self.assertIn("SigLevel = Required DatabaseOptional TrustedOnly", config)
        self.assertIn("[rpr]\nSigLevel = Required TrustedOnly", config)
        self.assertIn("[ladybird]\nSigLevel = Required TrustedOnly", config)
        self.assertNotIn("Include", config)

    def test_xfce_browser_defaults_preserve_custom_configuration(self):
        desktop = ROOT / "packages/arch/reliefos-desktop"
        self.assertEqual((desktop / "xfce-helpers.rc").read_text(),
                         "WebBrowser=org.ladybird.Ladybird\n")
        helper = (desktop / "ladybird-xfce.desktop").read_text()
        self.assertIn("Type=X-XFCE-Helper\n", helper)
        self.assertIn("X-XFCE-Category=WebBrowser\n", helper)
        self.assertIn("X-XFCE-Binaries=ladybird;\n", helper)
        self.assertIn('X-XFCE-CommandsWithParameter=%B "%s";\n', helper)
        session = (desktop / "desktop-session").read_text().split("# Import only", 1)[0]
        session = session.replace("/etc/reliefos/desktop-session", '"$1"')
        session += '\nprintf "%s\\n" "$XDG_CURRENT_DESKTOP" "$XDG_CONFIG_DIRS"\n'
        with tempfile.TemporaryDirectory(prefix="browser-session-") as tmp:
            configuration = Path(tmp) / "desktop-session"
            for profile, current, defaults in (
                    ("icewm", "ICEWM", "/etc/xdg"),
                    ("xfce", "XFCE", "/etc/reliefos/xdg:/etc/xdg")):
                configuration.write_text(profile + "\n")
                for override in (None, "", "/custom/xdg:/etc/xdg"):
                    with self.subTest(profile=profile, override=override):
                        environment = dict(os.environ)
                        environment.pop("XDG_CONFIG_DIRS", None)
                        if override is not None:
                            environment["XDG_CONFIG_DIRS"] = override
                        output = subprocess.check_output(
                            ["sh", "-c", session, "test", configuration],
                            env=environment, text=True)
                        self.assertEqual(output.splitlines(), [current, override or defaults])

    def test_xj380layer_is_selected_only_when_requested(self):
        packages = ROOT / "tools/build/arch-guest-packages.sh"
        arguments = INSTALL.read_text().split("\ncase $mode in\n", 1)[0]
        arguments = arguments.replace("$EUID == 0 && ", "").replace(
            "/usr/libexec/reliefos/arch-guest-packages", shlex.quote(str(packages))
        )
        command = arguments + '\nprintf "%s\\n" "${guest_packages[@]}"'
        with tempfile.TemporaryDirectory(prefix="offline-arguments-") as state:
            for desktop in ("icewm", "xfce", "console"):
                with self.subTest(desktop=desktop):
                    argv = ["bash", "-c", command, "test", "prepare", state, desktop,
                            "/target", "en_US.UTF-8", "Etc/UTC"]
                    default = subprocess.check_output(argv + ["0"], text=True).splitlines()
                    selected = subprocess.check_output(argv + ["1"], text=True).splitlines()
                    self.assertNotIn("rpr/reliefos-xj380layer", default)
                    self.assertEqual("ladybird/ladybird" in default, desktop in ("icewm", "xfce"))
                    self.assertEqual(selected, default + ["rpr/reliefos-xj380layer"])
                    for extra in ([], [""], ["2"], ["0", "1"]):
                        result = subprocess.run(argv + extra, capture_output=True, text=True)
                        self.assertEqual(result.returncode, 1, result.stdout + result.stderr)

    def test_preflight_requires_all_media_files_and_verifies_the_package_set(self):
        script = INSTALL.read_text()
        prepare = script.split("    prepare)\n", 1)[1].split("\n        ;;", 1)[0]
        helpers = script.split("\n(( $# ", 1)[0]
        runner = r"""
work=$1
media=$2
fault=$3
zone=Etc/UTC
locale=en_US.UTF-8
desktop=console
package_selection='console 0'
guest_packages=(core/systemd)
pacman=(pacman_fixture)
mountpoint() { :; }
gpgv() {
    [[ $3 == --keyring && $4 == /usr/lib/reliefos/installer-rpr.gpg &&
       $6 == "$work/db/sync/rpr.db.sig" && $7 == "$work/db/sync/rpr.db" &&
       $fault != database && $fault != clock ]]
}
gpg() {
    if [[ " $* " == *" --list-packets "* ]]; then
        printf '%s\n' ':signature packet: algo 22, keyid 29DD321FA5947C2B' \
            ' version 4, created 1796749927, md5len 0, sigclass 0x00'
        return
    fi
    command gpg "$@"
}
date() {
    if [[ $* == '-u +%s' ]]; then
        if [[ $fault == clock ]]; then printf '1670000000\n'; else printf '1796749928\n'; fi
        return
    fi
    command date "$@"
}
pacman_fixture() {
    case " $* " in
        *" -Sp "*)
            if [[ $fault == plan ]]; then
                printf '../systemd-1:1-1-x86_64.pkg.tar.zst\t4\n'
                return
            fi
            printf 'systemd-1:1-1-x86_64.pkg.tar.zst\t4\n'
            ;;
        *" -Sw "*)
            printf 'verified\n' > "$work/pacman-verify"
            [[ -L $work/cache/systemd-1:1-1-x86_64.pkg.tar.zst &&
               -L $work/cache/systemd-1:1-1-x86_64.pkg.tar.zst.sig &&
               $fault != package_signature ]]
            ;;
        *) return 1 ;;
    esac
}
"""
        prepare = prepare.replace("/usr/lib/reliefos/installer-package-cache/.", '"$media/cache/."')
        script = helpers + "\n" + runner + prepare
        for fault in ("none", "missing", "size", "signature", "plan",
                      "database", "clock", "package_signature", "browser_database_signature"):
            with self.subTest(fault=fault), tempfile.TemporaryDirectory(prefix="offline-media-") as tmp:
                media = Path(tmp) / "media"
                state = Path(tmp) / "state"
                media.mkdir()
                state.mkdir()
                cache = media / "cache"
                cache.mkdir()
                for name in ("rpr.db", "rpr.sig", "core.db", "extra.db", "ladybird.db", "ladybird.sig"):
                    if name == "ladybird.sig" and fault == "browser_database_signature":
                        continue
                    (media / name).touch()
                filename = "systemd-1:1-1-x86_64.pkg.tar.zst"
                (media / "packages.lst").write_text(f"p000001 {filename}\n")
                (cache / filename).symlink_to(media / "p000001.pkg")
                (cache / (filename + ".sig")).symlink_to(media / "p000001.sig")
                if fault != "missing":
                    (media / "p000001.pkg").write_bytes(b"short" if fault == "size" else b"data")
                if fault != "signature":
                    (media / "p000001.sig").write_bytes(b"sig")
                result = subprocess.run(["bash", "-c", script, "test", state, media, fault],
                                        capture_output=True, text=True, timeout=10)
                self.assertEqual(result.returncode == 0, fault == "none", result.stdout + result.stderr)
                self.assertEqual((state / "packages-verified").exists(), fault == "none")
                self.assertEqual((state / "pacman-verify").exists(), fault in ("none", "package_signature"))
                if fault == "clock":
                    self.assertIn("machine clock is earlier than the signed installation media",
                                  result.stderr)
                if fault == "none":
                    self.assertEqual((state / "packages-verified").read_text(), "console 0\n")

    def test_new_target_applies_pacman_options(self):
        source = INSTALL.read_text()
        expression = source.split("            sed -i -E 's/^[[:space:]]*#?", 1)[1].split("'", 1)[0]
        expression = "s/^[[:space:]]*#?" + expression
        for line in ("#ParallelDownloads = 5", "  # ParallelDownloads = 5", "ParallelDownloads = 5"):
            with self.subTest(line=line):
                config = ("[options]\n" + line + "\nColor\n#ILoveCandy\nDownloadUser = alpm\n"
                          "#DisableSandboxFilesystem\n#DisableSandboxSyscalls\n"
                          "SigLevel = Required DatabaseOptional\n[core]\n")
                output = subprocess.check_output(["sed", "-E", expression], input=config, text=True)
                self.assertEqual(output, "[options]\nColor\nILoveCandy\n"
                                 "ParallelDownloads = 10\n"
                                 "DownloadUser = alpm\n#DisableSandboxSyscalls\n"
                                 "SigLevel = Required DatabaseOptional\n[core]\n")
                self.assertEqual(subprocess.check_output(["sed", "-E", expression], input=output, text=True), output)

    def test_install_propagates_pacman_and_hook_errors(self):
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
if [[ $fault == missing ]]; then
    printf '%s\n' 'error: failed to commit transaction (failed to retrieve some files)'
    exit 1
fi
printf '%s\n' ':: Processing package changes...' 'installing systemd...'
printf '(1/1) installing systemd [###] 100%%\r\n'
if [[ $fault == hook ]]; then
    printf '%s\n' ':: Running post-transaction hooks...' 'error: command failed to execute correctly'
fi
"""
        cases = (("none", 0), ("missing", 1), ("hook", 1), ("command", 9))
        for fault, result in cases:
            with self.subTest(fault=fault), tempfile.TemporaryDirectory(prefix="offline install ") as directory:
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
                                 [f"--logfile {state}/install-pacman.log -S core/systemd"])
                if fault in ("none", "hook"):
                    self.assertIn("installing systemd...", run.stdout)
                    self.assertIn("@reliefos-package 2 1 1 100\tsystemd\n", run.stdout)
                if fault == "hook":
                    self.assertIn("error: command failed to execute correctly", run.stdout)

    def test_join_target_keyring_before_announcing_boot_bundle(self):
        configure = INSTALL.read_text().split('            configure_locales\n', 1)[1]
        keyring = 'initialize_target_keyring &'
        bundle = 'bundle=$(chroot "$root" /usr/bin/reliefos-mkbundle'
        wait = 'wait "$keyring_pid"'
        ready = '> "$work/kernel"'
        self.assertIn('reliefos-mkinitramfs --supports-local-queries', configure)
        self.assertLess(configure.index(keyring), configure.index(bundle))
        self.assertLess(configure.index(bundle), configure.index(wait))
        self.assertLess(configure.index(wait), configure.index(ready))

    def test_target_keyring_uses_installed_public_keys_and_copies_persistent_state(self):
        script = INSTALL.read_text()
        helper = script.split("initialize_target_keyring() (\n", 1)[1].split("\n)\n", 1)[0]
        fixture = r"""
work=$1
root=$2
pacman-key() {
    [[ $1 == --gpgdir && $2 == "$work/target-keyring" ]]
    if [[ $3 == --init ]]; then
        mkdir -m 700 -- "$2" "$2/private-keys-v1.d"
        touch -- "$2/private-keys-v1.d/fixture.key" "$2/trustdb.gpg" "$2/S.gpg-agent"
    else
        [[ $3 == --populate-from && $4 == "$root/usr/share/pacman/keyrings" &&
           $5 == --populate && $6 == archlinux && $7 == reliefos-production && $8 == ladybird ]]
    fi
}
gpgconf() {
    [[ $1 == --homedir && $2 == "$work/target-keyring" && $3 == --kill && $4 == all ]]
    [[ ! -e $root/etc/pacman.d/gnupg ]]
}
initialize_target_keyring
"""
        with tempfile.TemporaryDirectory(prefix="offline-keyring-") as directory:
            work = Path(directory)
            root = work / "target"
            selector = root / "usr/libexec/reliefos/rpr-keyring"
            selector.parent.mkdir(parents=True)
            selector.write_text("#!/bin/sh\nprintf 'reliefos-production\\n'\n")
            selector.chmod(0o755)
            subprocess.run(["bash", "-eu", "-c", f"initialize_target_keyring() (\n{helper}\n)\n" + fixture,
                            "test", str(work), str(root)], check=True, timeout=10)
            installed = root / "etc/pacman.d/gnupg"
            self.assertEqual({path.name for path in installed.iterdir()}, {"private-keys-v1.d", "trustdb.gpg"})
            self.assertTrue((root / "var/lib/reliefos/pacman-keyring.ready").is_file())


if __name__ == "__main__":
    unittest.main()
