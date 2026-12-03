"""Check the release boundary before the production cleanup invokes gh."""

from pathlib import Path
import runpy
import unittest


installer_prune = runpy.run_path(
    str(Path(__file__).resolve().parents[2] / "scripts/ci/prune-rpr-releases.py")
)["installers_to_prune"]


def installer(sequence):
    return {
        "id": sequence,
        "tag_name": f"rpr-{sequence:064x}",
        "name": f"ReliefOS rolling installer {sequence:012x}",
        "published_at": f"2026-12-01T12:{sequence:02d}:00Z",
        "draft": False,
        "prerelease": False,
        "assets": [{"name": "reliefos-installer.iso", "state": "uploaded"}],
    }


class RollingInstallerRetentionTests(unittest.TestCase):
    def test_keeps_the_active_and_previously_deployed_release(self):
        old, previous, failed, active = [installer(number) for number in range(1, 5)]
        version = {**installer(5), "tag_name": "v5.3.4"}
        manual = {**installer(6), "name": "Manual build"}
        extra = {**installer(7), "assets": [*active["assets"], {"name": "notes.txt"}]}
        matches = installer_prune([old, previous, failed, active, version, manual, extra],
                                  active["tag_name"], previous["tag_name"])
        self.assertEqual(matches, [failed["tag_name"], old["tag_name"]])

    def test_retry_keeps_the_previous_published_installer(self):
        old, previous, active, failed = [installer(number) for number in range(1, 5)]
        matches = installer_prune([old, previous, active, failed], active["tag_name"], active["tag_name"])
        self.assertEqual(matches, [failed["tag_name"], old["tag_name"]])

    def test_missing_live_installer_prevents_cleanup(self):
        with self.assertRaisesRegex(ValueError, "Deployed installer.*missing"):
            installer_prune([installer(1)], installer(2)["tag_name"], None)


if __name__ == "__main__":
    unittest.main()
