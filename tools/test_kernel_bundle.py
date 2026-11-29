#!/usr/bin/env python3
"""Run the actual runtime bundle validator against native production payloads."""
from runtime_test_dependencies import crypto_flags
import hashlib
import json
import os
import re
import stat
import shutil
from pathlib import Path
import subprocess
import tempfile
import unittest
from unittest import mock
import test_kernel_modules_stage as fixtures

ROOT = Path(__file__).resolve().parents[1]


def inode_key(path):
    info = path.stat()
    return str(info.st_dev) + "-" + str(info.st_ino)


def snapshot_initial_tree(root, durable):
    """The existing accepted ESP starts durable; later changes need fsync."""
    durable.mkdir()
    for path in (root, *root.rglob("*")):
        if path.is_dir():
            data = b"D\n" + b"".join((str(child.stat().st_mode) + "\t" + inode_key(child) + "\t" + child.name + "\n").encode()
                                      for child in sorted(path.iterdir()))
        else:
            assert path.is_file() and not path.is_symlink()
            data = b"F\n" + path.read_bytes()
        (durable / inode_key(path)).write_bytes(data)
    return inode_key(root)


def restore_durable_tree(durable, root_key, recovered):
    """Lose every unsynced inode byte and parent-directory entry change.

    The inode graph models successful file/dir fsync ordering, not arbitrary
    FAT corruption or a device losing writes whose sync already succeeded.
    An allocated but unsynced new inode is recovered empty.
    """
    recovered.mkdir()
    seen = set()

    def visit(key, directory):
        assert key not in seen
        seen.add(key)
        node = durable / key
        data = node.read_bytes() if node.exists() else b"D\n"
        assert data.startswith(b"D\n")
        for line in data[2:].decode().splitlines():
            mode, child_key, name = line.split("\t")
            assert name not in (".", "..") and "/" not in name
            child = directory / name
            if stat.S_ISDIR(int(mode)):
                child.mkdir()
                visit(child_key, child)
            else:
                assert stat.S_ISREG(int(mode))
                node = durable / child_key
                data = node.read_bytes() if node.exists() else b"F\n"
                assert data.startswith(b"F\n")
                child.write_bytes(data[2:])
    visit(root_key, recovered)


class BundleGuestGuard(unittest.TestCase):
    def test_actual_static_recovery_refuses_host_root(self):
        with tempfile.TemporaryDirectory(prefix="reliefos-static-recovery-guard-") as directory:
            trace = Path(directory) / "mutations.trace"
            result = subprocess.run(["strace", "-o", str(trace), "-e",
                "trace=mount,unlink,unlinkat,rename,renameat,mkdir,mkdirat,creat,truncate,ftruncate,pwrite64,fsync,open,openat",
                str(fixtures.RECOVERY), "--recover-running", "/"], text=True, capture_output=True, timeout=10)
            self.assertEqual(result.returncode, 77, result.stdout + result.stderr)
            self.assertIn("refusing mutations", result.stderr)
            self.assertEqual(trace.read_text().strip(), "+++ exited with 77 +++")

    def test_real_host_refused_before_filesystem_mutations(self):
        with tempfile.TemporaryDirectory(prefix="reliefos-bundle-guest-guard-") as directory:
            work = Path(directory)
            binary, trace = work / "probe", work / "mutations.trace"
            subprocess.run(["cc", "-std=gnu11", "-O1", "-g", "-Wall", "-Wextra", "-Werror",
                            "-I", str(ROOT / "userland/runtime/include"),
                            str(ROOT / "tools/tests/kernel_bundle_guest.c"),
                            str(ROOT / "userland/runtime/shared/boot_slots.c"), "-o", str(binary)], check=True)
            result = subprocess.run(["strace", "-o", str(trace), "-e",
                "trace=mount,umount2,unlink,unlinkat,rename,renameat,renameat2,mkdir,mkdirat,mknod,mknodat,"
                "creat,truncate,ftruncate,pwrite64,fsync,fdatasync,open,openat,execve", str(binary)],
                text=True, capture_output=True, timeout=10)
            self.assertEqual(result.returncode, 77, result.stdout + result.stderr)
            self.assertIn("refusing host mutations", result.stderr)
            observed = trace.read_text().splitlines()
            forbidden = re.compile(r"^(mount|umount2|unlink|unlinkat|rename|renameat|renameat2|mkdir|mkdirat|"
                r"mknod|mknodat|creat|truncate|ftruncate|pwrite64|fsync|fdatasync)\(")
            self.assertFalse(any(forbidden.search(line) for line in observed), observed)
            self.assertFalse(any("open" in line and re.search(r"O_(WRONLY|RDWR|CREAT|TRUNC)", line)
                                 for line in observed), observed)
            self.assertEqual(sum(line.startswith("execve(") for line in observed), 1, observed)


