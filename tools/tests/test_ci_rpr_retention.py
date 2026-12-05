#!/usr/bin/env python3
"""Check signed previous-snapshot URL retention without unbounded kernels."""
import hashlib
import os
from pathlib import Path
import shutil
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[2]
SCRIPT = ROOT / "scripts/ci/restore-rpr.sh"


@unittest.skipUnless(shutil.which("gpg") and shutil.which("gpgv"), "requires GnuPG")
class PreviousSnapshotTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.directory = tempfile.TemporaryDirectory(prefix="rpr-retention-")
        cls.root = Path(cls.directory.name)
        cls.home = cls.root / "gnupg"
        cls.home.mkdir(mode=0o700)
        cls.gpg = ["gpg", "--batch", "--homedir", str(cls.home)]
        subprocess.run([*cls.gpg, "--pinentry-mode", "loopback", "--passphrase", "",
                        "--quick-generate-key", "RPR disposable fixture", "ed25519", "sign", "1d"],
                       check=True, capture_output=True)
        keys = subprocess.check_output([*cls.gpg, "--with-colons", "--list-keys"], text=True)
        cls.fingerprint = next(line.split(":")[9] for line in keys.splitlines() if line.startswith("fpr:"))
        cls.public = subprocess.check_output([*cls.gpg, "--export", cls.fingerprint])

    @classmethod
    def tearDownClass(cls):
        subprocess.run(["gpgconf", "--homedir", str(cls.home), "--kill", "all"], check=True)
        cls.directory.cleanup()

    def setUp(self):
        self.work = self.root / self._testMethodName
        self.previous = self.work / "rpr-testing" / ("a" * 64)
        self.current = self.work / "pages/rpr"
        self.previous.mkdir(parents=True)
        self.current.mkdir(parents=True)
        (self.work / "ci").mkdir()
        (self.work / "ci/previous-rpr").write_text("a" * 64 + "\n")
        for path in (self.previous, self.current):
            (path / "rpr.gpg").write_bytes(self.public)
        (self.current / "rpr.db").write_text("database fixture")

    def sign(self, path):
        subprocess.run([*self.gpg, "--yes", "--output", str(path) + ".sig", "--detach-sign", path],
                       check=True, capture_output=True)

    def payload(self, name):
        return f"reliefos-kernel-{name}-{hashlib.sha256(name.encode()).hexdigest()}-1-1-x86_64.pkg.tar.zst"

    def write_history(self, directory, members):
        path = directory / "kernel-history"
        path.write_text("".join(name + "\n" for name in members))
        self.sign(path)

    def retain(self, success=True):
        result = subprocess.run(["bash", SCRIPT, "retain", self.work], capture_output=True, text=True,
                                env={**os.environ, "RPR_SIGNING_FINGERPRINT": self.fingerprint,
                                     "GNUPGHOME": str(self.home)})
        self.assertEqual(result.returncode == 0, success, result.stdout + result.stderr)

    def test_only_previous_index_kernels_survive_one_generation(self):
        old, active, new, obsolete = map(self.payload, ("old", "active", "new", "obsolete"))
        self.write_history(self.previous, [active, old])
        self.write_history(self.current, [new, active])
        for name in (old, active, obsolete, "reliefos-installer-1-1-x86_64.pkg.tar.zst"):
            (self.previous / name).write_text(name)
            self.sign(self.previous / name)
        for name in (new, active):
            (self.current / name).write_text(name)
        self.retain()
        self.assertEqual({p.name for p in self.current.glob("reliefos-kernel-*.pkg.tar.zst")}, {old, active, new})
        self.assertTrue((self.current / "reliefos-installer-1-1-x86_64.pkg.tar.zst").is_file())
        self.assertFalse((self.current / obsolete).exists())

    def test_legacy_snapshot_does_not_restore_its_entire_kernel_archive(self):
        active, new = map(self.payload, ("active", "new"))
        self.write_history(self.current, [new, active])
        for name in (active, self.payload("obsolete-1"), self.payload("obsolete-2")):
            (self.previous / name).write_text(name)
            self.sign(self.previous / name)
        (self.current / new).write_text(new)
        self.retain()
        self.assertEqual({p.name for p in self.current.glob("reliefos-kernel-*.pkg.tar.zst")}, {active, new})

    def test_changed_signed_history_or_package_is_rejected(self):
        active = self.payload("active")
        self.write_history(self.previous, [active])
        (self.previous / "kernel-history").write_text(self.payload("attacker") + "\n")
        self.retain(success=False)
        self.write_history(self.previous, [active])
        (self.previous / active).write_text("old bytes")
        self.sign(self.previous / active)
        (self.current / active).write_text("changed bytes")
        self.retain(success=False)

    def test_restore_accepts_and_preserves_signed_kernel_history(self):
        self.write_history(self.previous, [self.payload("active")])
        (self.previous / "source-commit").write_text("b" * 40 + "\n")
        for name in ("rpr.db", "rpr.files"):
            (self.previous / name).write_text("fixture database")
            self.sign(self.previous / name)
        manifest = "".join(f"{hashlib.sha256(path.read_bytes()).hexdigest()}  ./{path.name}\n"
                           for path in sorted(self.previous.iterdir()))
        (self.previous / "SHA256SUMS").write_text(manifest)
        binary = self.work / "bin"
        binary.mkdir()
        curl = binary / "curl"
        curl.write_text("#!/usr/bin/env python3\n"
                        "import os, pathlib, shutil, sys\n"
                        "args = sys.argv[1:]\n"
                        "source = pathlib.Path(os.environ['FIXTURE_REPOSITORY']) / args[-1].rsplit('/', 1)[1]\n"
                        "shutil.copyfile(source, args[args.index('--output') + 1])\n"
                        "if '--write-out' in args: print('200', end='')\n")
        curl.chmod(0o755)
        destination = self.work / "restored"
        result = subprocess.run(["bash", SCRIPT, "restore", destination], capture_output=True, text=True,
                                env={**os.environ, "PATH": str(binary) + os.pathsep + os.environ["PATH"],
                                     "FIXTURE_REPOSITORY": str(self.previous),
                                     "RPR_SIGNING_FINGERPRINT": self.fingerprint,
                                     "RPR_SERVER_URL": "https://fixture.invalid/rpr"})
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        identity = hashlib.sha256(manifest.encode()).hexdigest()
        restored = destination / "rpr-testing" / identity
        self.assertEqual((restored / "kernel-history").read_bytes(),
                         (self.previous / "kernel-history").read_bytes())
        self.assertEqual((restored / "kernel-history.sig").read_bytes(),
                         (self.previous / "kernel-history.sig").read_bytes())


if __name__ == "__main__":
    unittest.main()
