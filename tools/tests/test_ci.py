#!/usr/bin/env python3
"""Regressions for skipped gates, cross-commit artifacts, and scoped checks."""
import copy
import importlib.util
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest

spec = importlib.util.spec_from_file_location("reliefos_ci", Path(__file__).parents[1] / "ci.py")
ci = importlib.util.module_from_spec(spec)
spec.loader.exec_module(ci)
SHA = "a" * 40


class ScopeTests(unittest.TestCase):
    def select(self, paths, **kwargs):
        return ci.select_checks(paths, event="pull_request", **kwargs)

    def test_documentation_only_skips_product_build(self):
        self.assertEqual(self.select(["Documentation/index.rst", "Documentation/locale/en/index.po"]),
                         dict(build=False, docs=True))

    def test_templates_and_workflow_guide_use_repository_checks(self):
        self.assertEqual(self.select([".github/ISSUE_TEMPLATE/01-bug.yml",
                                      ".github/PULL_REQUEST_TEMPLATE.md", ".github/CI.md",
                                      "tools/check_github_forms.py"]),
                         dict(build=False, docs=False))

    def test_unknown_and_removed_source_paths_require_a_build(self):
        for path in ("userland/new.cpp", "old-source.c", "tools/ci.py", "scripts/ci/smoke.sh"):
            with self.subTest(path=path):
                self.assertTrue(self.select([path])["build"])

    def test_shared_inputs_verify_both_consumers(self):
        for path in ("kernel/reliefnt", "Makefile", "configs/build-version", ".github/workflows/ci.yml"):
            with self.subTest(path=path):
                self.assertEqual(self.select([path]), dict(build=True, docs=True))

    def test_mixed_source_and_docs_changes_run_both(self):
        self.assertEqual(self.select(["Documentation/index.rst", "userland/app.c"]),
                         dict(build=True, docs=True))

    def test_push_merge_queue_and_manual_dispatch_require_all_checks(self):
        for event in ("push", "merge_group", "workflow_dispatch"):
            with self.subTest(event=event):
                self.assertEqual(ci.select_checks([], event=event), dict(build=True, docs=True))

    def test_changes_cli_reads_deleted_and_renamed_paths_from_git(self):
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)

            def git(*args):
                return subprocess.check_output([
                    "git", "-c", "user.name=CI fixture", "-c", "user.email=ci@example.invalid", *args],
                    cwd=root, text=True, stderr=subprocess.PIPE).strip()

            base_branch = "release/maintenance"
            git("init", "-q", "-b", base_branch)
            (root / "Documentation").mkdir()
            (root / "Documentation/removed.rst").write_text("old manual")
            (root / "old-source.c").write_text("source")
            git("add", ".")
            git("commit", "-q", "-m", "base")
            base = git("rev-parse", "HEAD")
            (root / "Documentation/removed.rst").unlink()
            git("add", "-A")
            git("commit", "-q", "-m", "remove manual")
            event, output = root / "event.json", root / "output"
            event.write_text(json.dumps({"pull_request": {"base": {"sha": base, "ref": base_branch}}}))

            def selected():
                output.write_text("")
                subprocess.run([sys.executable, ci.__file__, "changes"], cwd=root, check=True,
                               capture_output=True, text=True,
                               env=dict(os.environ, GITHUB_EVENT_PATH=str(event),
                                        GITHUB_EVENT_NAME="pull_request", GITHUB_REF="refs/pull/1/merge",
                                        GITHUB_SHA=git("rev-parse", "HEAD"), GITHUB_OUTPUT=str(output)))
                return dict(line.split("=", 1) for line in output.read_text().splitlines())

            self.assertEqual(selected(), dict(build="false", docs="true"))
            # Renaming source into the manuals must still select a build. The
            # newline also exercises Git's NUL-separated pathname transport.
            (root / "old-source.c").rename(root / "Documentation/renamed\nsource.rst")
            git("add", "-A", "--", "old-source.c", "Documentation")
            git("commit", "-q", "-m", "rename source")
            self.assertEqual(selected(), dict(build="true", docs="true"))


