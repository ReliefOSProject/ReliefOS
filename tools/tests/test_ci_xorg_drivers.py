#!/usr/bin/env python3
"""Check the Xorg SDK version contract and graphical package selection."""
import os
from pathlib import Path
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[2]
DRIVERS = ("xf86-video-fbdev", "xf86-input-evdev", "xf86-input-libinput")


class XorgDriverTests(unittest.TestCase):
    def test_build_root_installs_the_sdk_and_driver_libraries(self):
        recipe = (ROOT / "tools/build/arch-root.Dockerfile").read_text()
        commands = recipe.replace("\\\n", " ").splitlines()
        sdk_install, = [command.split("&&", 1)[0].split() for command in commands
                        if command.startswith("RUN pacman ") and "xorg-server-devel" in command]
        for package in ("xorg-server-devel", "libinput", "libevdev", "libxi", "mtdev"):
            self.assertIn(package, sdk_install)
        self.assertNotIn("xorg-server", sdk_install)

    def test_desktop_drivers_build_without_the_runtime_server_in_the_sdk(self):
        with tempfile.TemporaryDirectory(prefix="reliefos-xorg-build-") as directory:
            work = Path(directory)
            makepkg = work / "makepkg"
            makepkg.write_text(
                '#!/usr/bin/env python3\n'
                'import os\n'
                'from pathlib import Path\n'
                'import sys\n'
                'args = sys.argv[1:]\n'
                'name = Path(args[args.index("--dir") + 1]).name\n'
                'dest = Path(next(arg[8:] for arg in args if arg.startswith("PKGDEST=")))\n'
                'arch = "any" if name == "reliefos-desktop" else "x86_64"\n'
                '(dest / f"{name}-1-1-{arch}.pkg.tar.zst").touch()\n'
                'nodeps = "--nodeps" in args\n'
                'with open(os.environ["XORG_TEST_BUILD_LOG"], "a") as log:\n'
                '    log.write(f"{name} {nodeps}\\n")\n'
            )
            makepkg.chmod(0o755)
            log = work / "build.log"
            subprocess.run([
                "bash", str(ROOT / "tools/build/arch-desktop.sh"), "build",
                str(ROOT), str(work / "output"), "2",
            ], env={**os.environ, "PATH": f"{work}:{os.environ['PATH']}",
                    "XORG_TEST_BUILD_LOG": str(log)},
                text=True, capture_output=True, check=True)
            self.assertEqual(log.read_text().splitlines(), [
                "reliefos-st False", *(f"{driver} True" for driver in DRIVERS),
                "reliefos-desktop True",
            ])

    def test_driver_packages_require_the_server_used_by_the_sdk(self):
        with tempfile.TemporaryDirectory(prefix="reliefos-xorg-sdk-") as directory:
            pacman = Path(directory) / "pacman"
            pacman.write_text(
                '#!/bin/bash\n'
                '[[ $* == "-Q xorg-server-devel" ]] || exit 2\n'
                'printf "xorg-server-devel %s\\n" "$XORG_TEST_SDK_VERSION"\n'
            )
            pacman.chmod(0o755)
            for driver in DRIVERS:
                for version in ("21.1.21-1", "26.1.0-1"):
                    with self.subTest(driver=driver, version=version):
                        result = subprocess.run([
                            "bash", "-c",
                            'source "$1" || exit; printf "%s\\n" "$pkgrel" '
                            '"${depends[@]}" "${makedepends[@]}"',
                            "bash", str(ROOT / "packages/arch" / driver / "PKGBUILD"),
                        ], env={**os.environ, "PATH": f"{directory}:{os.environ['PATH']}",
                                "XORG_TEST_SDK_VERSION": version,
                                "RELIEFOS_KERNEL_PACKAGE_SEQUENCE": "123"},
                            text=True, capture_output=True, check=True)
                        metadata = result.stdout.splitlines()
                        self.assertEqual(metadata[0], "1.123")
                        self.assertIn(f"xorg-server={version}", metadata)
                        self.assertIn(f"xorg-server-devel={version}", metadata)

    def test_driver_metadata_fails_when_the_sdk_is_missing(self):
        with tempfile.TemporaryDirectory(prefix="reliefos-xorg-no-sdk-") as directory:
            pacman = Path(directory) / "pacman"
            pacman.write_text("#!/bin/sh\nexit 1\n")
            pacman.chmod(0o755)
            for driver in DRIVERS:
                with self.subTest(driver=driver):
                    result = subprocess.run([
                        "bash", "-c", 'source "$1"', "bash",
                        str(ROOT / "packages/arch" / driver / "PKGBUILD"),
                    ], env={**os.environ, "PATH": f"{directory}:{os.environ['PATH']}"},
                        text=True, capture_output=True)
                    self.assertNotEqual(result.returncode, 0)

    ## @brief Verify independent mirror URLs retain the reviewed source digests.
    ## @return None after validating every Xorg driver source recipe.
    def test_driver_sources_use_the_buildroot_mirror_and_locked_checksums(self):
        expected = {
            "xf86-video-fbdev": (
                "0.5.1", "9c2bc0fb9af092804138e8d5cb5627cabf2919ef60f0d1544a95c4ac2047f387",
            ),
            "xf86-input-evdev": (
                "2.11.0", "730022de934cc366bb12439daf202a7bfff52a028cf4573e457642e25a071315",
            ),
            "xf86-input-libinput": (
                "1.5.0", "2524c35f196554ea11aef3bba1cf324759454e1d49f98ac026ace2f6003580e6",
            ),
        }
        for driver, (version, digest) in expected.items():
            with self.subTest(driver=driver):
                result = subprocess.run([
                    "bash", "-eu", "-c",
                    'pacman() { printf "xorg-server-devel 26.1.0-1\\n"; }; '
                    'source "$1"; printf "%s\\n" "${source[@]}" "${sha256sums[@]}"',
                    "bash", str(ROOT / "packages/arch" / driver / "PKGBUILD"),
                ], text=True, capture_output=True, check=True)
                self.assertEqual(result.stdout.splitlines(), [
                    f"https://sources.buildroot.net/xdriver_{driver}/{driver}-{version}.tar.xz",
                    digest,
                ])

    def test_fbdev_build_keeps_submodule_function_imports_lazy(self):
        with tempfile.TemporaryDirectory(prefix="reliefos-fbdev-flags-") as directory:
            source = Path(directory) / "xf86-video-fbdev-0.5.1"
            source.mkdir()
            configure = source / "configure"
            configure.write_text(
                '#!/bin/sh\n'
                'printf "%s\\n" "$CFLAGS" "$CXXFLAGS" "$LDFLAGS"\n'
            )
            configure.chmod(0o755)
            result = subprocess.run([
                "bash", "-eu", "-c",
                'pacman() { printf "xorg-server-devel 26.1.0-1\\n"; }; '
                'make() { :; }; source "$1"; srcdir=$2; build', "bash",
                str(ROOT / "packages/arch/xf86-video-fbdev/PKGBUILD"), directory,
            ], env={**os.environ,
                    "CFLAGS": "-O2 -fno-plt -fstack-protector-strong",
                    "CXXFLAGS": "-O2 -fno-plt -fstack-protector-strong",
                    "LDFLAGS": "-Wl,-z,relro -Wl,-z,now -Wl,--as-needed"},
                text=True, capture_output=True, check=True)
            flags = result.stdout.splitlines()
            self.assertEqual(flags[0].split(), ["-O2", "-fstack-protector-strong"])
            self.assertEqual(flags[1].split(), ["-O2", "-fstack-protector-strong"])
            self.assertEqual(flags[2].split(), ["-Wl,-z,relro", "-Wl,--as-needed"])

    def test_graphical_profiles_install_the_rebuilt_drivers(self):
        for profile in ("icewm", "xfce", "installer", "console"):
            with self.subTest(profile=profile):
                result = subprocess.run([
                    "bash", "-c", 'source "$1"; reliefos_guest_packages "$2" || exit; '
                    'printf "%s\\n" "${guest_packages[@]}"', "bash",
                    str(ROOT / "tools/build/arch-guest-packages.sh"), profile,
                ], text=True, capture_output=True, check=True)
                packages = result.stdout.splitlines()
                for driver in DRIVERS:
                    self.assertEqual(f"rpr/{driver}" in packages, profile != "console")
                    self.assertNotIn(f"extra/{driver}", packages)


if __name__ == "__main__":
    unittest.main()
