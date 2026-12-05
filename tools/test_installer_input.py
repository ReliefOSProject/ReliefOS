"""Regressions for installer storage operations and independent Unix IPC."""
from pathlib import Path
import subprocess
import tempfile
import unittest

from runtime_test_dependencies import INSTALLER_HOST_INCLUDES

ROOT = Path(__file__).resolve().parents[1]


class InstallerInputTests(unittest.TestCase):
    def test_package_telemetry_validates_counters_and_partial_install_progress(self):
        with tempfile.TemporaryDirectory(prefix="installer-packages-") as tmp:
            executable = Path(tmp) / "packages"
            subprocess.run([
                "cc", "-std=c11", "-O1", "-g", "-Wall", "-Wextra", "-Werror",
                "-fsanitize=address,undefined", "-fno-sanitize-recover=all",
                "tools/tests/installer_package_progress_test.c",
                "userland/apps/installer/installer_package_progress.c", "-o", executable,
            ], cwd=ROOT, check=True)
            subprocess.run([executable], cwd=ROOT, check=True, timeout=10)

    def test_pacman_redraws_report_parallel_downloads_and_failed_hooks(self):
        with tempfile.TemporaryDirectory(prefix="installer-pacman-") as tmp:
            marker = Path(tmp) / "downloaded"
            collector = ["awk", "-v", "total=3", "-v", f"marker={marker}",
                         "-f", "userland/apps/installer/arch-package-progress.awk"]
            trace = (
                ":: Retrieving packages...\r\n"
                " Total (0/2) 0.0 KiB 0 KiB/s 00:00 [---] 0%\r"
                "\033[2A alpha-1.0-1-x86_64 2.0 MiB 1.0 MiB/s 00:02 [#--] 25%\r"
                " Total (0/2) 6.0 MiB 2.0 MiB/s 00:02 [##-] 60%\r"
                " beta-1.0-1-x86_64 1.0 MiB 1.0 MiB/s 00:00 [###] 100%\r"
                " Total (1/2) 7.0 MiB 2.0 MiB/s 00:01 [##-] 70%\r"
                " alpha-1.0-1-x86_64 9.0 MiB 2.0 MiB/s 00:00 [###] 100%\r"
                " Total (2/2) 10.0 MiB 2.0 MiB/s 00:00 [###] 100%\r"
                "(3/3) checking package integrity [###] 100%\r\n"
                ":: Processing package changes...\r\n"
                "(1/3) installing alpha [---] 0%\r"
                "(1/3) installing alpha [#--] 50%\r"
                "(1/3) installing alpha [###] 100%\r\n"
                "(2/3) installing beta [###] 100%\r\n"
                "(3/3) installing cached [###] 100%\r\n"
                ":: Running post-transaction hooks...\r\n"
            )
            result = subprocess.run(collector, input=trace, capture_output=True, text=True,
                                    cwd=ROOT, check=True)
            self.assertNotIn("\x1b", result.stdout)
            records = [line.split("\t") for line in result.stdout.splitlines()
                       if line.startswith("@reliefos-package ")]
            self.assertTrue(marker.is_file())
            self.assertTrue(any(row[0] == "@reliefos-package 1 3 0 2 0 25 60"
                                and row[1] == "alpha-1.0-1-x86_64" for row in records))
            self.assertTrue(any(row[0] == "@reliefos-package 3 3 0 2 2 50 100"
                                and row[1] == "alpha" for row in records))
            self.assertEqual(records[-1][0], "@reliefos-package 4 3 3 2 2 100 100")
            single = subprocess.run(collector, input=" solo 2.0 MiB 1.0 MiB/s 00:00 [###] 100%\r",
                                    capture_output=True, text=True, cwd=ROOT, check=True)
            self.assertIn("@reliefos-package 1 3 0 1 1 100 100", single.stdout)
            failed = subprocess.run(collector, input=trace + "error: hook failed\r\n",
                                    capture_output=True, text=True, cwd=ROOT)
            self.assertNotEqual(failed.returncode, 0)
            self.assertIn("error: hook failed", failed.stdout)

    def test_wrapped_labels_preserve_words_utf8_and_reflow(self):
        """Keep all label text visible as width, language and font metrics change."""
        import os
        with tempfile.TemporaryDirectory(prefix="installer-label-wrap-") as tmp:
            executable = Path(tmp) / "label-wrap"
            subprocess.run([
                "cc", "-std=c11", "-O1", "-g", "-Wall", "-Wextra", "-Werror",
                "-fsanitize=address,undefined", "-fno-sanitize-recover=all",
                "-fno-omit-frame-pointer", "-fno-pie", "-no-pie",
                "tools/tests/installer_label_wrap_test.c", "-o", executable,
            ], cwd=ROOT, check=True)
            subprocess.run([executable], cwd=ROOT, check=True, timeout=10,
                           env={**os.environ, "ASAN_OPTIONS": "detect_leaks=1:halt_on_error=1",
                                "UBSAN_OPTIONS": "print_stacktrace=1:halt_on_error=1"})

    def test_boot_preflight_allows_only_explicit_structural_gpt_replacement(self):
        """Exercise real GPT/boot checks without writing during fresh preflight."""
        with tempfile.TemporaryDirectory(prefix="installer-boot-preflight-") as tmp:
            executable = Path(tmp) / "preflight"
            image = Path(tmp) / "disk.raw"
            with image.open("xb") as stream:
                stream.truncate(768 * 1024**2)
            subprocess.run([
                "cc", "-std=gnu11", "-O1", "-g", "-fsanitize=address,undefined",
                "-ffunction-sections", "-fdata-sections", "-Wl,--gc-sections",
                "-Wl,--wrap=open,--wrap=ioctl,--wrap=stat,--wrap=lstat,--wrap=setmntent",
                *INSTALLER_HOST_INCLUDES,
                "tools/tests/installer_boot_preflight_test.c",
                "userland/apps/installer/installer_plan.c",
                "userland/runtime/src/bootloader.c", "-o", executable,
            ], cwd=ROOT, check=True)
            subprocess.run([executable, image], cwd=ROOT, check=True, timeout=15)

    def test_worker_progress_does_not_block_copying(self):
        with tempfile.TemporaryDirectory(prefix="installer-worker-") as tmp:
            executable = str(Path(tmp) / "worker")
            subprocess.run([
                "cc", "-std=gnu11", "-O1", "-g", "-Wall", "-Wextra", "-Werror",
                "-DINSTALLER_JOB_FINISH_TIMEOUT_MS=100",
                "-fsanitize=address,undefined", "tools/tests/installer_job_test.c",
                "userland/apps/installer/installer_job.c", "-o", executable,
            ], cwd=ROOT, check=True)
            subprocess.run([executable], check=True, timeout=10)

    def test_capacity_measurement_and_checked_limits(self):
        """Measure actual trees without following links; reject bytes and inode overflow."""
        with tempfile.TemporaryDirectory(prefix="installer-capacity-") as tmp:
            executable = str(Path(tmp) / "capacity")
            subprocess.run([
                "cc", "-std=gnu11", "-D_GNU_SOURCE", "-O1", "-g",
                "-fsanitize=address,undefined", "-Wall", "-Wextra", "-Werror",
                "tools/tests/installer_capacity_test.c",
                "userland/apps/installer/installer_capacity.c", "-o", executable,
            ], cwd=ROOT, check=True)
            subprocess.run([executable, tmp], cwd=ROOT, check=True, timeout=20)

    def test_target_sync_error_blocks_boot_publication(self):
        """Require the target filesystem barrier before publishing boot files."""
        with tempfile.TemporaryDirectory(prefix="installer-sync-") as tmp:
            executable = str(Path(tmp) / "copy-sync")
            subprocess.run([
                "cc", "-std=gnu11", "-O1", "-g", "-fsanitize=address,undefined",
                "-ffunction-sections", "-fdata-sections", "-Wl,--gc-sections",
                *INSTALLER_HOST_INCLUDES,
                "tools/tests/installer_copy_sync_test.c", "-o", executable,
            ], cwd=ROOT, check=True)
            subprocess.run([executable, tmp], cwd=ROOT, check=True, timeout=20)


    def test_installer_progress_tracks_online_packages(self):
        """Move to installation after the package download completes."""
        with tempfile.TemporaryDirectory(prefix="installer-progress-") as tmp:
            executable = str(Path(tmp) / "progress")
            subprocess.run([
                "cc", "-std=gnu11", "-D_GNU_SOURCE", "-O1", "-g",
                "-ffunction-sections", "-fdata-sections", "-Wl,--gc-sections",
                *INSTALLER_HOST_INCLUDES,
                "tools/tests/installer_progress_test.c",
                "userland/apps/installer/installer_package_progress.c", "-o", executable,
            ], cwd=ROOT, check=True)
            subprocess.run([executable, tmp], cwd=ROOT, check=True, timeout=10)

    def test_target_mount_transition(self):
        with tempfile.TemporaryDirectory(prefix="reliefos-installer-mount-") as tmp:
            executable = str(Path(tmp) / "mount-transition")
            subprocess.run([
                "cc", "-std=gnu11", "-O1", "-g", "-fsanitize=address,undefined",
                "-ffunction-sections", "-fdata-sections", "-Wl,--gc-sections", "-Wl,--wrap=open",
                *INSTALLER_HOST_INCLUDES,
                "tools/tests/installer_mount_transition_test.c", "userland/apps/installer/installer_partitions.c", "userland/apps/installer/installer_capacity.c", "userland/apps/installer/installer_plan.c", "-o", executable,
            ], cwd=ROOT, check=True)
            subprocess.run([executable], cwd=ROOT, check=True, timeout=10)


    def test_disk_enumeration_preserves_posix_errors(self):
        with tempfile.TemporaryDirectory(prefix="reliefos-block-errors-") as tmp:
            executable = str(Path(tmp) / "block-errors")
            subprocess.run([
                "cc", "-std=c11", "-D_GNU_SOURCE", "-O1", "-g",
                "-ffunction-sections", "-fdata-sections", "-Wl,--gc-sections",
                "-idirafter", "userland/runtime/include", "-idirafter", "include", "-Ikernel/reliefnt/include", "-Ikernel/reliefnt/include/uapi",
                "tools/tests/blockdev_errno_test.c", "-o", executable,
            ], cwd=ROOT, check=True)
            subprocess.run([executable], cwd=ROOT, check=True, timeout=10)

    def test_disconnected_ipc_clients_are_not_reported_as_would_block(self):
        with tempfile.TemporaryDirectory(prefix="reliefos-ipc-disconnect-") as tmp:
            executable = str(Path(tmp) / "ipc-disconnect")
            subprocess.run([
                "cc", "-std=c11", "-D_GNU_SOURCE", "-Wall", "-Wextra", "-Werror",
                "-O1", "-g", "-include", "sys/un.h",
                "-idirafter", "userland/runtime/include",
                "tools/tests/unix_ipc_disconnect_test.c", "userland/runtime/src/unix_ipc.c",
                "-o", executable,
            ], cwd=ROOT, check=True)
            subprocess.run([executable], cwd=ROOT, check=True, timeout=10)

    def test_descriptor_receive_preserves_next_frame(self):
        with tempfile.TemporaryDirectory(prefix="reliefos-ipc-") as tmp:
            executable = str(Path(tmp) / "ipc-frames")
            subprocess.run([
                "cc", "-std=c11", "-D_GNU_SOURCE", "-Wall", "-Wextra", "-Werror",
                "-O1", "-g", "-include", "sys/un.h",
                "-idirafter", "userland/runtime/include",
                "tools/tests/unix_ipc_frame_test.c", "userland/runtime/src/unix_ipc.c",
                "-o", executable,
            ], cwd=ROOT, check=True)
            subprocess.run([executable], cwd=ROOT, check=True, timeout=10)

    def test_partial_send_survives_paused_compositor(self):
        with tempfile.TemporaryDirectory(prefix="reliefos-ipc-send-") as tmp:
            executable = str(Path(tmp) / "partial-send")
            subprocess.run([
                "cc", "-std=c11", "-D_GNU_SOURCE", "-Wall", "-Wextra", "-Werror",
                "-O1", "-g", "-fsanitize=address,undefined", "-include", "sys/un.h",
                "-idirafter", "userland/runtime/include",
                "tools/tests/unix_ipc_partial_send_test.c", "userland/runtime/src/unix_ipc.c",
                "-o", executable,
            ], cwd=ROOT, check=True)
            subprocess.run([executable], cwd=ROOT, check=True, timeout=10)


if __name__ == "__main__":
    unittest.main()
