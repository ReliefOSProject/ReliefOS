#!/usr/bin/env python3
"""Exercise the installed initramfs entry with real cpio archives."""
import gzip
import json
import os
from pathlib import Path
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[2]
SCRIPT = ROOT / "packages/arch/reliefos-boot/reliefos-mkinitramfs"


class InitramfsTests(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory(prefix="reliefos-initramfs-test-")
        self.addCleanup(self.temp.cleanup)
        self.work = Path(self.temp.name)
        self.release = "5.3.4-ko1-aabbccddee00"
        self.abi = "a" * 64
        self.package = f"reliefos-kernel-{self.release}-{self.abi}"
        self.modules = self.work / "modules" / self.release
        self.modules.mkdir(parents=True)
        (self.modules / "module.abi").write_text(self.abi + "\n")
        (self.modules / "config").write_text(
            "CONFIG_BLK_DEV_INITRD=y\nCONFIG_RELIEFNT_INITRAMFS_PADDED_NAMES=y\n"
        )
        (self.modules / "kernel.sys").write_text("kernel")
        self.output = self.work / "boot" / "initramfs.cpio"
        self.output.parent.mkdir()
        self.output.write_bytes(b"previous initramfs")
        self.log = self.work / "calls.jsonl"
        self.bin = self.work / "bin"
        self.bin.mkdir()
        self.command("stat", '''\
import os
print(os.environ["TEST_RUN_STATFS"])
''')
        self.command("pacman-conf", """
import sys
print({"RootDir": "/", "DBPath": "/custom/pacman/"}[sys.argv[1]])
""")
        self.command("pacman", '''\
import json, os, sys
from pathlib import Path
args = sys.argv[1:]
with open(os.environ["TEST_CALLS"], "a") as stream:
    stream.write(json.dumps(["pacman", *args]) + "\\n")
if "-Qoq" in args:
    for path in args[args.index("--") + 1:]:
        print(os.environ.get("TEST_OWNER", os.environ["TEST_PACKAGE"]))
elif "-Qkk" in args:
    report = os.environ.get("TEST_PACMAN_REPORT")
    if report:
        print(report)
        sys.exit(1)
    sys.exit(int(os.environ.get("TEST_PACMAN_RESULT", "0")))
else:
    sys.exit(2)
''')
        self.command("dracut", '''\
import json, os, shutil, sys
with open(os.environ["TEST_CALLS"], "a") as stream:
    stream.write(json.dumps(["dracut", *sys.argv[1:]]) + "\\n")
mode = os.environ.get("TEST_DRACUT_MODE", "good")
if mode == "fail":
    sys.exit(1)
if mode == "missing":
    sys.exit(0)
if mode == "empty":
    open(sys.argv[-1], "wb").close()
elif mode == "invalid":
    open(sys.argv[-1], "wb").write(b"not a cpio archive")
else:
    shutil.copyfile(os.environ["TEST_ARCHIVE"], sys.argv[-1])
''')
        self.good_archive = self.archive("init")
        self.no_init_archive = self.archive("other")
        self.env = {**os.environ, "PATH": f"{self.bin}:{os.environ['PATH']}",
                    "TEST_CALLS": str(self.log), "TEST_PACKAGE": self.package,
                    "TEST_ARCHIVE": str(self.good_archive),
                    "TEST_RUN_STATFS": "tmpfs 65536 4096", "TMPDIR": ""}

    def command(self, name, body):
        path = self.bin / name
        path.write_text("#!/usr/bin/env python3\n" + body)
        path.chmod(0o755)

    def archive(self, member):
        directory = self.work / f"content-{member}"
        directory.mkdir()
        (directory / member).write_text("#!/bin/sh\nexit 0\n")
        archive = self.work / f"{member}.cpio"
        with archive.open("wb") as stream:
            subprocess.run(["cpio", "--quiet", "-o", "-H", "newc"], cwd=directory,
                           input=f"{member}\n", text=True, stdout=stream, check=True)
        return archive

    def run_entry(self, **overrides):
        result = subprocess.run(["bash", str(SCRIPT), str(self.modules), str(self.output)],
                                cwd=ROOT, env={**self.env, **overrides}, text=True,
                                capture_output=True)
        calls = [json.loads(line) for line in self.log.read_text().splitlines()] if self.log.exists() else []
        return result, calls

    def assert_preserved(self, result):
        self.assertNotEqual(result.returncode, 0, result.stderr)
        self.assertEqual(self.output.read_bytes(), b"previous initramfs")
        self.assertEqual(sorted(path.name for path in self.output.parent.iterdir()), [self.output.name])

    def test_verified_package_generates_and_atomically_replaces_archive(self):
        result, calls = self.run_entry()
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertEqual(self.output.read_bytes(), self.good_archive.read_bytes())
        self.assertEqual(self.output.stat().st_mode & 0o777, 0o644)
        checks = [call for call in calls if call[0] == "pacman"]
        for call in checks:
            self.assertEqual(call[1:7], ["--config", "/dev/null", "--root", "/", "--dbpath", "/custom/pacman/"])
        self.assertTrue(any("-Qkk" in call and self.package in call for call in checks))
        for name in ("kernel.sys", "config", "module.abi"):
            self.assertTrue(any("-Qoq" in call and str(self.modules / name) in call for call in checks))
        dracut, = [call for call in calls if call[0] == "dracut"]
        for option in ("--no-hostonly", "--no-hostonly-cmdline", "--enhanced-cpio",
                       "--no-compress", "--no-early-microcode"):
            self.assertIn(option, dracut)
        self.assertEqual(dracut[dracut.index("--kver") + 1], self.release)
        self.assertEqual(dracut[dracut.index("--kmoddir") + 1], str(self.modules))
        includes = [dracut[index + 1:index + 3]
                    for index, value in enumerate(dracut) if value == "--include"]
        console_policy = "/usr/lib/systemd/system/systemd-vconsole-setup.service.d/10-reliefos-platform.conf"
        self.assertIn([console_policy, console_policy], includes)
        include = dracut.index("--include")
        self.assertEqual(dracut[include + 1:include + 3], [
            "/usr/lib/reliefos/initramfs/59-reliefos-block-state.rules",
            "/usr/lib/udev/rules.d/59-reliefos-block-state.rules",
        ])
        self.assertEqual(dracut[dracut.index("--tmpdir") + 1], "/run")
        self.assertEqual(sorted(path.name for path in self.output.parent.iterdir()), [self.output.name])

    def test_installed_kernel_without_padding_support_uses_standard_cpio(self):
        (self.modules / "config").write_text("CONFIG_BLK_DEV_INITRD=y\n")
        result, calls = self.run_entry()
        self.assertEqual(result.returncode, 0, result.stderr)
        dracut, = [call for call in calls if call[0] == "dracut"]
        self.assertNotIn("--enhanced-cpio", dracut)
        self.assertIn("--no-compress", dracut)

    def test_compressed_archives_follow_selected_kernel_capabilities(self):
        data = self.good_archive.read_bytes()
        for option, compressed in (
            ("gzip", gzip.compress(data, mtime=0)),
            ("zstd", subprocess.run(["zstd", "-q", "--check", "-c"], input=data,
                                    stdout=subprocess.PIPE, check=True).stdout),
        ):
            with self.subTest(codec=option):
                self.log.unlink(missing_ok=True)
                archive = self.work / f"{option}.cpio"
                archive.write_bytes(compressed)
                config = self.modules / "config"
                config.write_text(f"CONFIG_BLK_DEV_INITRD=y\nCONFIG_RD_{option.upper()}=y\n")
                result, calls = self.run_entry(TEST_ARCHIVE=str(archive))
                self.assertEqual(result.returncode, 0, result.stderr)
                self.assertEqual(self.output.read_bytes(), compressed)
                dracut, = [call for call in calls if call[0] == "dracut"]
                self.assertIn(f"--{option}", dracut)
                archive.write_bytes(compressed[:-2])
                result, _ = self.run_entry(TEST_ARCHIVE=str(archive))
                self.assertNotEqual(result.returncode, 0)
                self.assertEqual(self.output.read_bytes(), compressed)
                archive.write_bytes(compressed)
                config.write_text("CONFIG_BLK_DEV_INITRD=y\n")
                result, _ = self.run_entry(TEST_ARCHIVE=str(archive))
                self.assertNotEqual(result.returncode, 0)
                self.assertEqual(self.output.read_bytes(), compressed)

    def test_dracut_keeps_its_default_scratch_if_run_is_small_or_not_tmpfs(self):
        for overrides in ({"TEST_RUN_STATFS": "tmpfs 8192 4096"},
                          {"TEST_RUN_STATFS": "ext2/ext3 65536 4096"},
                          {"TMPDIR": str(self.work)}):
            with self.subTest(overrides=overrides):
                self.log.unlink(missing_ok=True)
                result, calls = self.run_entry(**overrides)
                self.assertEqual(result.returncode, 0, result.stderr)
                dracut, = [call for call in calls if call[0] == "dracut"]
                self.assertNotIn("--tmpdir", dracut)

    def test_invalid_or_missing_output_never_replaces_previous_archive(self):
        for mode in ("fail", "missing", "empty", "invalid"):
            with self.subTest(mode=mode):
                self.assert_preserved(self.run_entry(TEST_DRACUT_MODE=mode)[0])
        self.assert_preserved(self.run_entry(TEST_ARCHIVE=str(self.no_init_archive))[0])
        truncated = self.work / "truncated.cpio"
        truncated.write_bytes(self.good_archive.read_bytes()[:150])
        self.assert_preserved(self.run_entry(TEST_ARCHIVE=str(truncated))[0])

    def test_package_identity_integrity_and_configuration_are_checked(self):
        for overrides in ({"TEST_OWNER": "another-package"}, {"TEST_PACMAN_RESULT": "1"}):
            with self.subTest(overrides=overrides):
                result, calls = self.run_entry(**overrides)
                self.assert_preserved(result)
                self.assertFalse(any(call[0] == "dracut" for call in calls))
        (self.modules / "config").write_text("# CONFIG_BLK_DEV_INITRD is not set\n")
        self.assert_preserved(self.run_entry()[0])
        (self.modules / "module.abi").write_text("invalid\n")
        self.assert_preserved(self.run_entry()[0])

    def test_depmod_index_changes_do_not_hide_kernel_package_damage(self):
        summary = f"{self.package}: 7 total files, 1 altered files"
        index_warning = f"warning: {self.package}: {self.modules}/modules.dep (Modification time mismatch)"
        result, _ = self.run_entry(TEST_PACMAN_REPORT=f"{index_warning}\n{summary}")
        self.assertEqual(result.returncode, 0, result.stderr)

        kernel_warning = f"warning: {self.package}: {self.modules}/kernel.sys (Size mismatch)"
        for report in (f"{kernel_warning}\n{summary}",
                       f"{index_warning}\n{summary}\n{kernel_warning}",
                       f"{index_warning}\n{self.package}: 7 total files, 2 altered files"):
            with self.subTest(report=report):
                result, _ = self.run_entry(TEST_PACMAN_REPORT=report)
                self.assertNotEqual(result.returncode, 0)
                self.assertEqual(self.output.read_bytes(), self.good_archive.read_bytes())


if __name__ == "__main__":
    unittest.main()
