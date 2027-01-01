#!/usr/bin/env python3
"""Check firmware admission for the dracut live archive."""

from pathlib import Path
import shutil
import subprocess
import tempfile
import unittest


ROOT = Path(__file__).resolve().parents[2]
SCRIPT = ROOT / "tools/build/arch-live-initramfs.sh"
CONFIG = ROOT / "packages/arch/reliefos-boot/40-reliefos-early-firmware.conf"
FIRMWARE = "iwlwifi-9000-pu-b0-jf-b0-46.ucode"


class LiveInitramfsFirmwareTests(unittest.TestCase):
    def stage(self, directory, *, form, builtin=True):
        root = Path(directory) / "root"
        modules = root / "usr/lib/modules/test-release"
        modules.mkdir(parents=True)
        (modules / "config").write_text("CONFIG_IWLWIFI=y\n" if builtin else "CONFIG_IWLWIFI=m\n")
        release = root / "usr/lib/reliefos/kernel/current-release"
        release.parent.mkdir(parents=True)
        release.write_text("test-release\n")
        config = root / "usr/lib/dracut/dracut.conf.d" / CONFIG.name
        config.parent.mkdir(parents=True)
        shutil.copyfile(CONFIG, config)
        firmware = root / "usr/lib/firmware" / FIRMWARE
        firmware.parent.mkdir(parents=True)
        if form == "raw":
            firmware.write_bytes(b"firmware fixture")
        elif form == "zstd-symlink":
            target = firmware.parent / "intel/iwlwifi" / (FIRMWARE + ".zst")
            target.parent.mkdir(parents=True)
            target.write_bytes(b"compressed firmware fixture")
            firmware.with_name(FIRMWARE + ".zst").symlink_to("intel/iwlwifi/" + FIRMWARE + ".zst")
        (root / "tmp").mkdir()
        (root / "usr/lib/dracut/modules.d").mkdir()
        # Model dracut with real CPIO entries and optional firmware symlinks.
        fixture = r"""
chroot() {
    local root=$1 stage=$1/tmp/contents item
    [[ $2 == /usr/bin/dracut ]]
    mkdir -p "$stage"
    for item in init usr/bin/pv usr/lib/systemd/systemd usr/lib/plymouth/renderers/drm.so \
        usr/lib/systemd/system/{plymouth-start,plymouth-switch-root,reliefos-live-root}.service \
        usr/share/plymouth/themes/reliefos/{reliefos.script,logo.png,progress.png}; do
        install -Dm644 /dev/null "$stage/$item"
    done
    source "$root/usr/lib/dracut/dracut.conf.d/40-reliefos-early-firmware.conf"
    for item in $install_optional_items; do
        if [[ -s $root$item ]]; then
            install -Dm644 "$root$item" "$stage$item"
        fi
    done
    (cd "$stage"; find . -print0 | cpio --quiet --null -o -H newc) > "$root${@: -1}"
}
"""
        result = subprocess.run([
            "bash", "-c", fixture + SCRIPT.read_text(), "test", str(ROOT), str(root),
            str(Path(directory) / "early"),
        ], capture_output=True, text=True)
        return result, root / "tmp/contents/usr/lib/firmware"

    def test_builtin_wifi_stages_raw_and_compressed_firmware(self):
        for form, suffix, contents in (
            ("raw", "", b"firmware fixture"),
            ("zstd-symlink", ".zst", b"compressed firmware fixture"),
        ):
            with self.subTest(form=form), tempfile.TemporaryDirectory() as directory:
                result, staged = self.stage(directory, form=form)
                self.assertEqual(result.returncode, 0, result.stderr)
                self.assertEqual((staged / (FIRMWARE + suffix)).read_bytes(), contents)

    def test_missing_builtin_firmware_stops_the_image_build(self):
        with tempfile.TemporaryDirectory() as directory:
            result, _ = self.stage(directory, form="missing")
            self.assertNotEqual(result.returncode, 0)
            self.assertIn("Missing early Intel AC 9462 firmware", result.stderr)

    def test_modular_kernel_can_boot_without_early_wifi_firmware(self):
        with tempfile.TemporaryDirectory() as directory:
            result, _ = self.stage(directory, form="missing", builtin=False)
            self.assertEqual(result.returncode, 0, result.stderr)


if __name__ == "__main__":
    unittest.main()
