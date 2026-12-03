#!/usr/bin/env python3
"""Check the real slot inventory and an isolated pacman kernel-prune transaction."""
import hashlib
import os
from pathlib import Path
import shlex
import shutil
import subprocess
import tempfile
import unittest


ROOT = Path(__file__).resolve().parents[2]
SCRIPT = ROOT / "packages/arch/reliefos-boot/reliefos-kernel-prune"


class KernelPruneTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        missing = [name for name in ("cc", "pkg-config") if not shutil.which(name)]
        if missing:
            raise unittest.SkipTest("native kernel-bundle fixture requires " + ", ".join(missing))
        environment = {**os.environ, "PKG_CONFIG_PATH": "/usr/lib/mbedtls3/pkgconfig:" +
                       os.environ.get("PKG_CONFIG_PATH", "")}
        dependency = subprocess.run(["pkg-config", "--cflags", "--libs", "mbedcrypto >= 3",
                                     "mbedcrypto < 4"], cwd=ROOT, env=environment,
                                    text=True, capture_output=True)
        if dependency.returncode:
            raise unittest.SkipTest("native kernel-bundle fixture requires mbedTLS 3 development files: " +
                                    dependency.stderr.strip())
        flags = shlex.split(dependency.stdout)
        cls.temporary = tempfile.TemporaryDirectory(prefix="reliefos-kernel-prune-")
        cls.addClassCleanup(cls.temporary.cleanup)
        cls.work = Path(cls.temporary.name)
        cls.bundle = cls.work / "kernel-bundle"
        sources = [ROOT / "userland/runtime/src" / (name + ".c") for name in
                   ("kernel_bundle_io", "kernel_bundle_check", "kernel_bundle_slots",
                    "kernel_bundle_publish", "kernel_bundle_sync", "kernel_bundle_retain",
                    "bootloader_publish")]
        subprocess.run(["cc", "-std=gnu11", "-D_GNU_SOURCE", "-O1", "-g", "-Wall", "-Wextra",
                        "-Werror", "-Wl,--wrap=uname", "-Wl,-rpath,/usr/lib/mbedtls3",
                        "-I", str(ROOT / "userland/runtime/include"),
                        str(ROOT / "userland/apps/kernelbundle/main.c"),
                        str(ROOT / "tests/host/kernel_bundle_cli_environment.c"),
                        *map(str, sources), str(ROOT / "userland/runtime/shared/boot_slots.c"),
                        *flags, "-o", str(cls.bundle)], cwd=ROOT, check=True)

    def setUp(self):
        self.fixture = tempfile.TemporaryDirectory(dir=self.work)
        self.addCleanup(self.fixture.cleanup)
        self.root = Path(self.fixture.name)
        self.boot = self.root / "boot"
        self.state = self.boot / "reliefos/state"
        self.state.mkdir(parents=True)
        self.current = "5.3.2-ko1-" + "b" * 12
        marker = self.root / "usr/lib/reliefos/kernel/current-release"
        marker.parent.mkdir(parents=True)
        marker.write_text(self.current + "\n")
        self.env = {**os.environ, "RELIEFOS_TEST_UNAME_RELEASE": self.current}

    def slot(self, name, digit, generation, confirmed):
        release = "5.3.1-ko1-" + digit * 12
        kernel = b"kernel " + digit.encode()
        initramfs = b"initramfs " + digit.encode()
        digest = hashlib.sha256(initramfs).hexdigest()
        record = subprocess.check_output([str(self.bundle), "--encode-slot", release, digit * 64,
                                         hashlib.sha256(kernel).hexdigest(), digest], cwd=ROOT)
        version = self.boot / "reliefos/versions" / release / digest
        version.mkdir(parents=True)
        for member, data in (("kernel.sys", kernel), ("initramfs.cpio", initramfs), ("boot.env", record)):
            (version / member).write_bytes(data)
        (version / "SHA256SUMS").write_text("".join(
            hashlib.sha256((version / member).read_bytes()).hexdigest() + "  " + member + "\n"
            for member in ("kernel.sys", "initramfs.cpio", "boot.env")))
        selected = record.replace(b"reliefos_generation=1\n",
                                  f"reliefos_generation={generation}\n".encode()).rstrip(b"#")
        selected = selected.ljust(1024, b"#")
        (self.state / f"kernel-{name}.env").write_bytes(selected)
        (self.state / f"kernel-{name}.sha256").write_text(
            hashlib.sha256(selected).hexdigest() + f"  kernel-{name}.env\n")
        health = ("# GRUB Environment Block\n" + f"reliefos_boot_generation={generation}\n"
                  + f"reliefos_boot_confirmed={int(confirmed)}\nreliefos_boot_remaining=0\n").encode()
        (self.state / f"kernel-{name}.health").write_bytes(health.ljust(1024, b"#"))
        (self.state / "boot-health-v1").write_text("ReliefOS boot health v1\n")
        return release, version

    def status(self):
        return subprocess.run([str(self.bundle), "--prune-status", str(self.root), str(self.boot)],
                              cwd=ROOT, env=self.env, text=True, capture_output=True)

    def test_inventory_includes_valid_slot_older_than_latest_confirmed(self):
        confirmed, _ = self.slot("A", "a", 8, True)
        other, _ = self.slot("B", "c", 7, False)
        result = self.status()
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        values = dict(line.split("=", 1) for line in result.stdout.splitlines())
        self.assertEqual(values["running_release"], self.current)
        self.assertEqual(values["installed_release"], self.current)
        self.assertEqual(values["confirmed_release"], confirmed)
        self.assertEqual(values["slot_A_release"], confirmed)
        self.assertEqual(values["slot_B_release"], other)
        self.assertEqual(values["slot_B_module_abi"], "c" * 64)
        self.assertEqual(values["slot_B_generation"], "7")

    def test_invalid_slot_is_excluded_and_missing_confirmation_refuses_cleanup(self):
        self.slot("A", "a", 8, True)
        _, version = self.slot("B", "c", 7, False)
        (version / "kernel.sys").write_text("corrupt")
        result = self.status()
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        self.assertNotIn("slot_B_release=", result.stdout)
        (self.state / "kernel-A.health").unlink()
        result = self.status()
        self.assertNotEqual(result.returncode, 0)
        self.assertEqual(result.stdout, "")

    def test_host_root_is_refused_before_any_mutation(self):
        result = subprocess.run(["bash", str(SCRIPT), "/", "/boot"], cwd=ROOT,
                                text=True, capture_output=True)
        self.assertNotEqual(result.returncode, 0)
        self.assertIn("non-ReliefNT host root", result.stderr)

    @unittest.skipUnless(shutil.which("pacman") and shutil.which("unshare"), "needs pacman and unshare")
    def test_real_pacman_protection_lock_abort_and_retry(self):
        available = subprocess.run(["unshare", "--user", "--map-root-user", "--mount", "true"],
                                   cwd=ROOT, text=True, capture_output=True)
        if available.returncode:
            self.skipTest(available.stderr.strip())
        result = subprocess.run(["unshare", "--user", "--map-root-user", "--mount", "--pid", "--fork",
                                 "bash", str(ROOT / "tests/integration/arch-kernel-prune.sh"),
                                 str(self.bundle), str(SCRIPT)], cwd=ROOT, text=True,
                                capture_output=True, timeout=90)
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        print(result.stdout, end="")


if __name__ == "__main__":
    unittest.main()