class ArtifactTests(unittest.TestCase):
    def setUp(self):
        self.work = tempfile.TemporaryDirectory()
        self.addCleanup(self.work.cleanup)
        self.root = Path(self.work.name) / "products"
        for name in ci.ARTIFACTS:
            path = self.root / name
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_bytes(name.encode())
        (self.root / "kernel-install/install.bundle.json").write_text(json.dumps({"release": "5.3.3-test"}))

    def test_round_trip_binds_images_to_kernel_identity(self):
        expected = ci.write_manifest(self.root, SHA)
        self.assertEqual(ci.verify_manifest(self.root, SHA), expected)
        self.assertEqual(expected["kernel_release"], "5.3.3-test")

    def test_different_commit_is_rejected(self):
        ci.write_manifest(self.root, SHA)
        with self.assertRaisesRegex(ValueError, "commit mismatch"):
            ci.verify_manifest(self.root, "b" * 40)

    def test_missing_empty_and_modified_images_are_rejected(self):
        image = self.root / "images/reliefos-installer.iso"
        original = image.read_bytes()
        ci.write_manifest(self.root, SHA)
        for content in (None, b"", b"modified image"):
            with self.subTest(content=content):
                image.unlink(missing_ok=True)
                if content is not None:
                    image.write_bytes(content)
                with self.assertRaises(ValueError):
                    ci.verify_manifest(self.root, SHA)
                image.write_bytes(original)

    def test_incomplete_manifest_and_extra_paths_are_rejected(self):
        original = ci.write_manifest(self.root, SHA)
        for added in (False, True):
            manifest = copy.deepcopy(original)
            if added:
                manifest["files"]["../../private-key"] = manifest["files"]["images/reliefos.vmdk"]
            else:
                del manifest["files"]["images/reliefos.vmdk"]
            (self.root / ci.MANIFEST).write_text(json.dumps(manifest))
            with self.assertRaisesRegex(ValueError, "complete product set"):
                ci.verify_manifest(self.root, SHA)

    def test_symlinked_input_is_rejected(self):
        image = self.root / "images/reliefos.vmdk"
        outside = Path(self.work.name) / "outside"
        outside.write_bytes(image.read_bytes())
        ci.write_manifest(self.root, SHA)
        image.unlink()
        image.symlink_to(outside)
        with self.assertRaisesRegex(ValueError, "Symlinked artifact"):
            ci.verify_manifest(self.root, SHA)

    def test_boot_failure_keeps_other_boot_checks_and_checksums(self):
        checkout = Path(ci.__file__).resolve().parents[1]
        work = Path(self.work.name)
        trace = work / "calls"
        compiler = work / "cc"
        compiler.write_text("#!/bin/sh\nexit 0\n")
        compiler.chmod(0o755)
        python = work / "python3"
        python.write_text(
            '#!/bin/sh\nprintf "%s\\n" "$*" >> "$CI_TRACE"\n'
            'case "$*" in\n'
            '  "tools/ci.py "*) script=$1; shift; exec "$CI_PYTHON" "$CI_CHECKOUT/$script" "$@" ;;\n'
            '  *" --media usb "*)\n'
            '    if [ "$CI_DAMAGE_IMAGE" = yes ]; then printf x >> "$3"; fi ;;\n'
            '  "tools/test_arch_installer_iso.py "*) exit 17 ;;\n'
            'esac\n'
        )
        python.chmod(0o755)

        for damage in ("no", "yes"):
            with self.subTest(damage=damage):
                trace.write_text("")
                result = subprocess.run(
                    ["bash", checkout / "scripts/ci/smoke.sh", self.root], cwd=work,
                    env=dict(os.environ, PATH=f"{work}:{os.environ['PATH']}", SMOKE_FIRMWARE="uefi",
                             GITHUB_SHA=SHA, CI_TRACE=str(trace), CI_PYTHON=sys.executable,
                             CI_CHECKOUT=str(checkout), CI_DAMAGE_IMAGE=damage),
                    capture_output=True, text=True)
                calls = trace.read_text().splitlines()
                self.assertEqual([call.split()[:2] for call in calls],
                                 [["tools/ci.py", "manifest"],
                                  ["tools/test_arch_installer_iso.py", "--iso"],
                                  ["tools/test_arch_systemd_qemu.py", "--disk"],
                                  ["tools/test_arch_installer_iso.py", "--iso"],
                                  ["tools/ci.py", "verify"]])
                self.assertIn("--media usb", calls[3])
                if damage == "yes":
                    self.assertIn("Artifact checksum or size mismatch", result.stderr)
                    self.assertNotEqual(result.returncode, 0)
                else:
                    self.assertEqual(result.returncode, 17, result.stderr)


