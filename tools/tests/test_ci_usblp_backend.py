#!/usr/bin/env python3
"""Check the CUPS backend's discovery and URI failure protocol."""

import os
from pathlib import Path
import shlex
import subprocess
import unittest


ROOT = Path(__file__).resolve().parents[2]
BACKEND = ROOT / "packages/arch/reliefos-desktop/reliefnt-usblp"


class USBPrinterBackend(unittest.TestCase):
    def invoke(self, uri, *arguments):
        environment = os.environ.copy()
        environment.pop("DEVICE_URI", None)
        if uri is not None:
            environment["DEVICE_URI"] = uri
        return subprocess.run(
            ["/bin/sh", str(BACKEND), *arguments],
            env=environment,
            text=True,
            capture_output=True,
            check=False,
        )

    def test_no_arguments_always_runs_discovery(self):
        result = self.invoke("invalid:inherited-value")
        self.assertEqual(result.returncode, 0, result.stderr)
        for line in result.stdout.splitlines():
            fields = shlex.split(line)
            self.assertEqual(len(fields), 4, line)
            self.assertEqual(fields[0], "direct", line)
            self.assertTrue(fields[1].startswith("reliefnt-usblp:/dev/usb/lp"), line)
            self.assertEqual(fields[2], "Unknown", line)
            self.assertTrue(fields[3].startswith("ReliefNT USB Printer lp"), line)

    def test_noncanonical_usb_uri_is_rejected(self):
        result = self.invoke("reliefnt-usblp:/dev/usb/lp00", "1", "user", "job", "1", "")
        self.assertEqual(result.returncode, 1)
        self.assertIn("Invalid ReliefNT USB printer URI", result.stderr)

    def test_missing_usb_device_stops_the_queue(self):
        result = self.invoke(
            "reliefnt-usblp:/dev/usb/lp9999999", "1", "user", "job", "1", ""
        )
        self.assertEqual(result.returncode, 4)
        self.assertIn("ReliefNT USB printer is unavailable", result.stderr)


if __name__ == "__main__":
    unittest.main()
