#!/usr/bin/env python3
"""Exercise the packaged per-release setup and official modules-load scanner."""
import os
from pathlib import Path
import re
import shlex
import shutil
import subprocess
import tempfile
import unittest


ROOT = Path(__file__).resolve().parents[2]
SYSTEMD_DIRS = (Path("/usr/lib/systemd"), Path("/lib/systemd"))
LOADERS = [str(directory / "systemd-modules-load") for directory in SYSTEMD_DIRS
           if (directory / "systemd-modules-load").is_file()]
UNIT = next((unit for directory in SYSTEMD_DIRS
             if (unit := directory / "system/systemd-modules-load.service").is_file()), None)
PLATFORM = "modules-load.d/reliefnt-platform.conf"


@unittest.skipUnless(LOADERS and UNIT is not None and shutil.which("systemd-analyze")
                     and shutil.which("unshare") and shutil.which("ldd") and shutil.which("ldconfig")
                     and shutil.which("depmod"),
                     "official systemd tools, kmod and user namespaces are required")
class ModulesLoadTests(unittest.TestCase):
    def setUp(self):
        directory = tempfile.TemporaryDirectory(prefix="reliefos-modules-load-")
        self.addCleanup(directory.cleanup)
        self.work = Path(directory.name)
        self.root = self.work / "root"
        self.root.mkdir()
        binary = self.work / "build/bin/kernel-bundle"
        binary.parent.mkdir(parents=True)
        binary.write_text("#!/bin/sh\nexit 0\n")
        binary.chmod(0o755)
        env = {**os.environ, "pkgdir": str(self.root), "RELIEFOS_SOURCE_ROOT": str(ROOT),
               "RELIEFOS_GLIBC_BUILD_ROOT": str(self.work / "build"),
               "RELIEFOS_KERNEL_PACKAGE_SEQUENCE": "1", "RELIEFOS_GLIBC_RUNTIME_VERSION": "1-1"}
        subprocess.run(["bash", "-euc", 'source "$1"; package', "package",
                        str(ROOT / "packages/arch/reliefos-boot/PKGBUILD")],
                       cwd=ROOT, env=env, check=True, capture_output=True, text=True)
        unit_name = "systemd-modules-load.service"
        dropin_name = "10-reliefos-platform.conf"
        dropin = self.root / "usr/lib/systemd/system" / (unit_name + ".d") / dropin_name
        self.assertTrue(dropin.is_file(), "boot package lacks the per-release modules-load drop-in")
        self.helper = self.root / "usr/libexec/reliefos/modules-load-prepare"
        self.assertTrue(os.access(self.helper, os.X_OK), "modules-load preparation is not executable")

        units = self.work / "units"
        units.mkdir()
        unit = units / unit_name
        shutil.copy2(UNIT, unit)
        dropin_dir = units / (unit_name + ".d")
        dropin_dir.mkdir()
        (dropin_dir / dropin_name).write_text(dropin.read_text().replace(
            "/usr/libexec/reliefos/modules-load-prepare", str(self.helper)))
        result = subprocess.run(["systemd-analyze", "--man=no", "verify", str(unit)],
                                cwd=ROOT, text=True, capture_output=True,
                                env={**os.environ, "SYSTEMD_UNIT_PATH": str(units) + ":",
                                     "SYSTEMD_LOG_LEVEL": "debug", "SYSTEMD_COLORS": "0",
                                     "LC_ALL": "C"})
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        self.unit_dump = result.stdout.split("-> Unit " + unit_name + ":", 1)[1].split("-> Unit ", 1)[0]
        commands = [shlex.split(line.split("Command Line: ", 1)[1])
                    for line in self.unit_dump.splitlines() if "Command Line: " in line]
        self.release = os.uname().release
        self.assertIn(commands, [[[str(self.helper), self.release], [loader]]
                                 for loader in LOADERS])
        self.prepare = ["/" + str(self.helper.relative_to(self.root)), self.release]
        self.scan = commands[1]

        probe = subprocess.run(["unshare", "--user", "--map-root-user", "--mount", "true"],
                               cwd=ROOT, text=True, capture_output=True)
        if probe.returncode:
            self.skipTest("user namespaces unavailable: " + probe.stderr.strip())
        for name in ("bin", "lib", "lib64"):
            (self.root / name).symlink_to("usr/bin" if name == "bin" else "usr/lib")
        # Supply an empty index so libkmod can look up the deliberately absent
        # test names without trying to load any of the host's modules.
        for name in ("modules.order", "modules.builtin", "modules.builtin.modinfo"):
            self.write(f"usr/lib/modules/{self.release}/{name}", "")
        subprocess.run(["depmod", "-b", str(self.root), "-a", self.release],
                       cwd=ROOT, check=True, capture_output=True, text=True)
        cache = subprocess.run(["ldconfig", "-p"], cwd=ROOT, check=True,
                               text=True, capture_output=True).stdout
        kmod = next(line.split(" => ", 1)[1] for line in cache.splitlines()
                    if line.strip().startswith("libkmod.so.2 "))
        for executable in ("/usr/bin/bash", "/usr/bin/mkdir", "/usr/bin/ln", "/usr/bin/readlink",
                           "/usr/bin/rm", self.scan[0], kmod):
            dependencies = subprocess.run(["ldd", executable], cwd=ROOT, check=True,
                                          text=True, capture_output=True).stdout
            for path in {executable, *re.findall(r"/[^\s()]+", dependencies)}:
                destination = self.root / path.lstrip("/")
                destination.parent.mkdir(parents=True, exist_ok=True)
                shutil.copy2(path, destination)
        (self.root / "proc").mkdir()
        self.write("dev/null", "")

    def write(self, path, content):
        destination = self.root / path
        destination.parent.mkdir(parents=True, exist_ok=True)
        destination.write_text(content)
        return destination

    def run_in_root(self, command):
        return subprocess.run(["unshare", "--user", "--map-root-user", "--mount", "bash", "-euc",
                               'mount --rbind /proc "$1/proc"\nexec chroot "$1" "${@:2}"',
                               "modules-load-test", str(self.root), *command],
                              cwd=ROOT, text=True, capture_output=True,
                              env={**os.environ, "SYSTEMD_LOG_LEVEL": "debug", "SYSTEMD_COLORS": "0",
                                   "LC_ALL": "C"})

    def scan_modules(self):
        result = self.run_in_root(self.prepare)
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        result = self.run_in_root(self.scan)
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        return result.stderr

    def test_running_release_and_standard_configs_use_the_official_scanner(self):
        self.assertIn("ConditionPathExists: |/usr/lib/modules/" + self.release + "/" + PLATFORM,
                      self.unit_dump)
        self.assertIn("ConditionCapability: CAP_SYS_MODULE", self.unit_dump)
        self.assertIn("ConditionDirectoryNotEmpty: |/etc/modules-load.d", self.unit_dump)
        self.write("usr/lib/modules/" + self.release + "/" + PLATFORM, "reliefos_test_running\n")
        self.write("usr/lib/modules/installed-newer/" + PLATFORM, "reliefos_test_newer\n")
        self.write("usr/lib/reliefos/kernel/current-release", "installed-newer\n")
        for index, directory in enumerate(("etc", "run", "usr/local/lib", "usr/lib")):
            self.write(directory + "/modules-load.d/standard-" + str(index) + ".conf",
                       "reliefos_test_standard_" + str(index) + "\n")
        output = self.scan_modules()
        self.assertIn("reliefos_test_running", output)
        self.assertNotIn("reliefos_test_newer", output)
        for index in range(4):
            self.assertIn("reliefos_test_standard_" + str(index), output)
        link = self.root / "run" / PLATFORM
        self.assertEqual(os.readlink(link), "/usr/lib/modules/" + self.release + "/" + PLATFORM)
        self.assertIn("reliefos_test_running", self.scan_modules())
        self.assertTrue(link.is_symlink())

    def test_missing_or_empty_platform_list_keeps_standard_scanning(self):
        self.write("etc/modules-load.d/standard.conf", "reliefos_test_standard\n")
        self.assertIn("reliefos_test_standard", self.scan_modules())
        self.assertFalse((self.root / "run" / PLATFORM).is_symlink())
        platform = self.write("usr/lib/modules/" + self.release + "/" + PLATFORM, "")
        self.assertIn("reliefos_test_standard", self.scan_modules())
        self.assertTrue((self.root / "run" / PLATFORM).is_symlink())
        platform.unlink()
        self.assertIn("reliefos_test_standard", self.scan_modules())
        self.assertFalse((self.root / "run" / PLATFORM).is_symlink())

    def test_standard_same_name_configuration_and_mask_take_precedence(self):
        self.write("usr/lib/modules/" + self.release + "/" + PLATFORM, "reliefos_test_platform\n")
        for directory in ("etc", "run", "usr/local/lib", "usr/lib"):
            with self.subTest(directory=directory):
                self.assertIn("reliefos_test_platform", self.scan_modules())
                if directory == "run":
                    (self.root / "run" / PLATFORM).unlink()
                override = self.write(directory + "/" + PLATFORM, "reliefos_test_override\n")
                output = self.scan_modules()
                self.assertIn("reliefos_test_override", output)
                self.assertNotIn("reliefos_test_platform", output)
                self.assertEqual(override.read_text(), "reliefos_test_override\n")
                override.unlink()
        self.assertIn("reliefos_test_platform", self.scan_modules())
        mask = self.root / "etc" / PLATFORM
        mask.symlink_to("/dev/null")
        self.assertNotIn("reliefos_test_platform", self.scan_modules())
        self.assertEqual(os.readlink(mask), "/dev/null")
        self.assertFalse((self.root / "run" / PLATFORM).is_symlink())
        mask.unlink()
        self.write("etc/custom-platform.conf", "reliefos_test_custom\n")
        override = self.root / "run" / PLATFORM
        override.symlink_to("/etc/custom-platform.conf")
        output = self.scan_modules()
        self.assertIn("reliefos_test_custom", output)
        self.assertNotIn("reliefos_test_platform", output)
        self.assertEqual(os.readlink(override), "/etc/custom-platform.conf")

    def test_preparation_failure_is_reported(self):
        self.write("usr/lib/modules/" + self.release + "/" + PLATFORM, "")
        self.write("run/modules-load.d", "cannot create a directory here\n")
        result = self.run_in_root(self.prepare)
        self.assertNotEqual(result.returncode, 0)
        self.assertIn("modules-load.d", result.stderr)
        self.assertIn("ExecStartPre:", self.unit_dump)


if __name__ == "__main__":
    unittest.main()
