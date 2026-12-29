#!/usr/bin/env python3
"""Exercise translated Pages against the pacman repository layout."""
import hashlib
from html.parser import HTMLParser
import io
import os
from pathlib import Path
import runpy
import shutil
import subprocess
import tarfile
import tempfile
import unittest
from urllib.parse import urljoin, urlsplit

ROOT = Path(__file__).resolve().parents[2]
SCRIPTS = ROOT / "tools/build"
LANGUAGES = {"zh-CN": "", "en": "en/", "ja": "ja/"}
PAGES = ("index.html", "download/index.html", "rpr/index.html")
REPOSITORY_FILES = ("rpr.gpg", "rpr.db", "rpr.db.sig", "rpr.files", "rpr.files.sig", "SHA256SUMS")
FINGERPRINT = "0123456789ABCDEF0123456789ABCDEF01234567"


def write_database(path):
    with tarfile.open(path, "w:gz") as archive:
        for name, size, extra in (
            ("reliefos-packages", 1048576,
             "%DESC%\nPackage manager <desktop>\n\n%DEPENDS%\nlibreliefos>=5.3.4\n\n%OPTDEPENDS%\nparu: install from AUR\n\n"),
            ("libreliefos", 8192, ""),
        ):
            metadata = (f"%NAME%\n{name}\n\n%VERSION%\n5.3.4-1.42\n\n%CSIZE%\n{size}\n\n"
                        f"%BUILDDATE%\n1700000000\n\n{extra}").encode()
            entry = tarfile.TarInfo(f"{name}-5.3.4-1.42/desc")
            entry.size = len(metadata)
            archive.addfile(entry, io.BytesIO(metadata))


class Page(HTMLParser):
    def __init__(self, path):
        super().__init__(convert_charrefs=True)
        self.language = None
        self.nav = ()
        self.anchors = []
        self.alternates = {}
        self.assets = []
        self.tables = []
        self.toggles = []
        self.ids = {}
        self.text = []
        self.feed(path.read_text())

    def handle_starttag(self, tag, attrs):
        attrs = dict(attrs)
        if "id" in attrs:
            self.ids[attrs["id"]] = attrs
        if tag == "button" and attrs.get("data-bs-toggle") == "collapse":
            self.toggles.append(attrs)
        if tag == "html":
            self.language = attrs.get("lang")
        elif tag == "nav":
            self.nav = attrs.get("class", "").split()
        elif tag == "a":
            self.anchors.append((self.nav, attrs))
        elif tag == "link" and attrs.get("rel") == "alternate":
            language = attrs.get("hreflang")
            if language in self.alternates:
                raise AssertionError(f"duplicate alternate for {language}")
            self.alternates[language] = attrs.get("href")
        elif tag == "script":
            self.assets.append(attrs.get("src"))
        elif tag == "link" and attrs.get("rel") in {"stylesheet", "icon"}:
            self.assets.append(attrs.get("href"))
        elif tag == "table":
            self.tables.append(attrs.get("class", "").split())

    def handle_endtag(self, tag):
        if tag == "nav":
            self.nav = ()

    def handle_data(self, data):
        self.text.append(data)


