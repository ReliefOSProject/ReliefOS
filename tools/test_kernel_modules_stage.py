#!/usr/bin/env python3
"""Check Arch kernel staging with native kmod and real ELF module fixtures."""
import hashlib
import json
import os
from pathlib import Path
import shutil
import subprocess
import struct
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]
RELEASE = "5.1.2-ko1-0123456789ab"
ABI = "0123456789ab" + "0" * 52
_tool_build = None
_bundle_cli = None


def build_kernel_tools(binary):
    """Compile the same host-tool sources selected by the production Kbuild."""
    modules = ROOT / "tools/host/modules"
    sources = [modules / name for name in (
        "main.c", "bundle.c", "stage_io.c", "stage_json.c", "stage_inventory.c",
        "modules_stage.c", "payload_stage.c", "stage_arch_kernel.c", "stage_check.c", "slots.c")]
    sources += [ROOT / "userland/runtime/shared/boot_slots.c",
                ROOT / "tools/host/manifest/json.c", ROOT / "tools/host/common/buffer.c"]
    subprocess.run(["cc", "-std=gnu11", "-O1", "-g", "-Wall", "-Wextra", "-Werror",
                    "-fsanitize=address,undefined", "-fno-sanitize-recover=all", "-I", str(ROOT),
                    "-I", str(ROOT / "userland/runtime/include"), *map(str, sources),
                    "-o", str(binary)], check=True)


def module_tools():
    """Provide the same tools to unittest and directly constructed fixtures."""
    global _tool_build
    modinfo, depmod = shutil.which("modinfo"), shutil.which("depmod")
    if not modinfo or not depmod:
        raise unittest.SkipTest("kmod modinfo and depmod are required")
    if _tool_build is None:
        _tool_build = tempfile.TemporaryDirectory(prefix="reliefos-module-tool-")
        build_kernel_tools(Path(_tool_build.name) / "reliefos-kernel-tools")
    return Path(_tool_build.name) / "reliefos-kernel-tools", modinfo, depmod


def bundle_cli():
    """Build the production bundle CLI with a controllable uname for fixtures."""
    global _bundle_cli
    if _bundle_cli is None:
        from runtime_test_dependencies import crypto_flags
        binary, _, _ = module_tools()
        _bundle_cli = binary.with_name("reliefos-kernel-bundle")
        names = ("kernel_bundle_io", "kernel_bundle_check", "kernel_bundle_slots",
                 "kernel_bundle_publish", "kernel_bundle_sync", "kernel_bundle_retain",
                 "bootloader_publish")
        sources = [ROOT / "userland/runtime/src" / (name + ".c") for name in names]
        sources.append(ROOT / "userland/runtime/shared/boot_slots.c")
        subprocess.run(["cc", "-std=gnu11", "-D_GNU_SOURCE", "-O1", "-g", "-Wall", "-Wextra", "-Werror",
                        "-fsanitize=address,undefined", "-fno-sanitize-recover=all", "-Wl,--wrap=uname",
                        "-I", str(ROOT / "userland/runtime/include"),
                        str(ROOT / "userland/apps/kernelbundle/main.c"),
                        str(ROOT / "tests/host/kernel_bundle_cli_environment.c"), *map(str, sources),
                        *crypto_flags(), "-o", str(_bundle_cli)], check=True)
    return _bundle_cli


def make_initramfs(path):
    """Create a small valid newc archive for the production dracut entry point."""
    with tempfile.TemporaryDirectory(prefix="reliefos-initramfs-fixture-") as directory:
        init = Path(directory) / "init"
        init.write_text("#!/bin/sh\nexit 0\n")
        init.chmod(0o755)
        with path.open("wb") as output:
            subprocess.run(["cpio", "--quiet", "-o", "-H", "newc"], input=b"init\n",
                           cwd=directory, stdout=output, check=True)


def add_package_queries(commands):
    """Install the package query doubles used by the boot bundle fixtures."""
    config = commands / "pacman-conf"
    config.write_text("""#!/usr/bin/env python3
import sys
print({"RootDir": "/", "DBPath": "/var/lib/pacman/"}[sys.argv[1]])
""")
    config.chmod(0o755)
    pacman = commands / "pacman"
    pacman.write_text('''#!/usr/bin/env python3
import json, os, sys
if sys.argv[1:7] != ["--config", "/dev/null", "--root", "/", "--dbpath", "/var/lib/pacman/"]:
    sys.exit(2)
owned = json.load(open(os.environ["TEST_OWNED"]))
if "-Qlq" in sys.argv:
    print("\\n".join(owned))
elif "-Qoq" in sys.argv:
    files = sys.argv[sys.argv.index("--") + 1:]
    if any(path not in owned for path in files):
        sys.exit(1)
    print("\\n".join([os.environ["TEST_PACKAGE"]] * len(files)))
elif "-Qkk" in sys.argv:
    report = os.environ.get("TEST_PACMAN_REPORT")
    if report:
        print(report)
        sys.exit(1)
    sys.exit(int(os.environ.get("TEST_PACMAN_FAILURE", "0")))
else:
    sys.exit(2)
''')
    pacman.chmod(0o755)


