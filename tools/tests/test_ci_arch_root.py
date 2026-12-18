#!/usr/bin/env python3
"""Check the generic host entry without contacting a Docker daemon."""
import json
from pathlib import Path
import os
import shutil
import subprocess
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[2]


@unittest.skipIf(os.getuid() == 0, "the Arch build entry requires an unprivileged caller")
class ArchRootTests(unittest.TestCase):
    def setUp(self):
        directory = tempfile.TemporaryDirectory(prefix="reliefos-test-arch-root-")
        self.addCleanup(directory.cleanup)
        self.work = Path(directory.name)
        self.source = self.work / "source"
        # The workflow orchestration job does not clone the real submodules.
        # Use the actual Make entry and script with a small initialized checkout.
        for name in ("Makefile", "Kconfig", "scripts/reliefos/Makefile.product",
                     "tools/build/arch-root.Dockerfile", "tools/build/arch-root.sh",
                     "tools/build/arch-image.sh", "tools/build/arch-rootfs.sh",
                     "tools/build/arch-rpr-selection.sh", "packages/arch/reliefos-filesystem/mirrorlist",
                     "packages/arch/reliefos-keyring/production-url"):
            path = self.source / name
            path.parent.mkdir(parents=True, exist_ok=True)
            shutil.copyfile(ROOT / name, path)
        kernel = self.source / "kernel/reliefnt"
        kernel.mkdir(parents=True)
        (kernel / "Makefile").touch()
        xj380layer = self.source / "third_party/xj380layer"
        xj380layer.mkdir(parents=True)
        (xj380layer / "Makefile").touch()
        for checkout in (self.source, kernel):
            subprocess.run(["git", "init", "--quiet", "--template=", str(checkout)], check=True)
        subprocess.run(["git", "-C", str(kernel), "-c", "user.name=Test", "-c",
                        "user.email=test@example.invalid", "commit", "--quiet", "--allow-empty",
                        "-m", "initial kernel"], check=True,
                       env={**os.environ, "GIT_AUTHOR_DATE": "1700000000 +0000",
                            "GIT_COMMITTER_DATE": "1700000000 +0000"})
        self.commit("initial")
        self.output = self.work / "arch-out"
        self.calls = self.work / "docker.jsonl"
        docker = self.work / "docker"
        docker.write_text(f"#!{sys.executable}\n" + """\
import json, os, sys
from pathlib import Path
args = sys.argv[1:]
log = Path(os.environ['TEST_DOCKER_LOG'])
with log.open('a') as stream:
    stream.write(json.dumps(args) + '\\n')
if args[0] == 'context':
    print(os.environ.get('TEST_DOCKER_ENDPOINT', 'unix:///var/run/docker.sock'))
elif args[0] == 'info':
    print('29.0.0')
    print(os.environ.get('TEST_DOCKER_SECURITY', 'name=seccomp,profile=builtin'))
elif args[:2] == ['image', 'inspect']:
    sys.exit(0 if log.with_suffix('.image').exists() else 1)
elif args[0] == 'build':
    if 'pacman -Syu' not in sys.stdin.read():
        sys.exit(42)
    log.with_suffix('.image').touch()
elif args[0] == 'run' and '/rootfs-install.sh' in args:
    print('rootfs archive')
""")
        docker.chmod(0o755)
        self.env = {**os.environ, "PATH": f"{self.work}:{os.environ['PATH']}",
                    "TEST_DOCKER_LOG": str(self.calls)}
        for name in ("DOCKER_HOST", "DOCKER_CONTEXT", "MAKEFLAGS", "MAKEOVERRIDES", "MFLAGS",
                     "RPR_SIGNING_FINGERPRINT", "RPR_SNAPSHOT", "RPR_SERVER_URL", "ARCH_DESKTOP",
                     "ARCH_BASE_REGISTRY", "KERNEL_SOURCE_DATE_EPOCH"):
            self.env.pop(name, None)

    def make(self, *args, **environment):
        if self.calls.exists():
            self.calls.unlink()
        result = subprocess.run(["make", "--no-print-directory", f"O={self.output}", *args],
                                cwd=self.source, env={**self.env, **environment}, text=True, capture_output=True)
        calls = [json.loads(line) for line in self.calls.read_text().splitlines()] if self.calls.exists() else []
        return result, calls

    def commit(self, message):
        subprocess.run(["git", "-C", str(self.source), "-c", "user.name=Test",
                        "-c", "user.email=test@example.invalid", "commit", "--quiet",
                        "--allow-empty", "-m", message], check=True)

    def test_doctor_and_dry_run_do_not_create_or_download(self):
        result, calls = self.make("doctor")
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertEqual({call[0] for call in calls}, {"context", "info"})
        result, calls = self.make("-n", "fetch")
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertEqual(calls, [])
        self.assertFalse(self.output.exists())

    def test_fetch_then_build_uses_a_read_only_source_and_offline_nonroot_build(self):
        result, calls = self.make("build")
        self.assertNotEqual(result.returncode, 0)
        self.assertIn("fetch", result.stderr)
        self.assertNotIn("run", [call[0] for call in calls])
        self.assertFalse(self.output.exists())
        result, calls = self.make("fetch")
        self.assertEqual(result.returncode, 0, result.stderr)
        build, = [call for call in calls if call[0] == "build"]
        self.assertNotIn("--build-arg", build)
        runs = [call for call in calls if call[0] == "run"]
        self.assertEqual(len(runs), 8)
        (kernel_fetch, tools_fetch, grub_fetch, source_fetch, ntfs_fetch,
         xj380_fetch, paru_fetch, desktop_fetch) = runs
        self.assertIn("/reliefos-build/host/bin/reliefos-deps", tools_fetch)
        self.assertIn(str(self.source / "configs/grub.lock.json"), grub_fetch)
        self.assertIn(str(self.source / "configs/application-sources.lock.json"), source_fetch)
        self.assertIn("reliefnt-fetch", kernel_fetch)
        self.assertEqual(ntfs_fetch[-7:-4],
                         ["bash", str(self.source / "tools/build/arch-ntfs.sh"), "fetch"])
        self.assertEqual(ntfs_fetch[-4:-1], [str(self.source), "/reliefos-build", "release"])
        self.assertEqual(xj380_fetch[-6:], ["make", "--no-print-directory", "-C",
                                          str(self.source / "third_party/xj380layer"),
                                          "O=/reliefos-build/arch-package/xj380layer", "fetch"])
        self.assertEqual(paru_fetch[-6:-3], ["bash", str(self.source / "tools/build/arch-paru.sh"), "fetch"])
        self.assertEqual(desktop_fetch[-6:-3], ["bash", str(self.source / "tools/build/arch-desktop.sh"), "fetch"])
        for run in runs:
            self.assertEqual(run[run.index("--network") + 1], "bridge")
            self.assertEqual(run[run.index("--user") + 1], f"{os.getuid()}:{os.getgid()}")
        result, calls = self.make("build", "ARCH_JOBS=2")
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertNotIn("build", [call[0] for call in calls])
        runs = [call for call in calls if call[0] == "run"]
        self.assertEqual(len(runs), 11)
        for run in runs:
            self.assertEqual(run[run.index("--user") + 1], f"{os.getuid()}:{os.getgid()}")
            self.assertEqual(run[run.index("--network") + 1], "none")
            self.assertIn(f"type=bind,src={self.source},dst={self.source},readonly,bind-recursive=disabled", run)
            self.assertIn(f"type=bind,src={self.output},dst=/reliefos-build,bind-recursive=disabled", run)
            self.assertIn("--read-only", run)
            self.assertIn("--pull=never", run)
        (kernel, runtime, deps, ntfs, apps, grub, paru, desktop, filesystem,
         kernel_package, boot_package) = runs
        self.assertIn("/reliefos-build/host/bin/reliefos-deps", deps)
        self.assertIn("grub-host", grub)
        self.assertIn("grub-efi", grub)
        self.assertIn("kernel", kernel)
        self.assertIn("tools", grub)
        self.assertIn("RELIEFNT_CACHE=/reliefos-build/downloads/reliefnt", kernel)
        self.assertIn("-j2", kernel)
        self.assertEqual(paru[-6:], ["bash", str(self.source / "tools/build/arch-paru.sh"), "build",
                                     str(self.source), "/reliefos-build", "2"])
        self.assertEqual(desktop[-6:], ["bash", str(self.source / "tools/build/arch-desktop.sh"), "build",
                                       str(self.source), "/reliefos-build", "2"])
        self.assertEqual(runtime[-6:], ["bash", str(self.source / "tools/build/arch-libreliefos.sh"),
                                        str(self.source), "/reliefos-build", "release", "2"])
        self.assertEqual(ntfs[-7:], ["bash", str(self.source / "tools/build/arch-ntfs.sh"), "build",
                                    str(self.source), "/reliefos-build", "release", "2"])
        self.assertEqual(apps[-6:], ["bash", str(self.source / "tools/build/arch-apps.sh"),
                                     str(self.source), "/reliefos-build", "release", "2"])
        self.assertEqual(filesystem[-4:], ["bash", str(self.source / "tools/build/arch-filesystem.sh"),
                                          str(self.source), "/reliefos-build"])
        self.assertEqual(kernel_package[-4:], ["bash", str(self.source / "tools/build/arch-kernel.sh"),
                                              str(self.source), "/reliefos-build"])
        self.assertEqual(boot_package[-6:], ["bash", str(self.source / "tools/build/arch-boot.sh"),
                                            str(self.source), "/reliefos-build", "release", "2"])

    def test_fetch_can_select_the_registry_without_changing_the_image_pin(self):
        recipe = (self.source / "tools/build/arch-root.Dockerfile").read_text().splitlines()
        self.assertIn("ARG ARCH_BASE_REGISTRY=docker.io", recipe)
        self.assertRegex(next(line for line in recipe if line.startswith("FROM ")),
                         r"^FROM \$\{ARCH_BASE_REGISTRY\}/library/archlinux@sha256:[0-9a-f]{64}$")
        result, calls = self.make("fetch", "ARCH_BASE_REGISTRY=docker.1ms.run")
        self.assertEqual(result.returncode, 0, result.stderr)
        build, = [call for call in calls if call[0] == "build"]
        self.assertEqual(build[build.index("--build-arg") + 1], "ARCH_BASE_REGISTRY=docker.1ms.run")

    def test_output_symlink_is_rejected_without_writing_the_target(self):
        target = self.work / "other"
        target.mkdir()
        self.output.symlink_to(target, target_is_directory=True)
        result, calls = self.make("fetch")
        self.assertNotEqual(result.returncode, 0)
        self.assertIn("symlink", result.stderr)
        self.assertNotIn("build", [call[0] for call in calls])
        self.assertEqual(list(target.iterdir()), [])

    def test_kernel_epoch_is_independent_of_parent_build_epoch(self):
        result, _ = self.make("fetch")
        self.assertEqual(result.returncode, 0, result.stderr)
        result, calls = self.make("build", SOURCE_DATE_EPOCH="1795933709")
        self.assertEqual(result.returncode, 0, result.stderr)
        kernel = next(call for call in calls if call[0] == "run" and "kernel" in call)
        self.assertIn("SOURCE_DATE_EPOCH=1795933709", kernel)
        self.assertIn("KERNEL_SOURCE_DATE_EPOCH=1700000000", kernel)

        result, calls = self.make("build", SOURCE_DATE_EPOCH="1795933710")
        self.assertEqual(result.returncode, 0, result.stderr)
        kernel = next(call for call in calls if call[0] == "run" and "kernel" in call)
        self.assertIn("SOURCE_DATE_EPOCH=1795933710", kernel)
        self.assertIn("KERNEL_SOURCE_DATE_EPOCH=1700000000", kernel)
        self.commit("website update without a kernel change")

        result, calls = self.make("build", SOURCE_DATE_EPOCH="0001795933710")
        self.assertEqual(result.returncode, 0, result.stderr)
        kernel = next(call for call in calls if call[0] == "run" and "kernel" in call)
        self.assertIn("SOURCE_DATE_EPOCH=1795933710", kernel)
        self.assertIn("KERNEL_SOURCE_DATE_EPOCH=1700000000", kernel)

        subprocess.run(["git", "-C", str(self.source / "kernel/reliefnt"), "-c", "user.name=Test", "-c",
                        "user.email=test@example.invalid", "commit", "--quiet", "--allow-empty",
                        "-m", "next kernel"], check=True,
                       env={**os.environ, "GIT_AUTHOR_DATE": "1700000002 +0000",
                            "GIT_COMMITTER_DATE": "1700000002 +0000"})
        result, calls = self.make("build")
        self.assertEqual(result.returncode, 0, result.stderr)
        kernel = next(call for call in calls if call[0] == "run" and "kernel" in call)
        self.assertIn("KERNEL_SOURCE_DATE_EPOCH=1700000002", kernel)

        result, calls = self.make("build", KERNEL_SOURCE_DATE_EPOCH="0001700000001")
        self.assertEqual(result.returncode, 0, result.stderr)
        kernel = next(call for call in calls if call[0] == "run" and "kernel" in call)
        self.assertIn("KERNEL_SOURCE_DATE_EPOCH=1700000001", kernel)

        result, calls = self.make("build", KERNEL_SOURCE_DATE_EPOCH="invalid")
        self.assertNotEqual(result.returncode, 0)
        self.assertIn("KERNEL_SOURCE_DATE_EPOCH", result.stderr)
        self.assertNotIn("run", [call[0] for call in calls])

        result, calls = self.make("build", SOURCE_DATE_EPOCH="invalid")
        self.assertNotEqual(result.returncode, 0)
        self.assertIn("SOURCE_DATE_EPOCH", result.stderr)
        self.assertNotIn("run", [call[0] for call in calls])

    def test_kernel_update_sequence_advances_with_first_parent_history(self):
        result, _ = self.make("fetch")
        self.assertEqual(result.returncode, 0, result.stderr)
        result, calls = self.make("build")
        self.assertEqual(result.returncode, 0, result.stderr)
        package = next(call for call in calls if call[-4:-2] == ["bash", str(self.source / "tools/build/arch-kernel.sh")])
        self.assertIn("RELIEFOS_KERNEL_PACKAGE_SEQUENCE=1", package)

        self.commit("next")
        result, calls = self.make("build")
        self.assertEqual(result.returncode, 0, result.stderr)
        package = next(call for call in calls if call[-4:-2] == ["bash", str(self.source / "tools/build/arch-kernel.sh")])
        self.assertIn("RELIEFOS_KERNEL_PACKAGE_SEQUENCE=2", package)

        result, calls = self.make("build", RELIEFOS_KERNEL_PACKAGE_SEQUENCE="0")
        self.assertNotEqual(result.returncode, 0)
        self.assertIn("RELIEFOS_KERNEL_PACKAGE_SEQUENCE", result.stderr)
        self.assertNotIn("run", [call[0] for call in calls])

    def test_kernel_only_build_does_not_rebuild_unrelated_packages(self):
        result, _ = self.make("fetch")
        self.assertEqual(result.returncode, 0, result.stderr)
        result, calls = self.make("arch-kernel", RELIEFOS_KERNEL_PACKAGE_SEQUENCE="2")
        self.assertEqual(result.returncode, 0, result.stderr)
        compile_kernel, package_kernel = [call for call in calls if call[0] == "run"]
        self.assertIn("kernel", compile_kernel)
        self.assertIn("/reliefos-build/host/bin/reliefos-kernel-tools", compile_kernel)
        self.assertEqual(package_kernel[-4:],
                         ["bash", str(self.source / "tools/build/arch-kernel.sh"),
                          str(self.source), "/reliefos-build"])
        for call in (compile_kernel, package_kernel):
            self.assertIn("RELIEFOS_KERNEL_PACKAGE_SEQUENCE=2", call)
            self.assertEqual(call[call.index("--network") + 1], "none")

    def test_unsafe_engine_or_native_output_is_rejected(self):
        for environment, expected in (({"TEST_DOCKER_ENDPOINT": "tcp://example.invalid:2376"}, "local"),
                                      ({"TEST_DOCKER_SECURITY": "name=rootless"}, "UID")):
            with self.subTest(environment=environment):
                result, calls = self.make("doctor", **environment)
                self.assertNotEqual(result.returncode, 0)
                self.assertIn(expected, result.stderr)
                self.assertNotIn("run", [call[0] for call in calls])
        self.output.mkdir()
        marker = self.output / ".reliefos-out"
        marker.write_text("native output\n")
        result, calls = self.make("fetch")
        self.assertNotEqual(result.returncode, 0)
        self.assertIn("output", result.stderr)
        self.assertNotIn("build", [call[0] for call in calls])
        self.assertEqual(marker.read_text(), "native output\n")

    def test_image_entry_requires_an_archive_and_runs_offline_with_private_metadata(self):
        result, calls = self.make("image-vmdk")
        self.assertNotEqual(result.returncode, 0)
        self.assertIn("build", result.stderr)
        self.assertNotIn("run", [call[0] for call in calls])
        result, _ = self.make("fetch")
        self.assertEqual(result.returncode, 0, result.stderr)
        result, calls = self.make("image-vmdk")
        self.assertNotEqual(result.returncode, 0)
        self.assertIn("rootfs", result.stderr)
        self.assertNotIn("run", [call[0] for call in calls])

        archive = self.output / "arch-rootfs/reliefos-systemd-rootfs.tar.zst"
        archive.parent.mkdir()
        archive.write_bytes(b"checked rootfs archive")
        result, calls = self.make("image-vmdk")
        self.assertEqual(result.returncode, 0, result.stderr)
        run, = [call for call in calls if call[0] == "run"]
        self.assertEqual(run[run.index("--network") + 1], "none")
        self.assertIn("--read-only", run)
        self.assertIn("--cap-drop=ALL", run)
        self.assertNotIn("--privileged", run)
        self.assertNotIn("--cap-add=SYS_ADMIN", run)
        self.assertIn(f"type=bind,src={self.source},dst=/source,readonly,bind-recursive=disabled", run)
        self.assertIn(f"type=bind,src={archive},dst=/rootfs.tar.zst,readonly", run)
        self.assertEqual(run[-6:-3], ["bash", "/source/tools/build/arch-image-build.sh", "/source"])
        self.assertEqual(run[-2:], [str(os.getuid()), str(os.getgid())])

    def test_rootfs_records_selected_online_rpr_and_rejects_invalid_url(self):
        result, _ = self.make("fetch")
        self.assertEqual(result.returncode, 0, result.stderr)
        snapshot = self.output / "rpr-testing" / ("a" * 64)
        snapshot.mkdir(parents=True)
        for name in ("rpr.gpg", "rpr.db", "rpr.db.sig", "rpr.files", "rpr.files.sig", "SHA256SUMS"):
            (snapshot / name).write_text("fixture")
        options = {"RPR_SIGNING_FINGERPRINT": "A" * 40, "RPR_SNAPSHOT": str(snapshot)}
        result, calls = self.make("rootfs", **options,
                                  RPR_SERVER_URL="https://testing.example/rpr")
        self.assertEqual(result.returncode, 0, result.stderr)
        run, = [call for call in calls if call[0] == "run"]
        self.assertEqual(run[-3:], ["A" * 40, "icewm", "https://testing.example/rpr"])
        self.assertIn(f"type=bind,src={self.source}/packages/arch/reliefos-filesystem/mirrorlist,"
                      "dst=/guest-mirrorlist,readonly", run)
        self.assertIn(f"type=bind,src={self.source}/packages/arch/reliefos-keyring,"
                      "dst=/guest-keyring,readonly,bind-recursive=disabled", run)

        result, calls = self.make("rootfs", **options)
        self.assertEqual(result.returncode, 0, result.stderr)
        run, = [call for call in calls if call[0] == "run"]
        self.assertEqual(run[-1], "https://reliefosproject.github.io/ReliefOS/rpr")

        result, calls = self.make("rootfs", **options,
                                  RPR_SERVER_URL="https://testing.example/rpr\n[extra]")
        self.assertNotEqual(result.returncode, 0)
        self.assertNotIn("run", [call[0] for call in calls])


if __name__ == "__main__":
    unittest.main()
