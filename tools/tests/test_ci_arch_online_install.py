#!/usr/bin/env python3
"""Keep the online installer tolerant of slow Arch mirror responses."""

from pathlib import Path
import unittest


ROOT = Path(__file__).resolve().parents[2]


class ArchOnlineInstallTests(unittest.TestCase):
    def test_pacman_download_timeout_is_disabled_for_online_install(self):
        script = (ROOT / "userland/apps/installer/arch-online-install.sh").read_text()
        config = script.split('cat > "$work/pacman.conf" <<CONF\n', 1)[1].split(
            "\nCONF\n", 1
        )[0]
        self.assertIn("DisableDownloadTimeout", config)


if __name__ == "__main__":
    unittest.main()