class ArchPackageTests(unittest.TestCase):
    def test_archives_are_checked_before_their_consumers_run(self):
        checkout = Path(ci.__file__).resolve().parents[1]
        with tempfile.TemporaryDirectory() as directory:
            work = Path(directory)
            root = work / "build products"
            archives = root / "packages/arch"
            archives.mkdir(parents=True)
            for name in ("generated/system/rntImage", "generated/system/kernel.debug",
                         "kernel-install/install.bundle.json"):
                path = root / name
                path.parent.mkdir(parents=True, exist_ok=True)
                path.write_text(name)
            for name in ("paru", "reliefos-filesystem", "reliefos-st", "reliefos-desktop",
                         "xf86-video-fbdev", "xf86-input-evdev", "xf86-input-libinput"):
                (archives / f"{name}-1-1-x86_64.pkg.tar.zst").write_text(name)
            for name, packages in {
                "libreliefos": ["libreliefos-5.4.1-1.1-x86_64.pkg.tar.zst"],
                "reliefos-boot": ["reliefos-boot-1.1-1-x86_64.pkg.tar.zst"],
                "reliefos-kernel": ["reliefos-kernel-5.4.1-test-1-1-x86_64.pkg.tar.zst",
                                    "reliefos-kernel-1.1-1-x86_64.pkg.tar.zst"],
            }.items():
                (archives / f"{name}-current").write_text("\n".join(packages) + "\n")
                for package in packages:
                    (archives / package).write_text(package)

            docker = work / "docker"
            docker.write_text("#!/bin/sh\nprintf 'package consumer\\n'\n")
            docker.chmod(0o755)

            def check():
                return subprocess.run(["bash", "scripts/ci/arch-packages.sh", root],
                                      cwd=checkout, capture_output=True, text=True,
                                      env=dict(os.environ, PATH=f"{work}:{os.environ['PATH']}"))

            result = check()
            self.assertEqual(result.returncode, 0, result.stderr)
            self.assertEqual(result.stdout.splitlines(), ["package consumer"] * 2)
            (archives / "paru-2-1-x86_64.pkg.tar.zst").write_text("duplicate")
            result = check()
            self.assertNotEqual(result.returncode, 0)
            self.assertIn("expected one paru archive, found 2", result.stderr)
            self.assertEqual(result.stdout, "")
            (root / "generated/system/rntImage").unlink()
            result = check()
            self.assertNotEqual(result.returncode, 0)
            self.assertIn("missing or empty generated/system/rntImage", result.stderr)


class ReleaseInputsTests(unittest.TestCase):
    def test_round_trip_and_reject_mismatched_release_inputs(self):
        checkout = Path(ci.__file__).resolve().parents[1]
        script = checkout / "scripts/ci/pages-inputs.sh"
        with tempfile.TemporaryDirectory() as directory:
            work = Path(directory)
            source, target, handoff = (work / name for name in ("source", "target", "handoff"))
            for root in (source, target):
                root.mkdir()
                (root / ".reliefos-arch-root").touch()
            inputs = ("packages/arch/example-1-1-any.pkg.tar.zst", "packages/arch/example-current",
                      "host/bin/reliefos-kernel-tools", "host/bin/reliefos-ventoy-media",
                      "grub-host/bin/grub-mkimage",
                      "grub-host/lib/grub/i386-pc/reliefos.mod", "grub-efi/bin/grub-mkstandalone",
                      "grub-efi/lib/grub/x86_64-efi/reliefos.mod")
            for name in (*inputs, "images/reliefos.raw", "packages/arch/repo.sig"):
                path = source / name
                path.parent.mkdir(parents=True, exist_ok=True)
                path.write_text(name)
            for name in ("host/bin/reliefos-kernel-tools", "host/bin/reliefos-ventoy-media",
                         "grub-efi/bin/grub-mkstandalone"):
                (source / name).chmod(0o755)

            def run(command, root, *, check=True):
                return subprocess.run(["bash", script, command, root, handoff], cwd=checkout,
                                      check=check, capture_output=True, text=True)

            run("pack", source)
            run("restore", target)
            for name in inputs:
                self.assertEqual((target / name).read_text(), name)
            self.assertTrue(os.access(target / "grub-efi/bin/grub-mkstandalone", os.X_OK))
            self.assertTrue(os.access(target / "host/bin/reliefos-ventoy-media", os.X_OK))
            for name in ("images/reliefos.raw", "packages/arch/repo.sig"):
                self.assertFalse((target / name).exists())

            with (handoff / "inputs.tar").open("ab") as archive:
                archive.write(b"changed archive")
            error = run("restore", target, check=False)
            self.assertNotEqual(error.returncode, 0)
            self.assertIn("checksum mismatch", error.stderr)
            (handoff / "source-commit").write_text("0" * 40 + "\n")
            error = run("restore", target, check=False)
            self.assertNotEqual(error.returncode, 0)
            self.assertIn("different commit", error.stderr)