class KernelBundle(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.build = tempfile.TemporaryDirectory(prefix="reliefos-runtime-kernel-bundle-")
        cls.addClassCleanup(cls.build.cleanup)
        work = Path(cls.build.name)
        cls.binary = work / "bundle"
        sources = [ROOT / "userland/runtime/src" / (name + ".c") for name in
                   ("kernel_bundle_io", "kernel_bundle_check", "kernel_bundle_slots", "kernel_bundle_publish", "kernel_bundle_sync", "kernel_bundle_retain", "bootloader_publish")]
        sources.append(ROOT / "userland/runtime/shared/boot_slots.c")
        subprocess.run(["cc", "-std=gnu11", "-D_GNU_SOURCE", "-O1", "-g", "-Wall", "-Wextra", "-Werror",
                        "-fsanitize=address,undefined", "-fno-sanitize-recover=all",
                        "-Wl,--wrap=write,--wrap=pwrite,--wrap=fsync,--wrap=renameat",
                        "-I", str(work), "-I", str(ROOT),
                        "-I", str(ROOT / "userland/runtime/include"),
                        str(ROOT / "tests/host/test_kernel_bundle.c"), *map(str, sources),
                        *crypto_flags(), "-o", str(cls.binary)], check=True)
        cls.cli = work / "kernel-bundle"
        subprocess.run(["cc", "-std=gnu11", "-D_GNU_SOURCE", "-O1", "-g", "-Wall", "-Wextra", "-Werror",
                        "-fsanitize=address,undefined", "-fno-sanitize-recover=all", "-Wl,--wrap=uname",
                        "-I", str(ROOT / "userland/runtime/include"),
                        str(ROOT / "userland/apps/kernelbundle/main.c"),
                        str(ROOT / "tests/host/kernel_bundle_cli_environment.c"), *map(str, sources),
                        *crypto_flags(), "-o", str(cls.cli)], check=True)

    def setUp(self):
        fixture = fixtures.ModulesStage("test_real_metadata_dependency_closure_and_stale_output")
        fixture.setUp()
        self.addCleanup(fixture.doCleanups)
        self.fixture = fixture
        fixture.stage()
        self.archive = fixture.work / "early.cpio"
        subprocess.run([str(fixtures.KERNEL_TOOLS), "initramfs-stage", str(ROOT), str(fixture.output),
                        str(fixtures.BUSYBOX), str(fixtures.BUSYBOX.with_name("busybox.links")), str(self.archive), "0", str(fixtures.RECOVERY)], check=True)
        self.payload = fixture.work / "payload"
        subprocess.run([str(fixtures.KERNEL_TOOLS), "kernel-payload", str(fixture.install), str(fixture.output),
                        str(self.archive), str(self.payload)], check=True)
        self.prefix = "usr/lib/reliefos/kernel/" + fixtures.RELEASE + "/"

    def check(self, success=True):
        result = subprocess.run([str(self.binary), "check", str(self.payload), fixtures.RELEASE],
                                text=True, capture_output=True, timeout=10)
        self.assertEqual(result.returncode == 0, success, result.stdout + result.stderr)

    def rehash(self, member):
        path = self.payload / self.prefix / "SHA256SUMS"
        lines = path.read_text().splitlines()
        checksum = hashlib.sha256((self.payload / member).read_bytes()).hexdigest()
        path.write_text("\n".join(checksum + "  " + member if line[66:] == member else line for line in lines) + "\n")

    def add_checksum_product(self, name, contents):
        member = self.prefix + name
        path = self.payload / member
        path.write_bytes(contents)
        sums = self.payload / self.prefix / "SHA256SUMS"
        with sums.open("a") as stream:
            stream.write(hashlib.sha256(contents).hexdigest() + "  " + member + "\n")
        return path

    def installed_bundle_fixture(self):
        """Use the real validator and initramfs entry with a disposable package."""
        work = self.fixture.work
        modules = work / "installed/usr/lib/modules" / fixtures.RELEASE
        shutil.copytree(self.payload / "lib/modules" / fixtures.RELEASE, modules)
        shutil.copyfile(self.payload / self.prefix / "kernel.sys", modules / "kernel.sys")
        with (modules / "config").open("a") as stream:
            stream.write("CONFIG_BLK_DEV_INITRD=y\n")
        owned = sorted(str(path) for path in modules.rglob("*") if path.is_file())
        manifest = work / "owned.json"
        manifest.write_text(json.dumps(owned))
        (modules / "unowned.ko").write_text("user module")
        commands = work / "installed-commands"
        commands.mkdir()
        (commands / "reliefos-kernel-bundle").symlink_to(self.cli)
        initramfs = commands / "reliefos-mkinitramfs"
        shutil.copyfile(ROOT / "packages/arch/reliefos-boot/reliefos-mkinitramfs", initramfs)
        initramfs.chmod(0o755)
        pacman = commands / "pacman"
        pacman.write_text('''#!/usr/bin/env python3
import json, os, sys
owned = json.load(open(os.environ["TEST_OWNED"]))
if "-Qlq" in sys.argv:
    print("\\n".join(owned))
elif "-Qoq" in sys.argv:
    if sys.argv[-1] not in owned:
        sys.exit(1)
    print(os.environ["TEST_PACKAGE"])
elif "-Qkk" in sys.argv:
    report = os.environ.get("TEST_PACMAN_REPORT")
    if report:
        print(report)
        sys.exit(1)
    sys.exit(int(os.environ.get("TEST_PACMAN_FAILURE", "0")))
else:
    sys.exit(2)
''')
        dracut = commands / "dracut"
        dracut.write_text('''#!/usr/bin/env python3
import os, shutil, sys
from pathlib import Path
modules = Path(sys.argv[sys.argv.index("--kmoddir") + 1])
if modules.parts[-3:-1] != ("lib", "modules"):
    print("dracut requires a lib/modules/<release> directory", file=sys.stderr)
    sys.exit(2)
if (modules / "unowned.ko").exists():
    sys.exit(3)
if os.environ.get("TEST_DRACUT_FAILURE"):
    sys.exit(1)
shutil.copyfile(os.environ["TEST_ARCHIVE"], sys.argv[-1])
''')
        pacman.chmod(0o755)
        dracut.chmod(0o755)
        environment = {**os.environ, "PATH": f"{commands}:{os.environ['PATH']}",
                       "TEST_OWNED": str(manifest), "TEST_ARCHIVE": str(self.archive),
                       "TEST_PACKAGE": f"reliefos-kernel-{fixtures.RELEASE}-{fixtures.ABI}"}
        return modules, environment

    def test_boot_update_generates_and_publishes_a_retryable_trial(self):
        modules, environment = self.installed_bundle_fixture()
        root = self.fixture.work / "installed"
        marker = root / "usr/lib/reliefos/kernel/current-release"
        marker.parent.mkdir(parents=True)
        marker.write_text(fixtures.RELEASE + "\n")
        boot = self.fixture.work / "boot"
        (boot / "grub").mkdir(parents=True)
        (boot / "grub/kernel-slots.cfg").write_text("installed selector\n")
        commands = self.fixture.work / "installed-commands"
        (commands / "reliefos-mkbundle").symlink_to(ROOT / "packages/arch/reliefos-boot/reliefos-mkbundle")
        preflight = commands / "reliefos-boot-preflight"
        preflight.write_text('''#!/bin/bash
if [[ ${TEST_ONLY_EXISTING-} && $2 != 0 ]]; then exit 1; fi
''')
        preflight.chmod(0o755)
        systemctl = commands / "systemctl"
        systemctl.write_text("#!/bin/sh\nexit 0\n")
        systemctl.chmod(0o755)
        script = ROOT / "packages/arch/reliefos-boot/reliefos-boot-update"
        command = ["bash", str(script), str(root), str(boot)]

        first = subprocess.run(command, env=environment, text=True, capture_output=True)
        self.assertEqual(first.returncode, 0, first.stdout + first.stderr)
        status = subprocess.check_output([str(self.binary), "boot-status", str(boot)], text=True).strip()
        self.assertEqual(status, "PROTOCOL=1 LATEST=A/1/1/0 CONFIRMED=A/1")
        accepted = (boot / "reliefos/state/kernel-A.env").read_bytes()

        retry = subprocess.run(command, env={**environment, "TEST_ONLY_EXISTING": "1"},
                               text=True, capture_output=True)
        self.assertEqual(retry.returncode, 0, retry.stdout + retry.stderr)
        self.assertEqual((boot / "reliefos/state/kernel-A.env").read_bytes(), accepted)

        revised = self.fixture.work / "revised.cpio"
        revised.write_bytes(self.archive.read_bytes() + bytes(512))
        update = subprocess.run(command, env={**environment, "TEST_ARCHIVE": str(revised)},
                                text=True, capture_output=True)
        self.assertEqual(update.returncode, 0, update.stdout + update.stderr)
        status = subprocess.check_output([str(self.binary), "boot-status", str(boot)], text=True).strip()
        self.assertEqual(status, "PROTOCOL=1 LATEST=B/2/0/1 CONFIRMED=A/1")
        self.assertEqual((boot / "reliefos/state/kernel-A.env").read_bytes(), accepted)
        self.assertIn("state=complete\n", (root / "var/lib/reliefos/boot-update/status").read_text())

    def test_installed_bundle_validates_and_excludes_unowned_modules(self):
        modules, environment = self.installed_bundle_fixture()
        output = self.fixture.work / "installed-bundle"
        script = ROOT / "packages/arch/reliefos-boot/reliefos-mkbundle"
        result = subprocess.run(["bash", str(script), str(modules), str(output)],
                                env=environment, text=True, capture_output=True)
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        result = subprocess.run([str(self.cli), "--inspect", str(output), fixtures.RELEASE],
                                env=environment, text=True, capture_output=True)
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        self.assertIn("kernel_release=" + fixtures.RELEASE + "\n", result.stdout)
        self.assertEqual((output / self.prefix / "initramfs.cpio").read_bytes(), self.archive.read_bytes())
        self.assertEqual((output / "usr/lib/reliefos/kernel/current-release").read_text(), fixtures.RELEASE + "\n")
        self.assertFalse((output / "usr/lib/modules" / fixtures.RELEASE / "unowned.ko").exists())

    def test_persistent_bundle_is_reusable_and_survives_generation_failure(self):
        modules, environment = self.installed_bundle_fixture()
        root = self.fixture.work / "root"
        root.mkdir()
        script = ROOT / "packages/arch/reliefos-boot/reliefos-mkbundle"
        command = ["bash", str(script), "--persist", str(modules), str(root)]
        digest = hashlib.sha256(self.archive.read_bytes()).hexdigest()
        stored = root / ".reliefos/kernel-bundles" / fixtures.RELEASE / digest

        for _ in range(2):
            result = subprocess.run(command, env=environment, text=True, capture_output=True)
            self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
            check = subprocess.run([str(self.cli), "--inspect", str(stored), fixtures.RELEASE],
                                   env=environment, text=True, capture_output=True)
            self.assertEqual(check.returncode, 0, check.stdout + check.stderr)
        original = (stored / self.prefix / "SHA256SUMS").read_bytes()
        result = subprocess.run(command, env={**environment, "TEST_DRACUT_FAILURE": "1"},
                                text=True, capture_output=True)
        self.assertNotEqual(result.returncode, 0)
        self.assertEqual((stored / self.prefix / "SHA256SUMS").read_bytes(), original)

    def test_persistent_bundle_can_report_only_its_generated_path(self):
        modules, environment = self.installed_bundle_fixture()
        root = self.fixture.work / "root with spaces"
        root.mkdir()
        script = ROOT / "packages/arch/reliefos-boot/reliefos-mkbundle"
        result = subprocess.run(["bash", str(script), "--print-path", "--persist",
                                 str(modules), str(root)], env=environment,
                                text=True, capture_output=True)
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        digest = hashlib.sha256(self.archive.read_bytes()).hexdigest()
        stored = root / ".reliefos/kernel-bundles" / fixtures.RELEASE / digest
        self.assertEqual(result.stdout, str(stored) + "\n")
        check = subprocess.run([str(self.cli), "--inspect", str(stored), fixtures.RELEASE],
                               env=environment, text=True, capture_output=True)
        self.assertEqual(check.returncode, 0, check.stdout + check.stderr)

        direct = root / "direct bundle"
        result = subprocess.run(["bash", str(script), "--print-path", str(modules), str(direct)],
                                env=environment, text=True, capture_output=True)
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        self.assertEqual(result.stdout, str(direct) + "\n")

    def test_persistent_bundle_rejects_same_initramfs_with_different_products(self):
        modules, environment = self.installed_bundle_fixture()
        root = self.fixture.work / "root"
        root.mkdir()
        script = ROOT / "packages/arch/reliefos-boot/reliefos-mkbundle"
        command = ["bash", str(script), "--persist", str(modules), str(root)]
        digest = hashlib.sha256(self.archive.read_bytes()).hexdigest()
        stored = root / ".reliefos/kernel-bundles" / fixtures.RELEASE / digest
        result = subprocess.run(command, env=environment, text=True, capture_output=True)
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        before = (stored / "usr/lib/modules" / fixtures.RELEASE / "System.map").read_bytes()

        (modules / "System.map").write_text("different module metadata\n")
        result = subprocess.run(command, env=environment, text=True, capture_output=True)
        self.assertNotEqual(result.returncode, 0)
        self.assertEqual((stored / "usr/lib/modules" / fixtures.RELEASE / "System.map").read_bytes(), before)
        check = subprocess.run([str(self.cli), "--inspect", str(stored), fixtures.RELEASE],
                               env=environment, text=True, capture_output=True)
        self.assertEqual(check.returncode, 0, check.stdout + check.stderr)

    def test_concurrent_persistent_bundle_generation_reuses_one_complete_result(self):
        modules, environment = self.installed_bundle_fixture()
        root = self.fixture.work / "root"
        root.mkdir()
        script = ROOT / "packages/arch/reliefos-boot/reliefos-mkbundle"
        command = ["bash", str(script), "--persist", str(modules), str(root)]
        processes = [subprocess.Popen(command, env=environment, text=True,
                                      stdout=subprocess.PIPE, stderr=subprocess.PIPE) for _ in range(2)]
        results = [process.communicate(timeout=60) for process in processes]
        for process, (stdout, stderr) in zip(processes, results):
            self.assertEqual(process.returncode, 0, stdout + stderr)
        digest = hashlib.sha256(self.archive.read_bytes()).hexdigest()
        stored = root / ".reliefos/kernel-bundles" / fixtures.RELEASE / digest
        check = subprocess.run([str(self.cli), "--inspect", str(stored), fixtures.RELEASE],
                               env=environment, text=True, capture_output=True)
        self.assertEqual(check.returncode, 0, check.stdout + check.stderr)

    def test_persistent_bundle_refuses_a_symlinked_store(self):
        modules, environment = self.installed_bundle_fixture()
        root = self.fixture.work / "root"
        root.mkdir()
        other = self.fixture.work / "other"
        other.mkdir()
        (root / ".reliefos").symlink_to(other, target_is_directory=True)
        script = ROOT / "packages/arch/reliefos-boot/reliefos-mkbundle"
        result = subprocess.run(["bash", str(script), "--persist", str(modules), str(root)],
                                env=environment, text=True, capture_output=True)
        self.assertNotEqual(result.returncode, 0)
        self.assertEqual(list(other.iterdir()), [])

    def test_installed_bundle_regenerates_indexes_after_depmod_hook(self):
        modules, environment = self.installed_bundle_fixture()
        index = modules / "modules.dep"
        index.write_text("unowned.ko:\n")
        package = environment["TEST_PACKAGE"]
        warning = f"warning: {package}: {index} (Modification time mismatch)"
        environment["TEST_PACMAN_REPORT"] = f"{warning}\n{package}: 20 total files, 1 altered files"
        output = self.fixture.work / "regenerated-bundle"
        script = ROOT / "packages/arch/reliefos-boot/reliefos-mkbundle"
        result = subprocess.run(["bash", str(script), str(modules), str(output)],
                                env=environment, text=True, capture_output=True)
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        generated = (output / "usr/lib/modules" / fixtures.RELEASE / "modules.dep").read_text()
        self.assertNotIn("unowned.ko", generated)
        self.assertIn("kernel/helper.ko:", generated)

    def test_installed_bundle_failure_preserves_existing_output(self):
        modules, environment = self.installed_bundle_fixture()
        output = self.fixture.work / "installed-bundle"
        output.mkdir()
        (output / "sentinel").write_text("previous result")
        script = ROOT / "packages/arch/reliefos-boot/reliefos-mkbundle"
        result = subprocess.run(["bash", str(script), str(modules), str(output)],
                                env=environment, text=True, capture_output=True)
        self.assertNotEqual(result.returncode, 0)
        self.assertIn("output already exists", result.stderr)
        self.assertEqual((output / "sentinel").read_text(), "previous result")
        failed = self.fixture.work / "failed-bundle"
        result = subprocess.run(["bash", str(script), str(modules), str(failed)],
                                env={**environment, "TEST_DRACUT_FAILURE": "1"},
                                text=True, capture_output=True)
        self.assertNotEqual(result.returncode, 0)
        self.assertIn("dracut generation failed", result.stderr)
        self.assertFalse(failed.exists())
        self.assertEqual((output / "sentinel").read_text(), "previous result")

    def test_installed_bundle_rejects_missing_and_unsafe_package_files(self):
        modules, environment = self.installed_bundle_fixture()
        manifest = Path(environment["TEST_OWNED"])
        original = json.loads(manifest.read_text())
        script = ROOT / "packages/arch/reliefos-boot/reliefos-mkbundle"
        output = self.fixture.work / "rejected-bundle"

        helper = modules / "kernel/helper.ko"
        backup = helper.with_suffix(".backup")
        helper.rename(backup)
        result = subprocess.run(["bash", str(script), str(modules), str(output)],
                                env=environment, text=True, capture_output=True)
        self.assertNotEqual(result.returncode, 0)
        self.assertIn("package file", result.stderr)
        self.assertFalse(output.exists())
        helper.symlink_to(backup)
        result = subprocess.run(["bash", str(script), str(modules), str(output)],
                                env=environment, text=True, capture_output=True)
        self.assertNotEqual(result.returncode, 0)
        self.assertIn("package file", result.stderr)
        self.assertFalse(output.exists())
        helper.unlink()
        backup.rename(helper)

        manifest.write_text(json.dumps(original + [str(modules / "kernel/../config")]))
        result = subprocess.run(["bash", str(script), str(modules), str(output)],
                                env=environment, text=True, capture_output=True)
        self.assertNotEqual(result.returncode, 0)
        self.assertIn("package file", result.stderr)
        self.assertFalse(output.exists())

        manifest.write_text(json.dumps(original))
        result = subprocess.run(["bash", str(script), str(modules), str(output)],
                                env={**environment, "TEST_PACMAN_FAILURE": "1"},
                                text=True, capture_output=True)
        self.assertNotEqual(result.returncode, 0)
        self.assertIn("package verification failed", result.stderr)
        self.assertFalse(output.exists())

    def test_complete_bundle_corruption_and_module_order(self):
        self.check()
        module = self.payload / f"lib/modules/{fixtures.RELEASE}/kernel/helper.ko"
        original = module.read_bytes()
        module.write_bytes(original + b"corrupt")
        self.check(False)
        module.write_bytes(original)
        self.check()
        member = f"lib/modules/{fixtures.RELEASE}/modules.order"
        (self.payload / member).write_text("kernel/helper.ko\n")
        self.rehash(member)
        self.check(False)

    def test_merged_usr_bundle_publishes_and_restores_without_following_lib_symlink(self):
        modules = self.payload / "usr/lib/modules"
        shutil.move(str(self.payload / "lib/modules"), str(modules))
        (self.payload / "lib").rmdir()
        (self.payload / "lib").symlink_to("usr/lib")
        sums = self.payload / self.prefix / "SHA256SUMS"
        sums.write_text(sums.read_text().replace("  lib/modules/", "  usr/lib/modules/"))

        self.check()
        esp = self.fixture.work / "merged-usr-esp"
        esp.mkdir()
        subprocess.run([str(self.binary), "publish", str(self.payload), str(esp), fixtures.RELEASE], check=True)
        self.assertEqual(subprocess.check_output([str(self.binary), "select", str(esp)], text=True).strip(),
                         "A 1 " + fixtures.RELEASE)
        subprocess.run([str(self.binary), "retain", str(self.payload), fixtures.RELEASE], check=True)
        shutil.rmtree(modules / fixtures.RELEASE)
        subprocess.run([str(self.binary), "restore", str(self.payload), fixtures.RELEASE], check=True)
        self.assertTrue((self.payload / "lib").is_symlink())
        self.check()

        member = f"usr/lib/modules/{fixtures.RELEASE}/kernel/helper.ko"
        (self.payload / member).write_bytes(b"corrupt")
        self.check(False)

    def test_bundle_rejects_mixed_legacy_and_merged_usr_module_paths(self):
        modules = self.payload / "usr/lib/modules"
        shutil.copytree(self.payload / "lib/modules", modules)
        sums = self.payload / self.prefix / "SHA256SUMS"
        name = f"usr/lib/modules/{fixtures.RELEASE}/config"
        with sums.open("a") as stream:
            stream.write(hashlib.sha256((self.payload / name).read_bytes()).hexdigest() + "  " + name + "\n")
        self.check(False)

    def test_symlink_and_nonregular_members_refused_without_blocking(self):
        kernel = self.payload / self.prefix / "kernel.sys"
        original = kernel.read_bytes()
        kernel.unlink()
        os.mkfifo(kernel)
        self.check(False)
        kernel.unlink()
        outside = self.fixture.work / "outside-kernel"
        outside.write_bytes(original)
        kernel.symlink_to(outside)
        self.check(False)

    def test_checksum_list_cannot_escape_or_repeat_members(self):
        sums = self.payload / self.prefix / "SHA256SUMS"
        original = sums.read_bytes()
        sums.write_bytes(original + original.splitlines(keepends=True)[0])
        self.check(False)
        sums.write_bytes(original + ("0" * 64 + "  ../outside\n").encode())
        self.check(False)

    def test_runtime_publication_is_idempotent_and_refuses_before_mutation(self):
        esp = self.fixture.work / "runtime-esp"
        esp.mkdir()
        command = [str(self.binary), "publish", str(self.payload), str(esp), fixtures.RELEASE]
        log = self.fixture.work / "sync-order.log"
        result = subprocess.run(command, text=True, capture_output=True, env={**os.environ, "RELIEFOS_TEST_SYNC_LOG": str(log)})
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        events = log.read_text().splitlines()
        first_boot_write = next(i for i, line in enumerate(events) if line.startswith("W " + str(esp) + "/"))
        products = json.loads((self.payload / "kernel-payload.json").read_text())["files"]
        for name in products:
            self.assertIn("S " + str(self.payload / name), events[:first_boot_write], name)
        record = (esp / "reliefos/state/kernel-A.env").read_bytes()
        before = {str(path.relative_to(esp)): path.read_bytes() for path in esp.rglob("*") if path.is_file()}
        subprocess.run(command, check=True)
        self.assertEqual(before, {str(path.relative_to(esp)): path.read_bytes() for path in esp.rglob("*") if path.is_file()})
        self.assertEqual(len(record), 1024)
        self.assertIn(fixtures.RELEASE, subprocess.check_output([str(self.binary), "select", str(esp)], text=True))
        (self.payload / f"lib/modules/{fixtures.RELEASE}/kernel/helper.ko").write_bytes(b"damaged")
        target = self.fixture.work / "refuse-esp"
        target.mkdir()
        result = subprocess.run([str(self.binary), "publish", str(self.payload), str(target), fixtures.RELEASE], capture_output=True)
        self.assertNotEqual(result.returncode, 0)
        self.assertEqual(list(target.iterdir()), [])

    def test_same_kernel_new_initramfs_keeps_both_pairs_and_metadata_fallback(self):
        esp = self.fixture.work / "same-release-esp"
        esp.mkdir()
        subprocess.run([str(self.binary), "publish", str(self.payload), str(esp), fixtures.RELEASE], check=True)
        old_slot = (esp / "reliefos/state/kernel-A.env").read_bytes()
        old = {str(p.relative_to(esp)): p.read_bytes() for p in (esp / "reliefos/versions").rglob("*") if p.is_file()}
        # Linux newc permits trailing zero padding. This is a different complete
        # early userspace payload with the exact same kernel/module ABI.
        self.archive.write_bytes(self.archive.read_bytes() + bytes(512))
        metadata = self.archive.with_name(self.archive.name + ".json")
        manifest = json.loads(metadata.read_bytes())
        digest = hashlib.sha256(self.archive.read_bytes()).hexdigest()
        manifest["initramfs_sha256"] = digest
        metadata.write_text(json.dumps(manifest))
        new = self.fixture.work / "new-early-userspace"
        subprocess.run([str(fixtures.KERNEL_TOOLS), "kernel-payload", str(self.fixture.install), str(self.fixture.output),
                        str(self.archive), str(new)], check=True)
        result = subprocess.run([str(self.binary), "publish", str(new), str(esp), fixtures.RELEASE], text=True, capture_output=True)
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        self.assertEqual(subprocess.check_output([str(self.binary), "select", str(esp)], text=True).strip(), "B 2 " + fixtures.RELEASE)
        self.assertEqual((esp / "reliefos/state/kernel-A.env").read_bytes(), old_slot)
        for path, contents in old.items():
            self.assertEqual((esp / path).read_bytes(), contents, path)
        version = esp / "reliefos/versions" / fixtures.RELEASE / digest
        (version / "boot.env").write_bytes(b"corrupt")
        self.assertEqual(subprocess.check_output([str(self.binary), "select", str(esp)], text=True).strip(), "A 1 " + fixtures.RELEASE)

    def test_interrupted_first_slot_allocation_and_store_can_be_retried(self):
        complete = self.fixture.work / "initial-reference"
        complete.mkdir()
        subprocess.run([str(self.binary), "publish", str(self.payload), str(complete), fixtures.RELEASE], check=True, capture_output=True)
        reference = complete / "reliefos/state"
        for name in ("kernel-A.env", "kernel-A.sha256", "kernel-B.env", "kernel-B.sha256"):
            expected = (reference / name).read_bytes()
            for size in (0, 1, len(expected) // 2, len(expected)):
                with self.subTest(file=name, size=size):
                    target = self.fixture.work / ("initial-" + name + str(size))
                    state = target / "reliefos/state"
                    state.mkdir(parents=True)
                    (state / name).write_bytes(bytes(size))
                    command = [str(self.binary), "publish", str(self.payload), str(target), fixtures.RELEASE]
                    result = subprocess.run(command, capture_output=True, text=True)
                    self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
                    self.assertEqual(subprocess.check_output([str(self.binary), "select", str(target)], text=True).strip(), "A 1 " + fixtures.RELEASE)
        target = self.fixture.work / "initial-partial-canonical"
        state = target / "reliefos/state"
        state.mkdir(parents=True)
        record = (reference / "kernel-A.env").read_bytes()
        (state / "kernel-A.env").write_bytes(record[:300] + bytes(724))
        subprocess.run([str(self.binary), "publish", str(self.payload), str(target), fixtures.RELEASE], check=True)
        # Unknown nonzero state is not evidence of an interrupted first install.
        target = self.fixture.work / "initial-foreign-state"
        state = target / "reliefos/state"
        state.mkdir(parents=True)
        (state / "kernel-A.env").write_bytes(b"unrelated state")
        result = subprocess.run([str(self.binary), "publish", str(self.payload), str(target), fixtures.RELEASE], capture_output=True)
        self.assertNotEqual(result.returncode, 0)
        self.assertEqual((state / "kernel-A.env").read_bytes(), b"unrelated state")

    def alternate_early_payload(self, name):
        """Build a new legitimate pair sharing the kernel release and ABI."""
        self.archive.write_bytes(self.archive.read_bytes() + bytes(512))
        metadata = self.archive.with_name(self.archive.name + ".json")
        manifest = json.loads(metadata.read_bytes())
        digest = hashlib.sha256(self.archive.read_bytes()).hexdigest()
        manifest["initramfs_sha256"] = digest
        metadata.write_text(json.dumps(manifest))
        payload = self.fixture.work / name
        subprocess.run([str(fixtures.KERNEL_TOOLS), "kernel-payload", str(self.fixture.install), str(self.fixture.output),
                        str(self.archive), str(payload)], check=True)
        return payload, digest

    def test_trial_confirmation_binds_pair_and_preserves_last_good_slot(self):
        esp = self.fixture.work / "health-esp"
        esp.mkdir()
        publish = lambda payload: subprocess.run([str(self.binary), "publish", str(payload), str(esp), fixtures.RELEASE],
                                                  text=True, capture_output=True)
        status = lambda: subprocess.check_output([str(self.binary), "boot-status", str(esp)], text=True).strip()
        self.assertEqual(publish(self.payload).returncode, 0)
        self.assertEqual(status(), "PROTOCOL=1 LATEST=A/1/1/0 CONFIRMED=A/1")
        new, digest = self.alternate_early_payload("health-new")
        self.assertEqual(publish(new).returncode, 0)
        self.assertEqual(status(), "PROTOCOL=1 LATEST=B/2/0/1 CONFIRMED=A/1")
        health = esp / "reliefos/state/kernel-B.health"
        pending = health.read_bytes()
        command = [str(self.binary), "confirm", str(new), str(esp), "B", "2", fixtures.RELEASE, digest]
        # Guessing uname is insufficient: the trial must have been consumed,
        # and the full installed pair must match that exact boot generation.
        self.assertNotEqual(subprocess.run(command, capture_output=True).returncode, 0)
        self.assertEqual(health.read_bytes(), pending)
        health.write_bytes(pending.replace(b"reliefos_boot_remaining=1", b"reliefos_boot_remaining=0"))
        for index, value in ((2, str(self.payload)), (5, "1"), (7, "0" * 64)):
            wrong = command.copy()
            wrong[index] = value
            self.assertNotEqual(subprocess.run(wrong, capture_output=True).returncode, 0)
            self.assertIn(b"reliefos_boot_confirmed=0", health.read_bytes())
        result = subprocess.run(command, text=True, capture_output=True)
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        self.assertEqual(status(), "PROTOCOL=1 LATEST=B/2/1/0 CONFIRMED=B/2")
        self.assertEqual(subprocess.run(command, capture_output=True).returncode, 0)
        good = {name: (esp / "reliefos/state" / name).read_bytes()
                for name in ("kernel-B.env", "kernel-B.sha256", "kernel-B.health")}
        third, _ = self.alternate_early_payload("health-third")
        self.assertEqual(publish(third).returncode, 0)
        self.assertEqual(status(), "PROTOCOL=1 LATEST=A/3/0/1 CONFIRMED=B/2")
        fourth, _ = self.alternate_early_payload("health-fourth")
        self.assertEqual(publish(fourth).returncode, 0)
        self.assertEqual(status(), "PROTOCOL=1 LATEST=A/4/0/1 CONFIRMED=B/2")
        for name, contents in good.items():
            self.assertEqual((esp / "reliefos/state" / name).read_bytes(), contents)

    def test_migrated_missing_corrupt_or_stale_health_cannot_be_confirmed(self):
        esp = self.fixture.work / "health-refusal-esp"
        esp.mkdir()
        subprocess.run([str(self.binary), "publish", str(self.payload), str(esp), fixtures.RELEASE], check=True, capture_output=True)
        new, _ = self.alternate_early_payload("health-refusal-new")
        subprocess.run([str(self.binary), "publish", str(new), str(esp), fixtures.RELEASE], check=True, capture_output=True)
        health = esp / "reliefos/state/kernel-B.health"
        record = health.read_bytes()
        for contents in (None, b"corrupt", record.replace(b"generation=2", b"generation=3")):
            if contents is None:
                health.unlink()
            else:
                health.write_bytes(contents)
            result = subprocess.run([str(self.binary), "boot-status", str(esp)], capture_output=True)
            self.assertNotEqual(result.returncode, 0)
            self.assertEqual(subprocess.check_output([str(self.binary), "confirmed", str(esp)], text=True).strip(),
                             "A 1 " + fixtures.RELEASE)
        health.write_bytes(record)

    def test_boot_confirmation_cli_rejects_partial_duplicate_and_stale_cmdline(self):
        esp = self.fixture.work / "confirm-cli-esp"
        esp.mkdir()
        subprocess.run([str(self.binary), "publish", str(self.payload), str(esp), fixtures.RELEASE], check=True, capture_output=True)
        new, digest = self.alternate_early_payload("confirm-cli-new")
        subprocess.run([str(self.binary), "publish", str(new), str(esp), fixtures.RELEASE], check=True, capture_output=True)
        health = esp / "reliefos/state/kernel-B.health"
        health.write_bytes(health.read_bytes().replace(b"reliefos_boot_remaining=1", b"reliefos_boot_remaining=0"))
        pending = health.read_bytes()
        proc = new / "proc"
        proc.mkdir()
        arguments = f"reliefos.boot_slot=B reliefos.boot_generation=2 reliefos.boot_initramfs={digest}"
        environment = {**os.environ, "RELIEFOS_TEST_UNAME_RELEASE": fixtures.RELEASE}
        command = [str(self.cli), "--confirm-running", str(new), str(esp)]
        for invalid in ("reliefos.boot_slot=B", arguments + " reliefos.boot_slot=B",
                        arguments.replace("generation=2", "generation=1"),
                        arguments.replace(digest, "a" * 63), arguments.replace("slot=B", "slot=A")):
            (proc / "cmdline").write_text("root=PARTUUID=fixture " + invalid + "\n")
            result = subprocess.run(command, text=True, capture_output=True, env=environment)
            self.assertNotEqual(result.returncode, 0, result.stdout + result.stderr)
            self.assertEqual(health.read_bytes(), pending)
        (proc / "cmdline").write_text("root=PARTUUID=fixture manual-recovery\n")
        self.assertEqual(subprocess.run(command, capture_output=True, env=environment).returncode, 0)
        self.assertEqual(health.read_bytes(), pending)
        (proc / "cmdline").write_text("root=PARTUUID=fixture " + arguments + "\n")
        stale = {**environment, "RELIEFOS_TEST_UNAME_RELEASE": "5.3.3-ko1-fedcba987654"}
        self.assertNotEqual(subprocess.run(command, capture_output=True, env=stale).returncode, 0)
        self.assertEqual(health.read_bytes(), pending)
        result = subprocess.run(command, text=True, capture_output=True, env=environment)
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        self.assertIn(b"reliefos_boot_confirmed=1\n", health.read_bytes())
        result = subprocess.run([str(self.cli), "--boot-status", str(new), str(esp)], text=True, capture_output=True)
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        self.assertIn("boot_protocol=1\n", result.stdout)
        self.assertIn("latest_confirmed=1\n", result.stdout)

    def test_boot_confirmation_uses_the_persistent_bundle_for_the_running_pair(self):
        esp = self.fixture.work / "persistent-confirm-esp"
        esp.mkdir()
        subprocess.run([str(self.binary), "publish", str(self.payload), str(esp), fixtures.RELEASE],
                       check=True, capture_output=True)
        candidate, digest = self.alternate_early_payload("persistent-confirm-candidate")
        subprocess.run([str(self.binary), "publish", str(candidate), str(esp), fixtures.RELEASE],
                       check=True, capture_output=True)
        health = esp / "reliefos/state/kernel-B.health"
        health.write_bytes(health.read_bytes().replace(b"reliefos_boot_remaining=1", b"reliefos_boot_remaining=0"))
        pending = health.read_bytes()

        root = self.fixture.work / "installed-root"
        bundle = root / ".reliefos/kernel-bundles" / fixtures.RELEASE / digest
        bundle.parent.mkdir(parents=True)
        shutil.move(candidate, bundle)
        (root / "proc").mkdir()
        (root / "proc/cmdline").write_text(
            f"reliefos.boot_slot=B reliefos.boot_generation=2 reliefos.boot_initramfs={digest}\n")
        environment = {**os.environ, "RELIEFOS_TEST_UNAME_RELEASE": fixtures.RELEASE}
        command = [str(self.cli), "--confirm-running", str(root), str(esp)]

        config = bundle / "lib/modules" / fixtures.RELEASE / "config"
        original = config.read_bytes()
        config.write_bytes(original + b"# changed\n")
        self.assertNotEqual(subprocess.run(command, capture_output=True, env=environment).returncode, 0)
        self.assertEqual(health.read_bytes(), pending)
        config.write_bytes(original)
        result = subprocess.run(command, text=True, capture_output=True, env=environment)
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        self.assertIn(b"reliefos_boot_confirmed=1\n", health.read_bytes())

    def test_legacy_confirmed_slot_migrates_before_pending_publication(self):
        esp = self.fixture.work / "legacy-health-esp"
        esp.mkdir()
        subprocess.run([str(self.binary), "publish", str(self.payload), str(esp), fixtures.RELEASE], check=True, capture_output=True)
        state = esp / "reliefos/state"
        (state / "boot-health-v1").unlink()
        health = state / "kernel-A.health"
        original = health.read_bytes()
        health.unlink()
        status = subprocess.check_output([str(self.binary), "boot-status", str(esp)], text=True).strip()
        self.assertEqual(status, "PROTOCOL=0 LATEST=A/1/1/0 CONFIRMED=A/1")
        # A cut during the legacy record's first store leaves compatible bytes;
        # the marker must remain absent until the complete record is synced.
        health.write_bytes(original[:70] + bytes(len(original) - 70))
        new, _ = self.alternate_early_payload("legacy-health-new")
        result = subprocess.run([str(self.binary), "publish", str(new), str(esp), fixtures.RELEASE],
                                text=True, capture_output=True)
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        self.assertEqual(health.read_bytes(), original)
        status = subprocess.check_output([str(self.binary), "boot-status", str(esp)], text=True).strip()
        self.assertEqual(status, "PROTOCOL=1 LATEST=B/2/0/1 CONFIRMED=A/1")

    def test_legacy_boot_confirmation_creates_lock_without_inventing_health(self):
        esp = self.fixture.work / "legacy-confirm-esp"
        esp.mkdir()
        subprocess.run([str(self.binary), "publish", str(self.payload), str(esp), fixtures.RELEASE],
                       check=True, capture_output=True)
        state = esp / "reliefos/state"
        (state / "boot-health-v1").unlink()
        (state / "kernel-A.health").unlink()
        (state / ".update.lock").unlink()
        slot = json.loads(subprocess.check_output([str(fixtures.KERNEL_TOOLS), "slot-select", str(esp)], text=True))
        command = [str(self.binary), "confirm", str(self.payload), str(esp), "A", "1",
                   fixtures.RELEASE, slot["initramfs_sha256"]]
        wrong = command.copy()
        wrong[5] = "2"
        self.assertNotEqual(subprocess.run(wrong, capture_output=True).returncode, 0)
        result = subprocess.run(command, text=True, capture_output=True)
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        self.assertTrue((state / ".update.lock").is_file())
        self.assertFalse((state / "boot-health-v1").exists())
        self.assertFalse((state / "kernel-A.health").exists())
        self.assertEqual(subprocess.check_output([str(self.binary), "boot-status", str(esp)], text=True).strip(),
                         "PROTOCOL=0 LATEST=A/1/1/0 CONFIRMED=A/1")

    def test_retained_root_package_restores_removed_apk_members_and_keeps_user_files(self):
        command = [str(self.binary), "retain", str(self.payload), fixtures.RELEASE]
        user_module = self.payload / f"lib/modules/{fixtures.RELEASE}/extra/local.ko"
        user_module.parent.mkdir()
        user_module.write_bytes(b"unowned external module")
        products = json.loads((self.payload / "kernel-payload.json").read_bytes())["files"]
        pointer_name = "usr/lib/reliefos/kernel/current-release"
        expected = {name: (self.payload / name).read_bytes() for name in products if name != pointer_name}
        subprocess.run(command, check=True)
        subprocess.run(command, check=True)
        (self.payload / pointer_name).write_text("next-package-release\n")
        for name in expected:
            (self.payload / name).unlink()
        # APK removes only package-owned members; recovery must not erase the
        # independently installed module or change unrelated user files.
        (self.payload / "user-data").write_text("keep user data\n")
        subprocess.run([str(self.binary), "restore", str(self.payload), fixtures.RELEASE], check=True)
        self.check()
        for name, contents in expected.items():
            self.assertEqual((self.payload / name).read_bytes(), contents, name)
        self.assertEqual(user_module.read_bytes(), b"unowned external module")
        self.assertEqual((self.payload / "user-data").read_text(), "keep user data\n")
        self.assertEqual((self.payload / pointer_name).read_text(), "next-package-release\n")
        subprocess.run([str(self.binary), "restore", str(self.payload), fixtures.RELEASE], check=True)

    def test_legacy_bundle_retention_restore_and_boot_publication(self):
        legacy = self.add_checksum_product("kerneldebug.sys", b"historical diagnostic payload\n")
        sums = self.payload / self.prefix / "SHA256SUMS"
        expected = {line[66:]: (self.payload / line[66:]).read_bytes()
                    for line in sums.read_text().splitlines()}
        expected[self.prefix + "SHA256SUMS"] = sums.read_bytes()
        pointer = self.payload / "usr/lib/reliefos/kernel/current-release"
        pointer_before = pointer.read_bytes()
        result = subprocess.run([fixtures.RECOVERY, "--retain-installed", self.payload],
                                text=True, capture_output=True, timeout=20)
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        self.check()
        cache = self.payload / "var/lib/reliefos/kernel-retained" / fixtures.RELEASE
        self.assertEqual(len(list(cache.glob("*/root/" + self.prefix + "kerneldebug.sys"))), 1)
        esp = self.fixture.work / "legacy-bundle-esp"
        esp.mkdir()
        result = subprocess.run([str(self.binary), "publish", self.payload, esp, fixtures.RELEASE],
                                text=True, capture_output=True, timeout=20)
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        self.assertFalse(list(esp.rglob(legacy.name)))
        for name in expected:
            (self.payload / name).unlink()
        result = subprocess.run([fixtures.RECOVERY, "--restore-all", self.payload],
                                text=True, capture_output=True, timeout=20)
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        self.check()
        for name, contents in expected.items():
            self.assertEqual((self.payload / name).read_bytes(), contents, name)
        self.assertEqual(pointer.read_bytes(), pointer_before)

    def test_legacy_product_corruption_links_and_unknown_members_are_refused(self):
        contents = b"historical diagnostic payload\n"
        legacy = self.add_checksum_product("kerneldebug.sys", contents)
        legacy.write_bytes(contents + b"corrupt")
        self.check(False)
        result = subprocess.run([fixtures.RECOVERY, "--retain-installed", self.payload],
                                text=True, capture_output=True, timeout=20)
        self.assertNotEqual(result.returncode, 0)
        self.assertFalse((self.payload / "var/lib/reliefos/kernel-retained").exists())
        outside = self.fixture.work / "outside-legacy-product"
        outside.write_bytes(contents)
        legacy.unlink()
        legacy.symlink_to(outside)
        self.check(False)
        legacy.unlink()
        legacy.write_bytes(contents)
        self.add_checksum_product("unknown.sys", b"unrecognized boot product\n")
        self.check(False)

    def test_partial_or_corrupt_retention_cannot_replace_root_products(self):
        command = [str(self.binary), "retain", str(self.payload), fixtures.RELEASE]
        result = subprocess.run(command, env={**os.environ, "RELIEFOS_TEST_FAIL": "1"}, capture_output=True)
        self.assertNotEqual(result.returncode, 0)
        self.check()
        subprocess.run(command, check=True)
        cache = self.payload / "var/lib/reliefos/kernel-retained" / fixtures.RELEASE
        copy = next(cache.glob("*/root/lib/modules/*/kernel/helper.ko"))
        copy.write_bytes(b"corrupt retained module")
        member = self.payload / f"lib/modules/{fixtures.RELEASE}/kernel/helper.ko"
        member.unlink()
        result = subprocess.run([str(self.binary), "restore", str(self.payload), fixtures.RELEASE], capture_output=True)
        self.assertNotEqual(result.returncode, 0)
        self.assertFalse(member.exists())

    def test_retention_failures_leave_installed_package_valid_and_can_retry(self):
        completed = self.fixture.work / "retention-reference"
        shutil.copytree(self.payload, completed)
        result = subprocess.run([str(self.binary), "retain", str(completed), fixtures.RELEASE],
                                text=True, capture_output=True, timeout=20)
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        count = int(re.search(r"OPERATIONS=(\d+)", result.stdout)[1])
        self.assertGreater(count, 10)
        products = json.loads((self.payload / "kernel-payload.json").read_bytes())["files"]
        expected = {name: (self.payload / name).read_bytes() for name in products}
        for mode in ("RELIEFOS_TEST_FAIL", "RELIEFOS_TEST_CUT"):
            for operation in range(1, count + 1):
                with self.subTest(mode=mode, operation=operation):
                    target = self.fixture.work / "retention-fault"
                    shutil.copytree(self.payload, target)
                    command = [str(self.binary), "retain", str(target), fixtures.RELEASE]
                    result = subprocess.run(command, text=True, capture_output=True,
                                            env={**os.environ, mode: str(operation)}, timeout=20)
                    self.assertNotEqual(result.returncode, 0, result.stdout)
                    for name, contents in expected.items():
                        self.assertEqual((target / name).read_bytes(), contents, name)
                    result = subprocess.run(command, text=True, capture_output=True, timeout=20)
                    self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
                    for name in expected:
                        if name != "usr/lib/reliefos/kernel/current-release":
                            (target / name).unlink()
                    result = subprocess.run([str(self.binary), "restore", str(target), fixtures.RELEASE],
                                            text=True, capture_output=True, timeout=20)
                    self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
                    for name, contents in expected.items():
                        self.assertEqual((target / name).read_bytes(), contents, name)
                    shutil.rmtree(target)
        print("PASS retention failure/cut/retry/recovery boundaries:", count, "each")

    def test_recovery_failures_can_retry_without_losing_retained_package(self):
        source = self.fixture.work / "recovery-reference"
        shutil.copytree(self.payload, source)
        subprocess.run([str(self.binary), "retain", str(source), fixtures.RELEASE], check=True, capture_output=True)
        products = json.loads((self.payload / "kernel-payload.json").read_bytes())["files"]
        expected = {name: (self.payload / name).read_bytes() for name in products}
        for name in expected:
            if name != "usr/lib/reliefos/kernel/current-release":
                (source / name).unlink()
        accepted = self.fixture.work / "recovery-accepted"
        shutil.copytree(source, accepted)
        result = subprocess.run([str(self.binary), "restore", str(accepted), fixtures.RELEASE],
                                text=True, capture_output=True, timeout=20)
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        count = int(re.search(r"OPERATIONS=(\d+)", result.stdout)[1])
        self.assertGreater(count, 10)
        for mode in ("RELIEFOS_TEST_FAIL", "RELIEFOS_TEST_CUT"):
            for operation in range(1, count + 1):
                with self.subTest(mode=mode, operation=operation):
                    target = self.fixture.work / "recovery-fault"
                    shutil.copytree(source, target)
                    (target / "unowned-user-file").write_bytes(b"preserve this user file")
                    command = [str(self.binary), "restore", str(target), fixtures.RELEASE]
                    result = subprocess.run(command, text=True, capture_output=True,
                                            env={**os.environ, mode: str(operation)}, timeout=20)
                    self.assertNotEqual(result.returncode, 0, result.stdout)
                    result = subprocess.run(command, text=True, capture_output=True, timeout=20)
                    self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
                    for name, contents in expected.items():
                        self.assertEqual((target / name).read_bytes(), contents, name)
                    self.assertEqual((target / "unowned-user-file").read_bytes(), b"preserve this user file")
                    shutil.rmtree(target)
        print("PASS recovery failure/cut/retry boundaries:", count, "each")

    def test_every_publication_write_sync_and_rename_boundary_preserves_old_slot(self):
        old = self.fixture.work / "baseline-esp"
        old.mkdir()
        subprocess.run([str(self.binary), "publish", str(self.payload), str(old), fixtures.RELEASE], check=True)
        old_files = {str(path.relative_to(old)): path.read_bytes() for path in old.rglob("*")
                     if path.is_file() and ("versions" in path.parts or path.name in ("kernel-A.env", "kernel-A.sha256"))}
        release = "5.1.2-ko1-fedcba987654"
        abi = "fedcba987654" + "0" * 52
        with mock.patch.object(fixtures, "RELEASE", release), mock.patch.object(fixtures, "ABI", abi):
            other = fixtures.ModulesStage("test_real_metadata_dependency_closure_and_stale_output")
            other.setUp()
            self.addCleanup(other.doCleanups)
            other.stage()
            archive = other.work / "early.cpio"
            subprocess.run([str(fixtures.KERNEL_TOOLS), "initramfs-stage", str(ROOT), str(other.output),
                            str(fixtures.BUSYBOX), str(fixtures.BUSYBOX.with_name("busybox.links")), str(archive), "0", str(fixtures.RECOVERY)], check=True)
            new = other.work / "payload"
            subprocess.run([str(fixtures.KERNEL_TOOLS), "kernel-payload", str(other.install), str(other.output), str(archive), str(new)], check=True)
        accepted = self.fixture.work / "accepted-update"
        shutil.copytree(old, accepted)
        command = [str(self.binary), "publish", str(new), str(accepted), release]
        result = subprocess.run(command, text=True, capture_output=True, timeout=20)
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        count = int(re.search(r"OPERATIONS=(\d+)", result.stdout)[1])
        self.assertGreater(count, 10)
        self.assertEqual(subprocess.check_output([str(self.binary), "select", str(accepted)], text=True).strip(), "B 2 " + release)
        for key in ("RELIEFOS_TEST_FAIL", "RELIEFOS_TEST_CUT", "RELIEFOS_TEST_DURABLE_CUT"):
            for operation in range(1, count + 1):
                with self.subTest(mode=key, operation=operation):
                    target = self.fixture.work / (key + str(operation))
                    shutil.copytree(old, target)
                    environment = {**os.environ, key: str(operation)}
                    durable = self.fixture.work / "durable"
                    if key == "RELIEFOS_TEST_DURABLE_CUT":
                        root_key = snapshot_initial_tree(target, durable)
                        environment.update({"RELIEFOS_TEST_CUT": str(operation), "RELIEFOS_TEST_DURABLE": str(durable)})
                    result = subprocess.run([str(self.binary), "publish", str(new), str(target), release],
                                            env=environment, text=True, capture_output=True, timeout=20)
                    self.assertNotEqual(result.returncode, 0, result.stdout)
                    selected = subprocess.check_output([str(self.binary), "select", str(target)], text=True).strip()
                    self.assertIn(selected, ("A 1 " + fixtures.RELEASE, "B 2 " + release))
                    for name, contents in old_files.items():
                        self.assertEqual((target / name).read_bytes(), contents, name)
                    if key == "RELIEFOS_TEST_DURABLE_CUT":
                        recovered = self.fixture.work / "recovered"
                        restore_durable_tree(durable, root_key, recovered)
                        selected = subprocess.check_output([str(self.binary), "select", str(recovered)], text=True).strip()
                        self.assertIn(selected, ("A 1 " + fixtures.RELEASE, "B 2 " + release))
                        for name, contents in old_files.items():
                            self.assertEqual((recovered / name).read_bytes(), contents, name)
                        shutil.rmtree(recovered)
                        shutil.rmtree(durable)
                    shutil.rmtree(target)
        short = self.fixture.work / "short-writes"
        shutil.copytree(old, short)
        result = subprocess.run([str(self.binary), "publish", str(new), str(short), release],
                                env={**os.environ, "RELIEFOS_TEST_SHORT": "1"}, text=True, capture_output=True, timeout=30)
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        self.assertEqual(subprocess.check_output([str(self.binary), "select", str(short)], text=True).strip(), "B 2 " + release)
        print("PASS runtime publication failure/cut/durable-write-loss boundaries:", count, "each; short writes preserved")


if __name__ == "__main__":
    unittest.main()
