#!/usr/bin/env python3
"""Check the Xorg SDK version contract and graphical package selection."""
import os
from pathlib import Path
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[2]
DRIVERS = ("xf86-video-fbdev", "xf86-input-evdev")


class XorgDriverTests(unittest.TestCase):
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