class PublishPagesTests(unittest.TestCase):
    def test_assemble_checks_site_and_installer_sizes(self):
        checkout = Path(ci.__file__).resolve().parents[1]
        with tempfile.TemporaryDirectory() as directory:
            work = Path(directory)
            output = work / "release output"
            fingerprint = "A" * 40
            files = {"rpr-testing/current-" + fingerprint: "b" * 64 + "\n",
                     "pages/rpr/source-commit": SHA + "\n",
                     "images/reliefos-installer.iso": "installer"}
            for name, contents in files.items():
                path = output / name
                path.parent.mkdir(parents=True, exist_ok=True)
                path.write_text(contents)
            # Exercise the publisher's checks on prebuilt files without rebuilding them.
            make = work / "make"
            make.write_text("#!/bin/sh\nexit 0\n")
            make.chmod(0o755)
            env = dict(os.environ, PATH=f"{work}:{os.environ['PATH']}", GITHUB_SHA=SHA,
                       RPR_SIGNING_FINGERPRINT=fingerprint, GITHUB_REPOSITORY="ReliefOSProject/ReliefOS")

            def assemble():
                return subprocess.run(["bash", "scripts/ci/publish-pages.sh", "assemble", output],
                                      cwd=checkout, env=env, capture_output=True, text=True)

            result = assemble()
            self.assertEqual(result.returncode, 0, result.stderr)

            for path, size, message in (
                (output / "pages/large.bin", 1_000_000_001, "Production site exceeds"),
                (output / "images/reliefos-installer.iso", 2_147_483_648, "Installer exceeds"),
            ):
                with self.subTest(path=path.name):
                    with path.open("wb") as stream:
                        stream.truncate(size)
                    result = assemble()
                    self.assertEqual(result.returncode, 1, result.stderr)
                    self.assertIn(message, result.stderr)


class GateTests(unittest.TestCase):
    def needs(self, build=True, docs=True):
        result = {name: {"result": "success"} for name in ci.STAGES}
        result["changes"]["outputs"] = {"build": str(build).lower(), "docs": str(docs).lower()}
        if not build:
            for name in ("arch_root", "regressions"):
                result[name]["result"] = "skipped"
        if not docs:
            result["documentation"]["result"] = "skipped"
        return result

    def test_successful_full_and_documentation_only_runs(self):
        for build, docs in ((True, True), (True, False), (False, True), (False, False)):
            self.assertTrue(ci.summary(self.needs(build, docs))[0])

    def test_summary_lists_only_checks_run_or_required(self):
        passed, summary = ci.summary(self.needs(build=False, docs=True))
        self.assertTrue(passed)
        self.assertIn("| Documentation | yes | success |", summary)
        self.assertNotIn("Arch products", summary)
        self.assertNotIn("Native regressions", summary)

    def test_failed_cancelled_or_skipped_required_stage_fails_gate(self):
        for stage in ci.STAGES:
            for result in ("failure", "cancelled", "skipped"):
                with self.subTest(stage=stage, result=result):
                    needs = self.needs()
                    needs[stage]["result"] = result
                    self.assertFalse(ci.summary(needs)[0])

    def test_required_cross_distribution_build_cannot_be_skipped(self):
        needs = self.needs()
        self.assertTrue(ci.summary(needs)[0])
        for result in ("failure", "cancelled", "skipped", "missing"):
            with self.subTest(result=result):
                self.assertFalse(ci.summary({**needs, "arch_root": {"result": result}})[0])

    def test_missing_job_or_invalid_scope_fails_gate(self):
        needs = self.needs()
        del needs["arch_root"]
        self.assertFalse(ci.summary(needs)[0])
        needs = self.needs()
        needs["changes"]["outputs"]["build"] = ""
        self.assertFalse(ci.summary(needs)[0])

    def test_product_success_does_not_replace_regression_results(self):
        for result in ("failure", "cancelled", "skipped", "missing"):
            with self.subTest(result=result):
                needs = self.needs()
                if result == "missing":
                    del needs["regressions"]
                else:
                    needs["regressions"]["result"] = result
                self.assertFalse(ci.summary(needs)[0])


