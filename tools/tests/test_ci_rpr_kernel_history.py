#!/usr/bin/env python3
"""Exercise bounded RPR kernel selection with real pacman package metadata."""
import hashlib
from pathlib import Path
import shutil
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[2]
SCRIPT = ROOT / "tools/build/arch-rpr-kernel-check.sh"


@unittest.skipUnless(all(shutil.which(name) for name in ("pacman", "bsdtar", "zstd", "vercmp")),
                     "requires an Arch package-tools environment")
class KernelHistoryTests(unittest.TestCase):
    def setUp(self):
        self.directory = tempfile.TemporaryDirectory(prefix="kernel-history-")
        self.addCleanup(self.directory.cleanup)
        self.root = Path(self.directory.name)
        self.site = self.root / "site"
        self.site.mkdir()

    def package(self, destination, name, version="1-1", date=0, dependency=None, extra="", *, members=None):
        source = self.root / "package"
        source.mkdir(exist_ok=True)
        text = (f"pkgname = {name}\npkgbase = {name}\npkgver = {version}\n"
                f"pkgdesc = RPR history fixture\narch = x86_64\nsize = 0\nbuilddate = {date}\n")
        if dependency:
            text += f"depend = {dependency}=1-1\n"
        (source / ".PKGINFO").write_text(text + extra)
        members = members or {}
        for path, contents in members.items():
            member = source / path
            member.parent.mkdir(parents=True, exist_ok=True)
            member.write_text(contents)
        # A 1 MiB tar record leaves padding larger than the archive pipe buffer.
        subprocess.run(["tar", "--zstd", "--blocking-factor=2048", "--mtime=@0", "-cf", destination,
                        "-C", source, ".PKGINFO", *members], check=True)
        return destination

    def payload(self, release, date, *, members=None):
        abi = hashlib.sha256(release.encode()).hexdigest()
        name = f"reliefos-kernel-{release}-{abi}"
        return self.package(self.site / f"{name}-1-1-x86_64.pkg.tar.zst", name, date=date, members=members)

    def update(self, payload, sequence, *, previous=False):
        path = self.root / "previous.pkg.tar.zst" if previous else self.site / f"reliefos-kernel-1.{sequence}-1-x86_64.pkg.tar.zst"
        return self.package(path, "reliefos-kernel", f"1.{sequence}-1", dependency=payload.name[:-len("-1-1-x86_64.pkg.tar.zst")])

    def run_check(self, current, update, previous=None, history=None, success=True, *, rebuilt=None):
        files = sorted(self.site.glob("reliefos-kernel-*-1-1-x86_64.pkg.tar.zst"))
        result = subprocess.run(["bash", SCRIPT, current.name, update.name,
                                 str(previous or ""), str(history or ""), str(rebuilt or ""),
                                 *(p.name for p in files)],
                                cwd=self.site, text=True, capture_output=True)
        if not success:
            self.assertNotEqual(result.returncode, 0, result.stdout + result.stderr)
            return result
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        kept = (self.site / "kernel-history").read_text().splitlines()
        self.assertEqual(sorted(kept), sorted(p.name for p in self.site.glob("reliefos-kernel-*-1-1-x86_64.pkg.tar.zst")))
        return kept

    def test_first_publication_and_repeat_keep_one_payload(self):
        current = self.payload("first", 1)
        update = self.update(current, 1)
        self.assertEqual(self.run_check(current, update), [current.name])
        previous = self.update(current, 1, previous=True)
        history = self.root / "history"
        history.write_text(current.name + "\n")
        self.assertEqual(self.run_check(current, update, previous, history), [current.name])

    def test_rebuilt_kernel_keeps_published_bytes_only_when_package_contents_match(self):
        published_members = {".BUILDINFO": "old environment", ".MTREE": "old index",
                             "usr/kernel.sys": "kernel", "usr/.BUILDINFO": "installed file"}
        current = self.payload("current", 1, members=published_members)
        published = current.read_bytes()
        previous = self.update(current, 1, previous=True)
        update = self.update(current, 2)
        name = current.name.removesuffix("-1-1-x86_64.pkg.tar.zst")
        rebuilt_members = {**published_members, ".BUILDINFO": "new environment", ".MTREE": "new index"}
        destination = self.root / "rebuilt.pkg.tar.zst"
        rebuilt = self.package(destination, name, date=1, members=rebuilt_members)
        self.assertNotEqual(rebuilt.read_bytes(), published)
        self.assertEqual(self.run_check(current, update, previous, rebuilt=rebuilt), [current.name])
        self.assertEqual(current.read_bytes(), published)

        rebuilt.write_bytes(rebuilt.read_bytes()[:-1])
        result = self.run_check(current, update, previous, success=False, rebuilt=rebuilt)
        self.assertIn("cannot read rebuilt kernel package", result.stderr)
        self.assertEqual(current.read_bytes(), published)

        for members, extra in (({**rebuilt_members, "usr/kernel.sys": "changed kernel"}, ""),
                               ({**rebuilt_members, "usr/.BUILDINFO": "changed file"}, ""),
                               (rebuilt_members, "provides = another-package\n")):
            with self.subTest(members=members, metadata=extra):
                rebuilt = self.package(destination, name, date=1, extra=extra, members=members)
                result = self.run_check(current, update, previous, success=False, rebuilt=rebuilt)
                self.assertIn("kernel package identity has different contents", result.stderr)
                self.assertEqual(current.read_bytes(), published)

    def test_migration_keeps_previously_selected_not_newest_timestamp(self):
        old = self.payload("previous", 1)
        self.payload("obsolete", 99)
        current = self.payload("current", 100)
        kept = self.run_check(current, self.update(current, 4), self.update(old, 3, previous=True))
        self.assertEqual(kept, [current.name, old.name])

    def test_unchanged_kernel_does_not_accumulate_and_migration_keeps_recent_fallback(self):
        older = self.payload("older", 1)
        old = self.payload("previous", 3)
        current = self.payload("current", 4)
        update = self.update(current, 6)
        previous = self.update(current, 5, previous=True)
        self.assertEqual(self.run_check(current, update, previous), [current.name, old.name])
        self.assertFalse(older.exists())
        history = self.root / "history"
        history.write_text((self.site / "kernel-history").read_text())
        self.assertEqual(self.run_check(current, update, previous, history), [current.name, old.name])

    def test_repeated_new_kernels_retain_only_two_in_publication_order(self):
        old = self.payload("old", 20)
        current = self.payload("current", 10)
        update = self.update(current, 2)
        self.run_check(current, update, self.update(old, 1, previous=True))
        for sequence in range(3, 8):
            history = self.root / "history"
            history.write_text((self.site / "kernel-history").read_text())
            previous = self.update(current, sequence - 1, previous=True)
            new = self.payload(f"new-{sequence}", 8 - sequence)
            update = self.update(new, sequence)
            self.assertEqual(self.run_check(new, update, previous, history), [new.name, current.name])
            current = new

    def test_invalid_history_or_downgrade_never_deletes_payloads(self):
        old = self.payload("old", 1)
        current = self.payload("current", 2)
        update = self.update(current, 4)
        previous = self.update(old, 3, previous=True)
        history = self.root / "history"
        for text in ("\n", old.name + "\n" + old.name + "\n", current.name + "\n",
                     old.name + "\n../missing\n", "\n".join([old.name] * 3) + "\n"):
            with self.subTest(text=text):
                history.write_text(text)
                self.run_check(current, update, previous, history, success=False)
                self.assertTrue(old.exists() and current.exists())
        self.run_check(current, self.update(current, 2), previous, success=False)
        self.assertTrue(old.exists() and current.exists())


if __name__ == "__main__":
    unittest.main()