def make_bundle(fixture, output, archive, cli=None):
    """Assemble a production bundle from a staged, package-owned kernel tree."""
    work = Path(tempfile.mkdtemp(prefix="bundle-input-", dir=fixture.work))
    modules = work / "usr/lib/modules" / RELEASE
    shutil.copytree(fixture.output / "usr/lib/modules" / RELEASE, modules)
    shutil.copyfile(fixture.install / "kernel.sys", modules / "kernel.sys")
    owned = sorted(str(path) for path in modules.rglob("*") if path.is_file())
    manifest = work / "owned.json"
    manifest.write_text(json.dumps(owned))
    commands = work / "bin"
    commands.mkdir()
    (commands / "reliefos-kernel-bundle").symlink_to(cli or bundle_cli())
    initramfs = commands / "reliefos-mkinitramfs"
    shutil.copyfile(ROOT / "packages/arch/reliefos-boot/reliefos-mkinitramfs", initramfs)
    initramfs.chmod(0o755)
    add_package_queries(commands)
    environment = {**os.environ, "PATH": f"{commands}:{os.environ['PATH']}",
                   "TEST_OWNED": str(manifest), "TEST_PACKAGE": f"reliefos-kernel-{RELEASE.lower()}-{ABI}"}
    subprocess.run(["bash", str(ROOT / "packages/arch/reliefos-boot/reliefos-mkbundle"),
                    "--from-archive", str(archive), str(modules), str(output)],
                   env=environment, check=True)


def installed_fixture(fixture, payload, archive, cli):
    """Use the real validator and initramfs entry with a disposable package."""
    work = fixture.work
    prefix = "usr/lib/reliefos/kernel/" + RELEASE + "/"
    modules = work / "installed/usr/lib/modules" / RELEASE
    shutil.copytree(payload / "usr/lib/modules" / RELEASE, modules)
    shutil.copyfile(payload / prefix / "kernel.sys", modules / "kernel.sys")
    owned = sorted(str(path) for path in modules.rglob("*") if path.is_file())
    manifest = work / "owned.json"
    manifest.write_text(json.dumps(owned))
    (modules / "unowned.ko").write_text("user module")
    commands = work / "installed-commands"
    commands.mkdir()
    (commands / "reliefos-kernel-bundle").symlink_to(cli)
    initramfs = commands / "reliefos-mkinitramfs"
    shutil.copyfile(ROOT / "packages/arch/reliefos-boot/reliefos-mkinitramfs", initramfs)
    initramfs.chmod(0o755)
    add_package_queries(commands)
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
    dracut.chmod(0o755)
    environment = {**os.environ, "PATH": f"{commands}:{os.environ['PATH']}",
                   "TEST_OWNED": str(manifest), "TEST_ARCHIVE": str(archive),
                   "TEST_PACKAGE": f"reliefos-kernel-{RELEASE.lower()}-{ABI}"}
    return modules, environment

