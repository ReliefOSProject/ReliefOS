#!/usr/bin/env python3
"""Validate installed kernel bundles through the native production host tool."""
import hashlib
import json
import os
from pathlib import Path
import shutil
import subprocess
import tempfile
import unittest
import test_kernel_modules_stage as module_fixtures
import sys
sys.path.insert(0, str(Path(__file__).resolve().parent / "tests"))
import kernel_slot_oracle as slot_oracle

ROOT = Path(__file__).resolve().parents[1]
RELEASE = "5.1.2-ko1-0123456789ab"
ABI = "0123456789ab" + "0" * 52


class NativeBundle(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.build = tempfile.TemporaryDirectory(prefix="reliefos-native-module-tools-")
        cls.addClassCleanup(cls.build.cleanup)
        cls.binary = Path(cls.build.name) / "reliefos-kernel-tools"
        module_fixtures.build_kernel_tools(cls.binary)

    def setUp(self):
        self.temporary = tempfile.TemporaryDirectory(prefix="reliefos-native-bundle-")
        self.addCleanup(self.temporary.cleanup)
        self.work = Path(self.temporary.name)
        self.install = self.work / "install with spaces"
        self.prefix = "lib/modules/" + RELEASE + "/"
        self.modules = self.install / self.prefix
        (self.modules / "kernel").mkdir(parents=True)
        for name, value in {"kernel.sys": b"native kernel", "kernel.debug": b"symbols"}.items():
            (self.install / name).write_bytes(value)
        self.configuration = {"MODULES": "y", "EXT4_FS": "m", "FAT_FS": "y"}
        self.products = {"config": "".join("CONFIG_%s=%s\n" % item for item in self.configuration.items()),
                         "module.abi": ABI + "\n", "Module.symvers": "", "System.map": "",
                         "modules.order": "kernel/ext4.ko\n", "modules.builtin": "kernel/vfat.ko\n",
                         "modules.builtin.modinfo": "vfat.name=vfat\0", "kernel/ext4.ko": "module bytes"}
        for name, value in self.products.items():
            (self.modules / name).write_bytes(value.encode())
        self.publish()

    def publish(self):
        self.manifest = {"schema": 1, "arch": "x86_64", "profile": "debug", "release": RELEASE,
                         "module_abi": ABI, "module_directory": self.prefix[:-1],
                         "configuration": self.configuration.copy(), "modules": [self.prefix + "kernel/ext4.ko"],
                         "files": {str(p.relative_to(self.install)): {"sha256": hashlib.sha256(p.read_bytes()).hexdigest(),
                                                                     "size": p.stat().st_size}
                                   for p in self.install.rglob("*") if p.is_file() and p.name != "install.bundle.json"}}
        self.save()

    def save(self):
        (self.install / "install.bundle.json").write_text(json.dumps(self.manifest))

    def check(self, success=True, *requirements):
        result = subprocess.run([str(self.binary), "check-install", str(self.install), *requirements],
                                capture_output=True, text=True, timeout=10)
        self.assertEqual(result.returncode == 0, success, result.stdout + result.stderr)
        return result

    def test_real_files_and_configuration(self):
        self.assertIn(RELEASE, self.check(True, "EXT4_FS", "FAT_FS").stdout)
        before = (self.install / "install.bundle.json").read_bytes()
        self.check(True, "EXT4_FS")
        self.assertEqual(before, (self.install / "install.bundle.json").read_bytes())
        self.check(False, "NVME")
        self.check(False, "../EXT4_FS")

    def test_kernel_module_and_metadata_corruption(self):
        for name in ("kernel.sys", self.prefix + "kernel/ext4.ko", self.prefix + "config"):
            with self.subTest(member=name):
                path = self.install / name
                before = path.read_bytes()
                path.write_bytes(before + b"corrupt")
                self.check(False)
                path.write_bytes(before)
        self.manifest["configuration"]["EXT4_FS"] = "y"
        self.save()
        self.check(False)

    def test_symlinks_never_escape_the_bundle(self):
        outside = self.work / "outside"
        outside.write_bytes((self.install / "kernel.sys").read_bytes())
        (self.install / "kernel.sys").unlink()
        (self.install / "kernel.sys").symlink_to(outside)
        self.check(False)
        (self.install / "kernel.sys").unlink()
        shutil.copyfile(outside, self.install / "kernel.sys")
        (self.modules / "kernel").rename(self.work / "outside-modules")
        (self.modules / "kernel").symlink_to(self.work / "outside-modules", target_is_directory=True)
        self.check(False)

    def test_exact_module_order_and_disabled_loader(self):
        (self.modules / "modules.order").write_text("kernel/ext4.ko\nkernel/ext4.ko\n")
        self.publish()
        self.check(False)
        (self.modules / "modules.order").write_text("kernel/ext4.ko\n")
        self.configuration["MODULES"] = "n"
        (self.modules / "config").write_text("".join("CONFIG_%s=%s\n" % item for item in self.configuration.items()))
        self.publish()
        self.check(False)

    def test_identity_required_members_and_path_containment(self):
        original = json.loads(json.dumps(self.manifest))
        for mutate in (lambda: self.manifest.update(module_abi="f" * 64),
                       lambda: self.manifest.update(module_directory="lib/modules/other"),
                       lambda: self.manifest["files"].pop("kernel.debug"),
                       lambda: self.manifest["files"].update({"../escape": {"sha256": "0" * 64, "size": 0}}),
                       lambda: self.manifest["files"].update({self.prefix + "kernel/../escape": {"sha256": "0" * 64, "size": 0}})):
            self.manifest = json.loads(json.dumps(original))
            mutate()
            self.save()
            self.check(False)

    def test_empty_module_set_is_valid(self):
        (self.modules / "kernel/ext4.ko").unlink()
        (self.modules / "modules.order").write_text("")
        self.configuration["MODULES"] = "n"
        self.configuration["EXT4_FS"] = "y"
        (self.modules / "config").write_text("".join("CONFIG_%s=%s\n" % item for item in self.configuration.items()))
        self.publish()
        self.manifest["modules"] = []
        self.save()
        self.check(True, "EXT4_FS")

    def test_embedded_nul_cannot_truncate_manifest_or_text_products(self):
        original = json.loads(json.dumps(self.manifest))
        for field in ("release", "module_abi", "module_directory"):
            self.manifest = json.loads(json.dumps(original))
            self.manifest[field] += "\0ignored"
            self.save()
            self.check(False)
        self.manifest = original
        self.save()
        for name in ("config", "module.abi", "modules.order"):
            path = self.modules / name
            before = path.read_bytes()
            path.write_bytes(before + b"\0ignored")
            self.publish()
            self.check(False)
            path.write_bytes(before)
            self.publish()

    def test_nonregular_product_is_rejected_without_blocking(self):
        (self.install / "kernel.sys").unlink()
        os.mkfifo(self.install / "kernel.sys")
        self.check(False)

    def test_literal_backslash_unicode_text_is_preserved(self):
        self.configuration["PATTERN"] = r'"\u0000"'
        (self.modules / "config").write_text("".join("CONFIG_%s=%s\n" % item for item in self.configuration.items()))
        self.publish()
        self.check()

    def test_arch_kernel_stage_selects_manifest_and_preserves_previous_on_failure(self):
        # A prior release and stale generated indexes must never enter the package.
        stale = self.modules / "modules.dep"
        stale.write_text("stale index\n")
        old = self.install / "lib/modules/old-release/kernel/old.ko"
        old.parent.mkdir(parents=True)
        old.write_text("old module")
        output = self.work / "arch kernel stage"
        command = [str(self.binary), "arch-kernel-stage", str(self.install), str(output)]
        result = subprocess.run(command, text=True, capture_output=True, timeout=20)
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)

        root = output / "usr/lib/modules" / RELEASE
        self.assertEqual((root / "kernel.sys").read_bytes(), b"native kernel")
        self.assertEqual((root / "kernel.debug").read_bytes(), b"symbols")
        self.assertEqual((root / "kernel/ext4.ko").read_bytes(), b"module bytes")
        self.assertFalse((root / "modules.dep").exists())
        self.assertFalse((output / "usr/lib/modules/old-release").exists())
        self.assertFalse((output / "lib").exists())
        manifest = json.loads((output / "arch-kernel-stage.json").read_text())
        self.assertEqual(manifest["release"], RELEASE)
        self.assertEqual(manifest["module_abi"], ABI)
        self.assertEqual(manifest["kernel_sha256"], hashlib.sha256(b"native kernel").hexdigest())

        previous = (output / "arch-kernel-stage.json").read_bytes()
        (self.modules / "kernel/ext4.ko").write_bytes(b"corrupted")
        result = subprocess.run(command, text=True, capture_output=True, timeout=20)
        self.assertNotEqual(result.returncode, 0)
        self.assertEqual((output / "arch-kernel-stage.json").read_bytes(), previous)
        self.assertEqual((root / "kernel/ext4.ko").read_bytes(), b"module bytes")


    def test_arch_stage_generates_kmod_indexes_and_rejects_invalid_modules(self):
        modinfo = shutil.which("modinfo")
        depmod = shutil.which("depmod")
        if not modinfo or not depmod:
            self.skipTest("kmod modinfo and depmod are required")
        fixture = module_fixtures.ModulesStage("test_real_metadata_dependency_closure_and_stale_output")
        fixture.setUp()
        self.addCleanup(fixture.doCleanups)
        fixture.make_module("helper", "", "", extra_source=
                            '#include "linux/export-internal.h"\n'
                            'int helper_value(void) { return 7; }\n'
                            '__RN_KSYMTAB(helper_value, "", "");')
        fixture.make_module("rootfs", "helper", "filesystem", autoload="platform", alias="reliefnt:test",
                            extra_source='extern int helper_value(void);\n'
                            'int rootfs_probe(void) { return helper_value(); }')
        fixture.update_manifest()
        output = fixture.work / "Arch stage with spaces"
        command = [str(self.binary), "arch-kernel-stage", str(fixture.install), str(output), modinfo, depmod]
        result = subprocess.run(command, text=True, capture_output=True, timeout=20)
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        modules = output / "usr/lib/modules" / RELEASE
        self.assertIn("kernel/rootfs.ko: kernel/helper.ko", (modules / "modules.dep").read_text())
        self.assertIn("alias reliefnt:test rootfs", (modules / "modules.alias").read_text())
        for name in ("modules.dep.bin", "modules.alias.bin", "modules.symbols", "modules.symbols.bin"):
            self.assertTrue((modules / name).is_file(), name)
        self.assertEqual((modules / "modules-load.d/reliefnt-platform.conf").read_text(), "rootfs\n")
        manifest = json.loads((output / "arch-kernel-stage.json").read_text())
        for path in (modules / "modules.dep", modules / "modules.alias.bin",
                     modules / "modules-load.d/reliefnt-platform.conf"):
            member = str(path.relative_to(output))
            self.assertEqual(manifest["files"][member]["sha256"], hashlib.sha256(path.read_bytes()).hexdigest())

        previous = (output / "arch-kernel-stage.json").read_bytes()
        result = subprocess.run(command, text=True, capture_output=True, timeout=20)
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        self.assertEqual((output / "arch-kernel-stage.json").read_bytes(), previous)
        failing_command = command[:-1] + ["/bin/false"]
        result = subprocess.run(failing_command, text=True, capture_output=True, timeout=20)
        self.assertNotEqual(result.returncode, 0)
        self.assertEqual((output / "arch-kernel-stage.json").read_bytes(), previous)

        fixture.make_module("rootfs", "helper", "filesystem", magic="wrong ABI")
        fixture.update_manifest()
        result = subprocess.run(command, text=True, capture_output=True, timeout=20)
        self.assertNotEqual(result.returncode, 0)
        self.assertEqual((output / "arch-kernel-stage.json").read_bytes(), previous)
        self.assertIn("kernel/rootfs.ko: kernel/helper.ko", (modules / "modules.dep").read_text())

        for path in fixture.module_dir.glob("kernel/*.ko"):
            path.unlink()
        fixture.update_manifest(False)
        result = subprocess.run(command, text=True, capture_output=True, timeout=20)
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        self.assertEqual((modules / "modules.dep").read_text(), "")
        self.assertEqual((modules / "modules-load.d/reliefnt-platform.conf").read_text(), "")
        self.assertTrue((modules / "modules.dep.bin").is_file())




    def test_native_boot_pair_accepts_checked_dracut_environment(self):
        kernel = self.install / "kernel.sys"
        archive = self.work / "dracut.cpio"
        archive.write_bytes(b"070701uncompressed dracut fixture\n")
        environment = self.work / "boot.env"
        fields = dict(generation=1, release=RELEASE, module_abi=ABI,
                      kernel_sha256=hashlib.sha256(kernel.read_bytes()).hexdigest(),
                      initramfs_sha256=hashlib.sha256(archive.read_bytes()).hexdigest())
        record = slot_oracle.encode(fields)
        environment.write_bytes(record)
        esp = self.work / "dracut-esp"
        esp.mkdir()
        command = [str(self.binary), "boot-payload", str(environment),
                   str(kernel), str(archive), str(esp)]
        result = subprocess.run(command, capture_output=True, text=True)
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        selected = json.loads(subprocess.check_output([str(self.binary), "slot-select", str(esp)]))
        self.assertEqual(selected["release"], RELEASE)
        self.assertEqual(selected["initramfs_sha256"], fields["initramfs_sha256"])
        version = esp / "reliefos/versions" / RELEASE / fields["initramfs_sha256"]
        self.assertEqual((version / "initramfs.cpio").read_bytes(), archive.read_bytes())
        self.assertEqual((version / "boot.env").read_bytes(), record)
        metadata = json.loads((version / "boot.json").read_bytes())
        self.assertEqual(metadata["module_abi"], ABI)
        # Exercise the shared BIOS/UEFI assembly entry with the same dracut pair.
        bios = self.work / "bios"
        bios.mkdir()
        for name in (ROOT / "boot/grub/bios-modules.list").read_text().split():
            (bios / (name + ".mod")).write_bytes(b"upstream GRUB module fixture")
        for name in ("boot.img", "diskboot.img", "cdboot.img", "kernel.img", "moddep.lst"):
            (bios / name).write_bytes(b"upstream GRUB input fixture")
        standalone = self.work / "grub-mkstandalone"
        standalone.write_text("#!/bin/sh\nwhile [ \"$1\" != -o ]; do shift; done\nprintf 'EFI fixture' > \"$2\"\n")
        standalone.chmod(0o755)
        display = self.work / "display.conf"
        display.write_text("width=800\nheight=600\n")
        boot_stage = self.work / "boot-stage"
        assembled = subprocess.run(["sh", str(ROOT / "tools/build/boot-stage.sh"), str(ROOT),
                                    str(bios), str(bios), str(kernel), str(archive), str(kernel),
                                    str(display), str(boot_stage), "0"], capture_output=True, text=True,
                                   env={**os.environ, "RELIEFOS_KERNEL_TOOLS": str(self.binary),
                                        "RELIEFOS_BOOT_ENV": str(environment), "GRUB_MKSTANDALONE": str(standalone)})
        self.assertEqual(assembled.returncode, 0, assembled.stdout + assembled.stderr)
        staged = json.loads(subprocess.check_output([str(self.binary), "slot-select", str(boot_stage)]))
        self.assertEqual(staged["initramfs_sha256"], fields["initramfs_sha256"])
        self.assertTrue((boot_stage / "EFI/BOOT/BOOTX64.EFI").is_file())
        self.assertTrue((boot_stage / "grub/i386-pc/multiboot2.mod").is_file())
        untouched = (version / "kernel.sys").read_bytes()
        invalid_esp = self.work / "invalid-esp"
        invalid_esp.mkdir()
        invalid_command = command[:-1] + [str(invalid_esp)]
        for damaged in (record[:-1], slot_oracle.encode(fields | {"generation": 2}),
                        slot_oracle.encode(fields | {"kernel_sha256": "f" * 64}),
                        slot_oracle.encode(fields | {"initramfs_sha256": "e" * 64})):
            with self.subTest(record=damaged[:80]):
                environment.write_bytes(damaged)
                result = subprocess.run(invalid_command, capture_output=True)
                self.assertNotEqual(result.returncode, 0)
                self.assertEqual(list(invalid_esp.iterdir()), [])
                self.assertEqual((version / "kernel.sys").read_bytes(), untouched)
        real_environment = self.work / "real-boot.env"
        real_environment.write_bytes(record)
        environment.unlink()
        environment.symlink_to(real_environment)
        self.assertNotEqual(subprocess.run(invalid_command, capture_output=True).returncode, 0)
        environment.unlink()
        environment.write_bytes(record)
        archive.write_bytes(archive.read_bytes() + b"corrupt")
        self.assertNotEqual(subprocess.run(invalid_command, capture_output=True).returncode, 0)
        self.assertEqual(list(invalid_esp.iterdir()), [])
        self.assertEqual((version / "kernel.sys").read_bytes(), untouched)

    def test_native_slot_codec_matches_standard_grub_oracle(self):
        fields = dict(generation=2, release=RELEASE, module_abi=ABI,
                      kernel_sha256="a" * 64, initramfs_sha256="b" * 64)
        command = [str(self.binary), "slot-encode", *map(str, fields.values())]
        result = subprocess.run(command, capture_output=True)
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertEqual(result.stdout, slot_oracle.encode(fields))
        for index, invalid in ((2, "00"), (2, "2147483648"), (3, "../../escape"), (4, "f" * 64)):
            arguments = command.copy()
            arguments[index] = invalid
            self.assertNotEqual(subprocess.run(arguments, capture_output=True).returncode, 0)


    def test_native_slot_selector_falls_back_from_torn_records_and_payloads(self):
        esp = self.work / "slot-esp"
        state = esp / "reliefos/state"
        state.mkdir(parents=True)
        fields_by_slot = {}
        for slot, generation in (("A", 1), ("B", 2)):
            release = "5.1.2-ko1-" + ("%012x" % generation)
            kernel, archive = b"kernel" + bytes([generation]), b"newc" + bytes([generation])
            fields = dict(generation=generation, release=release, module_abi=("%012x" % generation) + "0" * 52,
                          kernel_sha256=hashlib.sha256(kernel).hexdigest(), initramfs_sha256=hashlib.sha256(archive).hexdigest())
            slot_oracle.write_version(esp, fields, kernel, archive)
            record = slot_oracle.encode(fields)
            (state / f"kernel-{slot}.env").write_bytes(record)
            (state / f"kernel-{slot}.sha256").write_bytes(slot_oracle.checksum(slot, record))
            fields_by_slot[slot] = fields
        command = [str(self.binary), "slot-select", str(esp)]
        result = subprocess.run(command, text=True, capture_output=True)
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        self.assertEqual(json.loads(result.stdout)["slot"], "B")
        original = (state / "kernel-B.env").read_bytes()
        for offset in (0, 24, 64, 128, 511, 1023):
            torn = bytearray(original)
            torn[offset] ^= 1
            (state / "kernel-B.env").write_bytes(torn)
            self.assertEqual(json.loads(subprocess.check_output(command))["slot"], "A")
        (state / "kernel-B.env").write_bytes(original)
        (esp / "reliefos/versions" / fields_by_slot["B"]["release"] /
         fields_by_slot["B"]["initramfs_sha256"] / "initramfs.cpio").write_bytes(b"corrupt")
        self.assertEqual(json.loads(subprocess.check_output(command))["slot"], "A")
        (state / "kernel-A.sha256").write_bytes(b"")
        self.assertNotEqual(subprocess.run(command, capture_output=True).returncode, 0)


if __name__ == "__main__":
    unittest.main()
