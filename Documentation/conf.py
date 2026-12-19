"""Sphinx configuration for the ReliefOS manuals; no target build imports."""
from pathlib import Path
import posixpath
import re
from urllib.parse import quote
from sphinx.search import SearchLanguage

project = "ReliefOS"
copyright = "2021-2026, ReliefOS contributors"
author = "ReliefOS contributors"
release = next(line.split("=", 1)[1] for line in
               (Path(__file__).resolve().parents[1] / "configs/build-version").read_text().splitlines()
               if line.startswith("release_version="))
version = release
needs_sphinx = "5.3"
root_doc = "index"
source_suffix = {".rst": "restructuredtext"}
language = "zh_CN"
locale_dirs = ["locale"]
gettext_compact = False
extensions = []
nitpicky = True
exclude_patterns = ["_templates/**"]
html_theme = "alabaster"
html_theme_options = {"description": "ReliefOS 文档", "page_width": "1100px"}
templates_path = ["_templates"]
html_static_path = ["_static"]
html_css_files = ["manual.css", "interface.css"]
html_sidebars = {"**": ["about.html", "navigation.html", "relations.html", "searchbox.html"]}
html_copy_source = False
html_show_sourcelink = False
html_show_sphinx = False
html_use_index = True
smartquotes = False


class ChineseSearch(SearchLanguage):
    """Index Han characters and adjacent pairs with matching browser query tokens."""

    lang = "zh"
    language_name = "Chinese"
    han = r"[\u3400-\u4dbf\u4e00-\u9fff\uf900-\ufaff]"
    js_splitter_code = r"""
function splitQuery(query) {
    const words = [];
    const pattern = /(-?)([\u3400-\u4dbf\u4e00-\u9fff\uf900-\ufaff]+|[a-zA-Z0-9_]+)/g;
    for (const match of query.matchAll(pattern)) {
        const prefix = match[1];
        const token = match[2].toLowerCase();
        if (/^[\u3400-\u4dbf\u4e00-\u9fff\uf900-\ufaff]/.test(token) && token.length > 1) {
            for (let index = 0; index + 1 < token.length; index++) {
                words.push(prefix + token.slice(index, index + 2));
            }
        } else {
            words.push(prefix + token);
        }
    }
    return words;
}
"""

    def split(self, text):
        """Return matching Han character/pair and lowercase Latin index terms."""
        words = []
        for token in re.findall(self.han + r"+|[a-zA-Z0-9_]+", text):
            if re.fullmatch(self.han + "+", token):
                words.extend(token)
                words.extend(token[index:index + 2] for index in range(len(token) - 1))
            else:
                words.append(token.lower())
        return words


def _language_context(app, pagename, templatename, context, doctree):
    """Supply same-document language routes and localized interface labels."""
    languages = (("zh_CN", "zh-CN", "简体中文", ""),
                 ("en", "en", "English", "en/"),
                 ("ja", "ja", "日本語", "ja/"))
    current = next(item for item in languages if item[0] == app.config.language)
    page = pagename + app.builder.out_suffix
    directory = posixpath.dirname(current[3] + page) or "."
    context["language"] = current[1]
    context["theme_description"] = {
        "zh_CN": "ReliefOS 文档", "en": "ReliefOS Documentation", "ja": "ReliefOS ドキュメント",
    }[current[0]]
    context["manual_languages"] = [
        {"tag": tag, "name": name, "current": code == current[0],
         "href": quote(posixpath.relpath(prefix + page, directory))}
        for code, tag, name, prefix in languages
    ]
    context["manual_language_label"] = {
        "zh_CN": "语言", "en": "Language", "ja": "言語",
    }[current[0]]
    context["manual_search_label"] = {
        "zh_CN": "搜索文档", "en": "Search docs", "ja": "文書を検索",
    }[current[0]]
    context["manual_toc_label"] = {
        "zh_CN": "本页目录", "en": "On this page", "ja": "このページの目次",
    }[current[0]]
    context["manual_language_entry"] = pagename == "index" and current[0] == "zh_CN"


def setup(app):
    app.add_search_language(ChineseSearch)
    app.connect("html-page-context", _language_context)
