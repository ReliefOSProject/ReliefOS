"""The retired application format must not re-enter the runtime or SDK."""
from pathlib import Path
import unittest

ROOT = Path(__file__).resolve().parents[2]


class LegacyApplicationFormatTests(unittest.TestCase):
    def test_format_implementation_and_public_headers_are_absent(self):
        for name in ("include/reliefos/api.h", "include/leonos/api.h",
                     "userland/runtime/src/api.c", "tools/build_api.py"):
            self.assertFalse((ROOT / name).exists(), name)
        objects = (ROOT / "userland/runtime/src/Kbuild").read_text().split()
        self.assertNotIn("api.o", objects)


if __name__ == "__main__":
    unittest.main()
