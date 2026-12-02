#!/usr/bin/env python3
"""Exercise translated Pages against the pacman repository layout."""
import hashlib
from html.parser import HTMLParser
from pathlib import Path
import shutil
import subprocess
import tempfile
import unittest
from urllib.parse import urljoin, urlsplit

ROOT = Path(__file__).resolve().parents[2]
SCRIPTS = ROOT / "tools/build"
LANGUAGES = {"zh-CN": "", "en": "en/", "ja": "ja/"}
PAGES = ("index.html", "download/index.html", "rpr/index.html")
REPOSITORY_FILES = ("rpr.gpg", "rpr.db", "rpr.db.sig", "rpr.files", "rpr.files.sig", "SHA256SUMS")
FINGERPRINT = "0123456789ABCDEF0123456789ABCDEF01234567"


class Page(HTMLParser):
    def __init__(self, path):
        super().__init__(convert_charrefs=True)
        self.language = None
        self.nav = ""
        self.anchors = []
        self.alternates = {}
        self.text = []
        self.feed(path.read_text())

    def handle_starttag(self, tag, attrs):
        attrs = dict(attrs)
        if tag == "html":
            self.language = attrs.get("lang")
        elif tag == "nav":
            self.nav = attrs.get("class", "")
        elif tag == "a":
            self.anchors.append((self.nav, attrs))
        elif tag == "link" and attrs.get("rel") == "alternate":
            language = attrs.get("hreflang")
            if language in self.alternates:
                raise AssertionError(f"duplicate alternate for {language}")
            self.alternates[language] = attrs.get("href")

    def handle_endtag(self, tag):
        if tag == "nav":
            self.nav = ""

    def handle_data(self, data):
        self.text.append(data)


class SiteI18n(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.temporary = tempfile.TemporaryDirectory(prefix="reliefos site i18n ")
        cls.addClassCleanup(cls.temporary.cleanup)
        cls.site = Path(cls.temporary.name) / "nested mount/ReliefOS"
        for directory in ("rpr", "download", "css"):
            (cls.site / directory).mkdir(parents=True)
        for name in REPOSITORY_FILES:
            (cls.site / "rpr" / name).write_bytes((name + " fixture\n").encode())
        shutil.copyfile(ROOT / "resources/pages/css/reliefos.css", cls.site / "css/reliefos.css")
        cls.iso = cls.site / "download/reliefos-installer.iso"
        cls.iso.write_bytes(b"installer fixture\n")
        build = cls.site.parent / "build_info.h"
        build.write_text('#define RELIEFOS_KERNEL_VERSION "5.1.2"\n')
        cls.before = {name: (cls.site / "rpr" / name).read_bytes() for name in REPOSITORY_FILES}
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
                    switches = [attrs for nav, attrs in page.anchors if nav == "languages"]
                    self.assertEqual(len(switches), len(LANGUAGES))
                    for other, other_prefix in LANGUAGES.items():
                        self.assertEqual(self.resolve(current, page.alternates[other]), other_prefix + logical)
                        switch, = [attrs for attrs in switches if attrs["hreflang"] == other]
                        self.assertEqual(self.resolve(current, switch["href"]), other_prefix + logical)
                        self.assertEqual(switch.get("aria-current"), "page" if other == language else None)
                    self.assertEqual(self.resolve(current, page.alternates["x-default"]), logical)
                    navigation = [attrs for nav, attrs in page.anchors if nav == "site"]
                    self.assertEqual([self.resolve(current, item["href"]) for item in navigation],
                                     [prefix + "index.html", prefix + "download/index.html",
                                      prefix + "rpr/index.html", f"docs/{prefix}index.html"])
                    if logical == "rpr/index.html":
                        links = [self.resolve(current, item["href"]) for nav, item in page.anchors
                                 if nav == "" and not item["href"].startswith("https:")]
                        for member in REPOSITORY_FILES:
                            self.assertIn("rpr/" + member, links)
                        self.assertIn(FINGERPRINT, "".join(page.text))
                        self.assertIn("pacman -Syu", "".join(page.text))
                    if logical == "download/index.html":
                        self.assertIn(hashlib.sha256(self.iso.read_bytes()).hexdigest(), "".join(page.text))

    def test_generators_preserve_repository_and_download_checksum(self):
        for name, contents in self.before.items():
            self.assertEqual((self.site / "rpr" / name).read_bytes(), contents)
        checksum = hashlib.sha256(self.iso.read_bytes()).hexdigest()
        self.assertEqual((self.site / "download/SHA256SUMS").read_text(),
                         checksum + "  reliefos-installer.iso\n")


if __name__ == "__main__":
    unittest.main()
