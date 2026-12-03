#!/usr/bin/env python3
"""Keep the live rolling installer and one fallback after Pages deployment."""

import argparse
import json
import os
from pathlib import Path
import re
import subprocess


def is_rolling_installer(release):
    return (
        re.fullmatch(r"rpr-[0-9a-f]{64}", release["tag_name"])
        and re.fullmatch(r"ReliefOS rolling installer [0-9a-f]{12}", release["name"] or "")
        and not release["draft"]
        and not release["prerelease"]
        and [asset["name"] for asset in release["assets"]] == ["reliefos-installer.iso"]
        and release["assets"][0]["state"] == "uploaded"
    )


def installers_to_prune(releases, active, previous):
    ordered = sorted(filter(is_rolling_installer, releases),
                     key=lambda release: (release["published_at"], release["id"]), reverse=True)
    tags = [release["tag_name"] for release in ordered]
    if active not in tags:
        raise ValueError(f"Deployed installer {active} is missing from the release list")

    # The signed previous Pages snapshot takes precedence over unpublished attempts.
    keep = {active}
    if previous and previous != active and previous in tags:
        keep.add(previous)
    else:
        index = tags.index(active)
        keep.update(tags[index + 1:index + 2])
    return [tag for tag in tags if tag not in keep]


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("output", type=Path)
    args = parser.parse_args()
    state = args.output / "ci"
    repository = os.environ["GITHUB_REPOSITORY"]
    active = (state / "installer-release-tag").read_text().strip()
    previous_snapshot = state / "previous-rpr"
    previous = f"rpr-{previous_snapshot.read_text().strip()}" if previous_snapshot.exists() else None

    raw = subprocess.check_output(["gh", "api", "--paginate", "--slurp",
                                   f"repos/{repository}/releases?per_page=100"], text=True)
    releases = [release for page in json.loads(raw) for release in page]
    try:
        obsolete = installers_to_prune(releases, active, previous)
    except ValueError as error:
        parser.exit(1, f"RPR release retention: {error}\n")
    for tag in obsolete:
        print(f"Pruning superseded rolling installer {tag}", flush=True)
        subprocess.run(["gh", "release", "delete", tag, "--repo", repository,
                        "--yes", "--cleanup-tag"], check=True)


if __name__ == "__main__":
    main()
