"""Canonical package paths must participate in validation and license checks."""
from pathlib import Path
import tempfile
import unittest

from check_licenses import check_image
from apk_distribution import EXTERNAL


class PackagingPathsTests(unittest.TestCase):
    def test_media_payloads_are_excluded_from_packages(self):
        self.assertTrue({"EFI", "grub", "reliefos", "leonos", "install"} <= EXTERNAL)
        script = (Path(__file__).parent / "build/apk-stage.sh").read_text()
        self.assertEqual(script.count("for name in EFI grub reliefos leonos install;"), 2)

    def test_canonical_application_requires_its_license(self):
        with tempfile.TemporaryDirectory(prefix="reliefos-license-") as directory:
            root = Path(directory)
            binary = root / "usr/lib/reliefos/apps/sl/sl.elf"
            binary.parent.mkdir(parents=True)
            binary.write_bytes(b"fixture")
            findings = [finding for finding in check_image(root) if finding.component == "sl"]
            self.assertEqual(len(findings), 1)
            self.assertEqual(findings[0].status, "fail")
            license_file = root / "usr/share/licenses/sl/LICENSE"
            license_file.parent.mkdir(parents=True)
            license_file.write_text("fixture license")
            findings = [finding for finding in check_image(root) if finding.component == "sl"]
            self.assertEqual(findings[0].status, "pass")


if __name__ == "__main__":
    unittest.main()
