#!/usr/bin/env python3
"""CI setup installs the selected suite's dependencies without touching the host."""
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest


ROOT = Path(__file__).resolve().parents[2]
INSTALL = ROOT / "scripts/ci/install.sh"
APT_OPTIONS = ["-o", "Acquire::Retries=2", "-o", "Acquire::http::Timeout=25",
               "-o", "Acquire::https::Timeout=25"]


class SetupTests(unittest.TestCase):
    def run_setup(self, *arguments, fail=None):
        with tempfile.TemporaryDirectory() as temporary:
            directory = Path(temporary)
            log = directory / "calls.jsonl"
            sudo = directory / "sudo"
            sudo.write_text(f"#!{sys.executable}\n" +
                            "import json,os,sys\n"
                            "with open(os.environ['TEST_APT_LOG'],'a') as output:\n"
                            "    output.write(json.dumps(sys.argv[1:])+'\\n')\n"
                            "if len(sys.argv)>2 and sys.argv[2]==os.environ.get('TEST_APT_FAIL'):\n"
                            "    sys.exit(42)\n")
            sudo.chmod(0o755)
            environment = dict(os.environ, PATH=str(directory) + os.pathsep + os.environ["PATH"],
                               TEST_APT_LOG=str(log), TEST_APT_FAIL=fail or "")
            environment.pop("RUNNER_ENVIRONMENT", None)
            result = subprocess.run(["bash", str(INSTALL), *arguments], capture_output=True,
                                    text=True, env=environment, check=False)
            calls = [json.loads(line) for line in log.read_text().splitlines()] if log.exists() else []
            return result, calls

    def packages(self, profile):
        result, calls = self.run_setup(profile)
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertEqual(calls[0], ["apt-get", "update", *APT_OPTIONS])
        expected = ["apt-get", "install", *APT_OPTIONS, "--yes", "--no-install-recommends"]
        self.assertEqual(calls[1][:len(expected)], expected)
        self.assertEqual(len(calls), 2)
        packages = calls[1][len(expected):]
        self.assertEqual(len(packages), len(set(packages)), "duplicate install requests")
        return set(packages)

    def test_build_profile_supports_kbuild_and_package_contracts(self):
        self.assertTrue({"clang", "make", "bison", "flex", "gettext", "libncurses-dev",
                         "python3", "gnupg"} <= self.packages("build"))

    def test_kernel_profile_has_filesystem_fixture_tools(self):
        self.assertTrue({"e2fsprogs", "dosfstools", "exfatprogs", "xorriso", "kmod", "cpio",
                         "strace", "util-linux", "pkg-config", "libmbedtls-dev"} <= self.packages("kernel"))

    def test_desktop_and_firmware_profiles_use_only_their_own_tools(self):
        desktop = self.packages("desktop")
        smoke = self.packages("smoke")
        self.assertTrue({"libglib2.0-dev", "libasound2-dev", "xvfb", "libmbedtls-dev",
                         "libarchive-dev", "libxml2-dev", "libcups2-dev", "libpango1.0-dev",
                         "poppler-utils"} <= desktop)
        self.assertTrue({"qemu-system-x86", "qemu-utils", "ovmf", "tesseract-ocr", "mtools"} <= smoke)
        self.assertNotIn("clang", smoke)
        self.assertNotIn("qemu-system-x86", desktop)

    def test_invalid_profile_never_runs_package_manager(self):
        for arguments in ((), ("unknown",), ("",)):
            result, calls = self.run_setup(*arguments)
            self.assertEqual(result.returncode, 2)
            self.assertEqual(calls, [])

    def test_update_and_install_failures_propagate(self):
        result, calls = self.run_setup("kernel", fail="update")
        self.assertEqual(result.returncode, 42)
        self.assertEqual(calls, [["apt-get", "update", *APT_OPTIONS]])
        result, calls = self.run_setup("desktop", fail="install")
        self.assertEqual(result.returncode, 42)
        self.assertEqual(len(calls), 2)


if __name__ == "__main__":
    unittest.main()