class BuildHarnessTests(unittest.TestCase):
    def test_contract_submakes_keep_jobserver_and_dry_runs_execute_nothing(self):
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            source = Path(__file__).parents[2]
            script = root / "contract.sh"
            observed = root / "observed"
            child = root / "child.mk"
            child.write_text(f"check:\n\t@printf '%s\\n' '$(MAKEFLAGS)' > {observed}\n")
            script.write_text(f"#!/bin/sh\nset -eu\nmake --no-print-directory -f {child} check\n")
            makefile = root / "Makefile"
            makefile.write_text(
                f"RELIEFOS_SRC := {source}\nO := {root}/out\nO_HOST := $(O)/host\n"
                "RELIEFOS_LOG_SHELL = :\n"
                f"include {source}/scripts/reliefos/Makefile.tests\n"
                f"RELIEFOS_BUILD_TESTS := {script}\n"
                ".PHONY: contract-harness\n"
                "contract-harness:\n"
                "\t+@$(call RELIEFOS_RUN_CONTRACT_TESTS,$(RELIEFOS_BUILD_TESTS))\n")

            def run(*arguments, check=True):
                return subprocess.run(["make", "--no-print-directory", "-f", str(makefile),
                                       "-j2", *arguments, "contract-harness"], cwd=root,
                                      env={key: value for key, value in os.environ.items()
                                           if key not in {"MAKEFLAGS", "MFLAGS", "MAKELEVEL", "MAKEOVERRIDES"}},
                                      capture_output=True, text=True, check=check)

            run("-n")
            self.assertFalse(observed.exists(), "make -n must not run contract scripts")
            run("-q", check=False)
            self.assertFalse(observed.exists(), "make -q must not run contract scripts")
            run("-t")
            self.assertFalse(observed.exists(), "make -t must not run contract scripts")
            result = run()
            self.assertNotIn("jobserver unavailable", result.stderr)
            self.assertRegex(observed.read_text(), r"(?:^| )-j2(?: |$)")
            self.assertIn("TIME - contract.sh:", result.stdout)
            # A suite that prints a failure but exits zero still fails the gate.
            script.write_text("#!/bin/sh\nprintf 'FAIL - counted failure\\n'\n")
            self.assertNotEqual(run(check=False).returncode, 0)


class MirrorTests(unittest.TestCase):
    def test_local_mirror_forces_updates_prunes_branches_and_keeps_tags(self):
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            source, mirror, checkout = (root / name for name in ("source", "mirror", "checkout"))

            def git(*args, cwd=source):
                return subprocess.check_output(["git", "-c", "user.name=CI fixture",
                                                "-c", "user.email=ci@example.invalid", *map(str, args)],
                                               cwd=cwd, stderr=subprocess.PIPE, text=True).strip()

            git("init", "-q", "-b", "main", source, cwd=root)
            git("commit", "-q", "--allow-empty", "-m", "first")
            first = git("rev-parse", "HEAD")
            git("branch", "feature")
            git("tag", "source-only")
            git("clone", "-q", "--bare", source, mirror, cwd=root)
            git("branch", "obsolete", cwd=mirror)
            git("tag", "mirror-only", cwd=mirror)
            git("tag", "-d", "source-only", cwd=mirror)
            git("clone", "-q", source, checkout, cwd=root)
            git("remote", "add", "sourcehut-0", mirror, cwd=checkout)
            git("commit", "-q", "--allow-empty", "-m", "second")
            git("branch", "-D", "feature")
            script = Path(__file__).parents[2] / "scripts/ci/sourcehut-sync.sh"
            subprocess.run(["bash", str(script)], cwd=checkout,
                           env=dict(os.environ, SOURCEHUT_SYNC_COUNT="1"),
                           capture_output=True, text=True, check=True)
            self.assertEqual(git("for-each-ref", "--format=%(refname) %(objectname)", "refs/heads", cwd=mirror),
                             git("for-each-ref", "--format=%(refname) %(objectname)", "refs/heads"))
            self.assertEqual(git("tag", cwd=mirror), "mirror-only")
            self.assertEqual(git("rev-parse", "mirror-only", cwd=mirror), first)


if __name__ == "__main__":
    unittest.main()
