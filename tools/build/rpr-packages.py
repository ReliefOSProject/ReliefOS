#!/usr/bin/env python3
"""Render a package catalog from the verified pacman sync database."""

import argparse
from dataclasses import dataclass
from html import escape
from pathlib import Path, PurePosixPath
import re
import subprocess
import tarfile


ROOT = Path(__file__).resolve().parents[2]
COMMIT_URL = "https://github.com/ReliefOSProject/ReliefOS/commit/"
SOURCE_PATHS = {
    "libreliefos": ("userland/runtime", "tools/build/arch-libreliefos.sh"),
    "paru": ("tools/build/arch-paru.sh",),
    "reliefos-boot": ("userland/apps/kernelbundle", "boot/grub", "tools/build/arch-boot.sh"),
    "reliefos-desktop": ("system/xorg", "system/plymouth", "logo.png", "tools/build/arch-desktop.sh",
                         "tools/build/install-plymouth-theme.sh"),
    "reliefos-filesystem": ("tools/build/arch-filesystem.sh",),
    "reliefos-keyring": ("tools/build/arch-rpr-sign.sh",),
    "reliefos-ntfs": ("userland/fs/ntfs", "patches/slate-ntfs", "tools/build/arch-ntfs.sh"),
    "reliefos-st": ("tools/build/arch-desktop.sh",),
}


@dataclass(frozen=True)
class Package:
    name: str
    version: str
    description: str
    download_size: int
    build_date: int | None
    depends: list[str]
    optional: list[str]


def read_packages(database):
    packages = {}
    with tarfile.open(database, "r:gz") as archive:
        for member in archive:
            path = PurePosixPath(member.name)
            if not member.isfile() or len(path.parts) != 2 or path.name != "desc":
                continue
            with archive.extractfile(member) as desc:
                sections = desc.read().decode("utf-8").strip().split("\n\n")
            fields = {}
            for section in sections:
                title, *values = section.splitlines()
                fields[title] = values
            name, = fields["%NAME%"]
            version, = fields["%VERSION%"]
            size, = fields["%CSIZE%"]
            if not re.fullmatch(r"[a-z0-9_+@][a-z0-9._+@-]*", name) or name in packages:
                raise ValueError(f"invalid or duplicate package name {name!r}")
            packages[name] = Package(
                name, version, " ".join(fields.get("%DESC%", [])), int(size),
                int(fields["%BUILDDATE%"][0]) if "%BUILDDATE%" in fields else None,
                fields.get("%DEPENDS%", []), fields.get("%OPTDEPENDS%", []),
            )
    if not packages:
        raise ValueError("the repository has no package metadata")
    return sorted(packages.values(), key=lambda package: package.name)


def git(source_root, *arguments, check=True):
    return subprocess.run(["git", "-C", source_root, *arguments], check=check,
                          stdout=subprocess.PIPE, stderr=subprocess.PIPE, encoding="utf-8", errors="replace")


def package_changes(packages, source_root, snapshot):
    if (not re.fullmatch(r"[0-9a-f]{40}|[0-9a-f]{64}", snapshot) or
            git(source_root, "cat-file", "-e", f"{snapshot}^{{commit}}", check=False).returncode):
        return {}

    manifest = git(source_root, "show", f"{snapshot}:tools/build/arch-applications.list", check=False).stdout
    apps = {}
    for line in manifest.splitlines():
        if line.strip() and not line.lstrip().startswith("#"):
            target, name, *details = line.split()
            if details[-1] == "submodule":
                apps[name] = [f"third_party/{target}"]
            else:
                apps[name] = [f"userland/apps/{target}", f"configs/nls/po/{target}"]

    changes = {}
    for package in packages:
        name = package.name
        if name in apps:
            paths = ["packages/arch/reliefos-apps", *apps[name]]
        elif name == "reliefos-kernel" or name.startswith("reliefos-kernel-"):
            recipe = "reliefos-kernel-update" if name == "reliefos-kernel" else "reliefos-kernel"
            paths = [f"packages/arch/{recipe}", "kernel/reliefnt", "tools/build/arch-kernel.sh"]
        else:
            paths = [f"packages/arch/{name}", *SOURCE_PATHS.get(name, ())]

        limit = [f"--until=@{package.build_date}"] if package.build_date is not None else []
        log = git(source_root, "log", "-5", "--format=%H%x09%s", *limit, snapshot, "--", *paths).stdout
        changes[name] = [line.split("\t", 1) for line in log.splitlines()]
    return changes


def format_size(size):
    if size >= 1024**2:
        return f"{size / 1024**2:.1f} MiB"
    if size >= 1024:
        return f"{size / 1024:.1f} KiB"
    return f"{size} B"


def render_catalog(packages, changes, labels):
    print(f'<section id="packages" aria-labelledby="package-list-title">'
          f'<h2 class="h4 mb-3" id="package-list-title">{escape(labels.title)}</h2>')
    for package in packages:
        name = escape(package.name)
        size = format_size(package.download_size)
        print(f'<details class="card rpr-package mb-2" id="package-{name}">')
        print(f'<summary class="p-3">'
              f'<strong class="font-monospace text-break">{name}</strong>'
              f'<span class="small text-body-secondary ms-2">{escape(package.version)}</span>'
              f'<span class="small text-body-secondary ms-2" title="{escape(labels.download_size)}">{size}</span>'
              '</summary>')
        print('<div class="card-body px-3 pt-3 border-top">')
        if package.description:
            print(f"<p>{escape(package.description)}</p>")
        print(f"<pre>pacman -S rpr/{name}</pre>")
        print('<dl class="text-break">')
        depends = ", ".join(f"<code>{escape(item)}</code>" for item in package.depends) or "—"
        print(f"<dt>{escape(labels.dependencies)}</dt><dd>{depends}</dd>")
        if package.optional:
            optional = ", ".join(f"<code>{escape(item)}</code>" for item in package.optional)
            print(f"<dt>{escape(labels.optional_dependencies)}</dt><dd>{optional}</dd>")
        print("</dl>")
        print(f'<h3 class="h6">{escape(labels.changelog)}</h3>')
        history = changes.get(package.name)
        if history:
            print("<ul>")
            for commit, subject in history:
                print(f'<li><a href="{COMMIT_URL}{escape(commit)}"><code>{escape(commit[:12])}</code></a> '
                      f"{escape(subject)}</li>")
            print("</ul>")
        else:
            print(f"<p>{escape(labels.no_changes)}</p>")
        print("</div></details>")
    print("</section>")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("database", type=Path)
    parser.add_argument("source_commit")
    for label in ("title", "download-size", "dependencies", "optional-dependencies", "changelog", "no-changes"):
        parser.add_argument(f"--{label}", required=True)
    args = parser.parse_args()
    try:
        packages = read_packages(args.database)
        changes = package_changes(packages, ROOT, args.source_commit)
    except (KeyError, OSError, ValueError, tarfile.TarError, subprocess.CalledProcessError) as error:
        parser.exit(1, f"rpr-packages: {error}\n")
    render_catalog(packages, changes, args)


if __name__ == "__main__":
    main()
