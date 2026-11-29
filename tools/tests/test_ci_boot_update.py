#!/usr/bin/env python3
"""Exercise the kernel boot transaction and its durable failure status."""
import json
import hashlib
import os
from pathlib import Path
import shutil
import subprocess
import tempfile
import unittest


ROOT = Path(__file__).resolve().parents[2]
SCRIPT = ROOT / "packages/arch/reliefos-boot/reliefos-boot-update"


class BootUpdateTests(unittest.TestCase):
    def setUp(self):
        self.temporary = tempfile.TemporaryDirectory(prefix="reliefos-boot-update-")
        self.addCleanup(self.temporary.cleanup)
        self.work = Path(self.temporary.name)
        self.root = self.work / "system root"
        self.boot = self.root / "boot"
        self.boot.mkdir(parents=True)
        self.release = "5.3.4-ko1-aabbccddee00"
        self.modules = self.root / "usr/lib/modules" / self.release
        self.modules.mkdir(parents=True)
        marker = self.root / "usr/lib/reliefos/kernel/current-release"
        marker.parent.mkdir(parents=True)
        marker.write_text(self.release + "\n")
        (self.boot / "last-good").write_text("keep")
        self.log = self.work / "calls.jsonl"
        self.bin = self.work / "bin"
        self.bin.mkdir()
        self.command("reliefos-boot-preflight", '''\
import json, os, sys
with open(os.environ["TEST_CALLS"], "a") as stream:
    stream.write(json.dumps(["preflight", *sys.argv[1:]]) + "\\n")
stage = "mount" if sys.argv[2] == "0" else "space"
sys.exit(1 if os.environ.get("TEST_FAILURE") == stage else 0)
''')
        self.command("reliefos-mkbundle", '''\
import json, os, sys
from pathlib import Path
with open(os.environ["TEST_CALLS"], "a") as stream:
    stream.write(json.dumps(["mkbundle", *sys.argv[1:]]) + "\\n")
if os.environ.get("TEST_FAILURE") == "generate":
    sys.exit(1)
release = Path(sys.argv[3]).name
payload = Path(sys.argv[4]) / ".reliefos/kernel-bundles" / release / ("a" * 64)
version = payload / "usr/lib/reliefos/kernel" / release
version.mkdir(parents=True, exist_ok=True)
for name in ("kernel.sys", "initramfs.cpio", "boot.env", "SHA256SUMS"):
    (version / name).write_bytes(b"product")
print(payload)
''')
        self.command("systemctl", '''\
import json, os, sys
with open(os.environ["TEST_CALLS"], "a") as stream:
    stream.write(json.dumps(["systemctl", *sys.argv[1:]]) + "\\n")
sys.exit(1 if os.environ.get("TEST_FAILURE") == "enable" else 0)
''')
        self.command("reliefos-kernel-bundle", '''\
import json, os, sys
from pathlib import Path
if sys.argv[1] == "--boot-status":
    if not os.environ.get("TEST_PUBLISHED"):
        sys.exit(1)
    print("boot_protocol=1")
    print("latest_release=" + Path(sys.argv[2]).parent.name)
    print("latest_initramfs=" + Path(sys.argv[2]).name)
    sys.exit(0)
with open(os.environ["TEST_CALLS"], "a") as stream:
    stream.write(json.dumps(["publish", *sys.argv[1:]]) + "\\n")
if os.environ.get("TEST_FAILURE") == "publish":
    sys.exit(1)
(Path(sys.argv[3]) / "trial").write_text(sys.argv[2])
''')
        self.env = {**os.environ, "PATH": f"{self.bin}:{os.environ['PATH']}",
                    "TEST_CALLS": str(self.log)}

    def command(self, name, body):
        path = self.bin / name
        path.write_text("#!/usr/bin/env python3\n" + body)
        path.chmod(0o755)

    def run_update(self, **overrides):
        return subprocess.run(["bash", str(SCRIPT), str(self.root), str(self.boot)],
                              cwd=ROOT, env={**self.env, **overrides}, text=True, capture_output=True)

    def status(self):
        result = subprocess.run(["bash", str(SCRIPT), "--status", str(self.root)],
                                cwd=ROOT, env=self.env, text=True, capture_output=True, check=True)
        return dict(line.split("=", 1) for line in result.stdout.splitlines())

    def calls(self):
        return [json.loads(line) for line in self.log.read_text().splitlines()]

    def test_complete_update_checks_mount_and_space_enables_confirmation_and_publishes(self):
        result = self.run_update()
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        calls = self.calls()
        self.assertEqual([call[0] for call in calls],
                         ["preflight", "mkbundle", "preflight", "systemctl", "publish"])
        self.assertEqual(calls[0][1:], [str(self.boot), "0"])
        self.assertGreater(int(calls[2][2]), 14)
        self.assertIn("reliefos-boot-confirm.service", calls[3])
        self.assertEqual(calls[4][1], "--publish-installed")
        self.assertEqual((self.boot / "last-good").read_text(), "keep")
        self.assertEqual(self.status(), {"format_version": "1", "state": "complete",
                                         "stage": "complete", "release": self.release, "exit_code": "0"})

    def test_failures_are_recorded_preserve_boot_and_can_be_retried(self):
        for failure in ("mount", "generate", "space", "enable", "publish"):
            with self.subTest(failure=failure):
                result = self.run_update(TEST_FAILURE=failure)
                self.assertNotEqual(result.returncode, 0)
                status = self.status()
                self.assertEqual(status["state"], "failed")
                self.assertEqual(status["stage"], failure)
                self.assertNotEqual(status["exit_code"], "0")
                self.assertEqual((self.boot / "last-good").read_text(), "keep")
                self.assertFalse((self.boot / "trial").exists())
        result = self.run_update()
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        self.assertEqual(self.status()["state"], "complete")

    def test_invalid_current_release_fails_without_touching_boot(self):
        marker = self.root / "usr/lib/reliefos/kernel/current-release"
        marker.write_text("../unsafe\n")
        result = self.run_update()
        self.assertNotEqual(result.returncode, 0)
        self.assertEqual(self.status()["stage"], "release")
        self.assertEqual((self.boot / "last-good").read_text(), "keep")
        self.assertFalse(self.log.exists())

    def test_missing_boot_directory_replaces_previous_success_with_failure(self):
        self.assertEqual(self.run_update().returncode, 0)
        self.assertEqual(self.status()["state"], "complete")
        shutil.rmtree(self.boot)

        result = self.run_update()
        self.assertNotEqual(result.returncode, 0)
        self.assertEqual(self.status()["state"], "failed")
        self.assertEqual(self.status()["stage"], "mount")

    def test_concurrent_updates_run_as_complete_serial_transactions(self):
        command = ["bash", str(SCRIPT), str(self.root), str(self.boot)]
        processes = [subprocess.Popen(command, cwd=ROOT, env=self.env, text=True,
                                      stdout=subprocess.PIPE, stderr=subprocess.PIPE) for _ in range(2)]
        for process in processes:
            stdout, stderr = process.communicate(timeout=30)
            self.assertEqual(process.returncode, 0, stdout + stderr)
        self.assertEqual([call[0] for call in self.calls()],
                         ["preflight", "mkbundle", "preflight", "systemctl", "publish"] * 2)
        self.assertEqual(self.status()["state"], "complete")

    def test_retry_reuses_published_files_without_reserving_their_space(self):
        payload = self.root / ".reliefos/kernel-bundles" / self.release / ("a" * 64)
        version = payload / "usr/lib/reliefos/kernel" / self.release
        version.mkdir(parents=True)
        for name in ("kernel.sys", "initramfs.cpio", "boot.env"):
            (version / name).write_bytes(b"product")
        destination = self.boot / "reliefos/versions" / self.release / ("a" * 64)
        destination.mkdir(parents=True)
        for name in ("kernel.sys", "initramfs.cpio", "boot.env"):
            (destination / name).write_bytes((version / name).read_bytes())
        (destination / "SHA256SUMS").write_text("".join(
            hashlib.sha256((version / name).read_bytes()).hexdigest() + "  " + name + "\n"
            for name in ("kernel.sys", "initramfs.cpio", "boot.env")))
        state = self.boot / "reliefos/state"
        state.mkdir()
        for slot in ("A", "B"):
            for suffix, size in (("env", 1024), ("sha256", 79), ("health", 1024)):
                (state / f"kernel-{slot}.{suffix}").write_bytes(bytes(size))
        (state / "boot-health-v1").write_text("ReliefOS boot health v1\n")

        result = self.run_update()
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        space = [call for call in self.calls() if call[0] == "preflight"][-1]
        self.assertEqual(space[2], "0")

    def test_conflicting_published_file_stops_before_slot_publication(self):
        destination = self.boot / "reliefos/versions" / self.release / ("a" * 64)
        destination.mkdir(parents=True)
        (destination / "kernel.sys").write_text("different kernel")
        result = self.run_update()
        self.assertNotEqual(result.returncode, 0)
        self.assertEqual(self.status()["stage"], "space")
        self.assertFalse((self.boot / "trial").exists())
        self.assertEqual((destination / "kernel.sys").read_text(), "different kernel")

    def test_selected_payload_retry_does_not_reserve_an_unused_slot(self):
        version = self.boot / "reliefos/versions" / self.release / ("a" * 64)
        version.mkdir(parents=True)
        for name in ("kernel.sys", "initramfs.cpio", "boot.env"):
            (version / name).write_bytes(b"product")
        (version / "SHA256SUMS").write_text("".join(
            hashlib.sha256(b"product").hexdigest() + "  " + name + "\n"
            for name in ("kernel.sys", "initramfs.cpio", "boot.env")))
        result = self.run_update(TEST_PUBLISHED="1")
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        space = [call for call in self.calls() if call[0] == "preflight"][-1]
        self.assertEqual(space[2], "0")


if __name__ == "__main__":
    unittest.main()