class ModulesStage(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.binary, cls.modinfo, cls.depmod = module_tools()

    def setUp(self):
        self.binary, self.modinfo, self.depmod = module_tools()
        self.temporary = tempfile.TemporaryDirectory(prefix="reliefos-module-stage-")
        self.addCleanup(self.temporary.cleanup)
        self.work = Path(self.temporary.name)
        self.install = self.work / "install"
        self.module_dir = self.install / "lib/modules" / RELEASE
        (self.module_dir / "kernel").mkdir(parents=True)
        self.output = self.work / "stage"
        for name, data in {"kernel.sys": b"kernel fixture", "kernel.debug": b"kernel symbols"}.items():
            (self.install / name).write_bytes(data)
        for name, data in {"config": b"CONFIG_MODULES=y\nCONFIG_EXT4_FS=m\nCONFIG_FAT_FS=y\n",
                           "module.abi": (ABI + "\n").encode(), "modules.order": b"",
                           "Module.symvers": b"", "System.map": b"",
                           "modules.builtin": b"kernel/builtin.ko\n",
                           "modules.builtin.modinfo": b"builtin.name=builtin\0"}.items():
            (self.module_dir / name).write_bytes(data)
        self.make_module("helper", "", "")
        self.make_module("rootfs", "helper", "filesystem")
        self.make_module("optional", "", "")
        self.update_manifest()

    def make_module(self, name, dependencies, phase, magic=None, autoload=None, alias=None, extra_source=""):
        source = self.work / (name + ".c")
        records = {"reliefnt_phase": phase} if phase else {}
        if autoload:
            records["reliefnt_autoload"] = autoload
        if alias:
            records["alias"] = alias
        records.update({"name": name, "depends": dependencies, "vermagic": magic or f"{RELEASE} ReliefNT-1 {ABI}"})
        source.write_text("int stub(void) { return 55; }\n" + extra_source + "\n" + "\n".join('static const char v%d[] __attribute__((used,section(".modinfo")))=%s;'
                                    % (i, json.dumps(key + "=" + value))
                                    for i, (key, value) in enumerate(records.items())) + "\n")
        subprocess.run(["cc", "-I", str(ROOT / "kernel/reliefnt/scripts/module-include"),
                        "-c", str(source), "-o", str(self.module_dir / "kernel" / (name + ".ko"))], check=True)
        # A section's first record has no preceding NUL requirement. Keep a
        # nonzero padding byte immediately before its first metadata record.
        path = self.module_dir / "kernel" / (name + ".ko")
        data = bytearray(path.read_bytes())
        table = struct.unpack_from("<Q", data, 40)[0]
        size, count, names = struct.unpack_from("<HHH", data, 58)
        strings = struct.unpack_from("<Q", data, table + names * size + 24)[0]
        for index in range(count):
            header = table + index * size
            field = strings + struct.unpack_from("<I", data, header)[0]
            if data[field:field + 9] == b".modinfo\0":
                offset = struct.unpack_from("<Q", data, header + 24)[0]
                self.assertGreater(offset, 64)
                data[offset - 1] = 0x55
                path.write_bytes(data)
                break

    def update_manifest(self, modules=True):
        ko = sorted(self.module_dir.glob("kernel/*.ko")) if modules else []
        (self.module_dir / "modules.order").write_text("".join("kernel/" + p.name + "\n" for p in ko))
        config = {"MODULES": "y", "BLK_DEV_INITRD": "y", "EXT4_FS": "m" if modules else "y", "FAT_FS": "y"}
        (self.module_dir / "config").write_text("".join("CONFIG_%s=%s\n" % item for item in config.items()))
        files = {}
        for file in self.install.rglob("*"):
            if file.is_file() and file.name != "install.bundle.json":
                files[str(file.relative_to(self.install))] = {"sha256": hashlib.sha256(file.read_bytes()).hexdigest(),
                                                             "size": file.stat().st_size}
        data = {"schema": 1, "arch": "x86_64", "profile": "debug", "release": RELEASE, "module_abi": ABI,
                "module_directory": "lib/modules/" + RELEASE, "configuration": config,
                "files": files, "modules": [str(p.relative_to(self.install)) for p in ko]}
        (self.install / "install.bundle.json").write_text(json.dumps(data))

    def stage(self, success=True, *requirements):
        if requirements:
            result = subprocess.run([str(self.binary), "check-install", str(self.install), *requirements],
                                    capture_output=True, text=True)
            if result.returncode:
                self.assertFalse(success, result.stdout + result.stderr)
                return result
        result = subprocess.run([str(self.binary), "arch-kernel-stage", str(self.install), str(self.output),
                                 self.modinfo, self.depmod], capture_output=True, text=True)
        self.assertEqual(result.returncode == 0, success, result.stdout + result.stderr)
        return result

    def test_real_metadata_dependency_closure_and_stale_output(self):
        self.stage(True, "EXT4_FS", "FAT_FS")
        data = json.loads((self.output / "arch-kernel-stage.json").read_text())
        self.assertEqual(data["release"], RELEASE)
        self.assertEqual(data["module_abi"], ABI)
        self.assertTrue((self.output / "usr/lib/modules" / RELEASE / "modules.dep").is_file())
        for file in self.module_dir.glob("kernel/*.ko"):
            file.unlink()
        self.update_manifest(False)
        self.stage(True, "EXT4_FS")
        self.assertEqual(list(self.output.rglob("*.ko")), [])
        self.assertEqual((self.output / "usr/lib/modules" / RELEASE / "modules.dep").read_text(), "")

    def test_wrong_abi_missing_dependency_and_required_feature(self):
        self.stage()
        before = (self.output / "arch-kernel-stage.json").read_bytes()
        self.make_module("rootfs", "helper", "filesystem", "wrong ReliefNT-1 " + ABI)
        self.update_manifest()
        self.stage(False)
        self.assertEqual((self.output / "arch-kernel-stage.json").read_bytes(), before)
        self.make_module("rootfs", "missing", "filesystem")
        self.update_manifest()
        self.stage(False)
        self.make_module("rootfs", "helper", "filesystem")
        self.update_manifest()
        self.stage(False, "SATA_AHCI")

    def test_corrupt_bytes_and_symlink_escape(self):
        (self.module_dir / "kernel/rootfs.ko").write_bytes(b"changed after install")
        self.stage(False)
        (self.module_dir / "kernel/rootfs.ko").unlink()
        (self.module_dir / "kernel/rootfs.ko").symlink_to(self.install / "kernel.sys")
        self.stage(False)


if __name__ == "__main__":
    unittest.main()