class SiteI18n(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.temporary = tempfile.TemporaryDirectory(prefix="reliefos site i18n ")
        cls.addClassCleanup(cls.temporary.cleanup)
        cls.site = Path(cls.temporary.name) / "nested mount/ReliefOS"
        for directory in ("rpr", "download"):
            (cls.site / directory).mkdir(parents=True)
        for name in REPOSITORY_FILES:
            (cls.site / "rpr" / name).write_bytes((name + " fixture\n").encode())
        write_database(cls.site / "rpr/rpr.db")
        cls.source_commit = subprocess.check_output(["git", "rev-parse", "HEAD"], cwd=ROOT, text=True).strip()
        (cls.site / "rpr/source-commit").write_text(cls.source_commit + "\n")
        subprocess.run(["sh", "-c", '. "$1"; site_install_assets "$2" "$3"', "site-assets",
                        SCRIPTS / "site-common.sh", ROOT, cls.site / "docs/assets"], check=True)
        cls.iso = cls.site / "download/reliefos-installer.iso"
        cls.iso.write_bytes(b"installer fixture\n")
        build = cls.site.parent / "build_info.h"
        build.write_text('#define RELIEFOS_KERNEL_VERSION "5.1.2"\n')
        cls.before = {name: (cls.site / "rpr" / name).read_bytes()
                      for name in (*REPOSITORY_FILES, "source-commit")}
        for script, args in (("home-page.sh", (build, cls.site)),
                             ("download-page.sh", (cls.iso, build, cls.site)),
                             ("rpr-index.sh", (cls.site, FINGERPRINT))):
            subprocess.run(["sh", str(SCRIPTS / script), *map(str, args)], check=True)

    def resolve(self, current, href):
        self.assertFalse(href.startswith("/"), href)
        url = urlsplit(urljoin("https://example.test/project/ReliefOS/" + current, href))
        self.assertEqual(url.netloc, "example.test")
        self.assertTrue(url.path.startswith("/project/ReliefOS/"), href)
        return url.path.removeprefix("/project/ReliefOS/")

    def test_routes_language_navigation_and_shared_artifacts(self):
        for language, prefix in LANGUAGES.items():
            for logical in PAGES:
                with self.subTest(language=language, page=logical):
                    current = prefix + logical
                    page = Page(self.site / current)
                    self.assertEqual(page.language, language)
                    self.assertEqual(set(page.alternates), {*LANGUAGES, "x-default"})
                    switches = [attrs for nav, attrs in page.anchors if "languages" in nav]
                    self.assertEqual(len(switches), len(LANGUAGES))
                    for other, other_prefix in LANGUAGES.items():
                        self.assertEqual(self.resolve(current, page.alternates[other]), other_prefix + logical)
                        switch, = [attrs for attrs in switches if attrs["hreflang"] == other]
                        self.assertEqual(self.resolve(current, switch["href"]), other_prefix + logical)
                        self.assertEqual(switch.get("aria-current"), "page" if other == language else None)
                    self.assertEqual(self.resolve(current, page.alternates["x-default"]), logical)
                    navigation = [attrs for nav, attrs in page.anchors if "navbar-nav" in nav]
                    self.assertEqual([self.resolve(current, item["href"]) for item in navigation],
                                     [prefix + "index.html", prefix + "download/index.html",
                                      prefix + "rpr/index.html", f"docs/{prefix}index.html"])
                    if logical == "rpr/index.html":
                        links = [self.resolve(current, item["href"]) for nav, item in page.anchors
                                 if not nav and not item["href"].startswith(("https:", "#"))]
                        for member in REPOSITORY_FILES:
                            self.assertIn("rpr/" + member, links)
                        self.assertIn(FINGERPRINT, "".join(page.text))
                        self.assertIn("pacman -Syu", "".join(page.text))
                    if logical == "download/index.html":
                        self.assertIn(hashlib.sha256(self.iso.read_bytes()).hexdigest(), "".join(page.text))
                        download, = [item["href"] for _, item in page.anchors
                                     if item["href"].endswith("/reliefos-installer.iso")
                                     or item["href"] == "reliefos-installer.iso"]
                        self.assertEqual(self.resolve(current, download), "download/reliefos-installer.iso")

    def test_generators_preserve_repository_and_download_checksum(self):
        for name, contents in self.before.items():
            self.assertEqual((self.site / "rpr" / name).read_bytes(), contents)
        checksum = hashlib.sha256(self.iso.read_bytes()).hexdigest()
        self.assertEqual((self.site / "download/SHA256SUMS").read_text(),
                         checksum + "  reliefos-installer.iso\n")

    def test_interaction_assets_use_relative_routes_in_every_language(self):
        for prefix in LANGUAGES.values():
            for logical in PAGES:
                current = prefix + logical
                page = Page(self.site / current)
                with self.subTest(page=current):
                    self.assertEqual([self.resolve(current, item) for item in page.assets],
                                     [f"docs/assets/{asset}" for asset in
                                      ("logo.png", "bootstrap.min.css", "bootstrap.min.js", "interface.js")])
                    for asset in page.assets:
                        self.assertTrue((self.site / self.resolve(current, asset)).is_file())

    def test_navbar_uses_bootstrap_collapse_with_localized_accessibility(self):
        labels = {"zh-CN": "展开或收起导航菜单", "en": "Toggle navigation", "ja": "ナビゲーションの切り替え"}
        for language, prefix in LANGUAGES.items():
            for logical in PAGES:
                with self.subTest(language=language, page=logical):
                    page = Page(self.site / (prefix + logical))
                    toggle, = page.toggles
                    self.assertEqual(toggle["type"], "button")
                    self.assertEqual(toggle["aria-label"], labels[language])
                    self.assertEqual(toggle["aria-expanded"], "false")
                    self.assertEqual(toggle["data-bs-target"], "#" + toggle["aria-controls"])
                    self.assertIn("hidden", toggle)
                    menu = page.ids[toggle["aria-controls"]]
                    self.assertIn("navbar-collapse", menu["class"].split())
                    self.assertNotIn("collapse", menu["class"].split())

    def test_download_configurations_and_installation_guidance(self):
        captions = {
            "zh-CN": ("电脑的最低配置", "电脑的推荐配置"),
            "en": ("Minimum computer configuration", "Recommended computer configuration"),
            "ja": ("コンピューターの最小構成", "コンピューターの推奨構成"),
        }
        for language, prefix in LANGUAGES.items():
            current = prefix + "download/index.html"
            path = self.site / current
            html = path.read_text()
            page = Page(path)
            with self.subTest(language=language):
                self.assertEqual(sum("requirements" in classes for classes in page.tables), 2)
                self.assertEqual(html.count('<th scope="col">'), 4)
                self.assertEqual(html.count('<th scope="row">'), 12)
                for caption in captions[language]:
                    self.assertIn(f">{caption}</caption>", html)
                for value in ("4 GiB", "8 GiB", "32 GiB", "800 × 600", "1280 × 720",
                              "x86_64", "IceWM", "Secure Boot", "Ventoy", "512",
                              "WPA2/WPA3", "sudo pacman -Syu"):
                    self.assertIn(value, "".join(page.text))
                links = [self.resolve(current, anchor["href"])
                         for nav, anchor in page.anchors if not nav and not anchor["href"].startswith(("https:", "#"))]
                for document in ("installation", "limitations", "network-controller"):
                    self.assertIn(f"docs/reliefos/{prefix}admin-guide/{document}.html", links)
                    self.assertTrue((ROOT / f"Documentation/admin-guide/{document}.rst").is_file())

    def test_rpr_links_the_snapshot_commit_in_all_languages(self):
        for prefix in LANGUAGES.values():
            page = Page(self.site / prefix / "rpr/index.html")
            self.assertIn(self.source_commit[:12], page.text)
            self.assertIn("https://github.com/ReliefOSProject/ReliefOS/commit/" + self.source_commit,
                          [anchor["href"] for _, anchor in page.anchors])

    def test_rpr_does_not_guess_an_older_snapshot_commit(self):
        with tempfile.TemporaryDirectory() as directory:
            (Path(directory) / "rpr").mkdir()
            shutil.copyfile(self.site / "rpr/rpr.db", Path(directory) / "rpr/rpr.db")
            subprocess.run(["sh", str(SCRIPTS / "rpr-index.sh"), directory, FINGERPRINT], check=True)
            page = Page(Path(directory) / "en/rpr/index.html")
            self.assertIn("Not recorded", "".join(page.text))
            self.assertFalse(any("/commit/" in anchor["href"] for _, anchor in page.anchors))

    def test_catalog_describes_packages_in_all_languages(self):
        headings = {"zh-CN": "近期更新日志", "en": "Recent source changes", "ja": "最近のソース変更"}
        for language, prefix in LANGUAGES.items():
            html = (self.site / prefix / "rpr/index.html").read_text()
            with self.subTest(language=language):
                self.assertLess(html.index('id="package-libreliefos"'), html.index('id="package-reliefos-packages"'))
                for entry in ("5.3.4-1.42", "1.0 MiB", "8.0 KiB", headings[language],
                              "Package manager &lt;desktop&gt;", "libreliefos&gt;=5.3.4",
                              "paru: install from AUR", "pacman -S rpr/reliefos-packages"):
                    self.assertIn(entry, html)

    def test_changelog_respects_the_package_sources_and_build_date(self):
        scripts = runpy.run_path(str(SCRIPTS / "rpr-packages.py"))
        packages = scripts["read_packages"](self.site / "rpr/rpr.db")
        with tempfile.TemporaryDirectory() as directory:
            source = Path(directory)
            manifest = source / "tools/build/arch-applications.list"
            manifest.parent.mkdir(parents=True)
            manifest.write_text("reliefpackages reliefos-packages desktop\n")
            app = source / "userland/apps/reliefpackages/README"
            app.parent.mkdir(parents=True)
            unrelated = source / "unrelated.txt"

            def git(*arguments, time=1700000000):
                return subprocess.check_output(
                    ["git", "-C", source, "-c", "user.name=RPR Test", "-c", "user.email=rpr@example.invalid", *arguments],
                    env={**os.environ, "GIT_AUTHOR_DATE": f"{time} +0000", "GIT_COMMITTER_DATE": f"{time} +0000"},
                    text=True,
                ).strip()

            git("init", "-q")
            app.write_text("initial\n")
            git("add", ".")
            git("commit", "-qm", "First package update")
            published = git("rev-parse", "HEAD")
            unrelated.write_text("unrelated\n")
            git("add", ".")
            git("commit", "-qm", "Unrelated change")
            app.write_text("future update\n")
            git("add", ".")
            git("commit", "-qm", "Future package update", time=1700000001)
            changes = scripts["package_changes"](packages, source, git("rev-parse", "HEAD"))
        self.assertEqual(changes["reliefos-packages"], [[published, "First package update"]])


if __name__ == "__main__":
    unittest.main()
