"""Run the live root extraction against disposable media and a mounted root."""
from pathlib import Path
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[2]
SCRIPT = ROOT / "system/installer/90reliefos-live/live-root"


class LiveRootTests(unittest.TestCase):
    def test_only_a_complete_matching_root_can_switch(self):
        with tempfile.TemporaryDirectory() as directory:
            work = Path(directory)
            (work / "etc/reliefos").mkdir(parents=True)
            marker = work / "etc/reliefos/live-image"
            marker.write_text("image-A")
            systemd = work / "usr/lib/systemd/systemd"
            systemd.parent.mkdir(parents=True)
            systemd.touch()
            systemd.chmod(0o755)
            archive = work / "live.tzst"
            # Start at the extraction step, after the FUSE mount is ready.
            script = SCRIPT.read_text()
            commands = script[script.index("tar --zstd "):]
            commands = commands.replace("/run/reliefosmedia/install/live.tzst", '"$1"')
            commands = commands.replace("/sysroot", '"$2"').replace(
                "cmp /etc/reliefos/live-image", 'cmp "$3"')

            def extract():
                return subprocess.run(["bash", "-eu", "-c", commands, "test", str(archive),
                                       str(work / "sysroot"), str(marker)], capture_output=True)

            (work / "sysroot").mkdir()
            subprocess.run(["tar", "--zstd", "-cf", str(archive), "etc", "usr"], cwd=work, check=True)
            self.assertEqual(extract().returncode, 0)
            marker.write_text("image-B")
            self.assertNotEqual(extract().returncode, 0)
            marker.write_text("image-A")
            archive.write_bytes(b"truncated archive")
            self.assertNotEqual(extract().returncode, 0)
