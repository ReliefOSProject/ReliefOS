#!/usr/bin/env python3
"""Check GitHub Issue Forms and their field identifiers."""

from pathlib import Path
import re
import sys

import yaml


class FormLoader(yaml.SafeLoader):
    def construct_mapping(self, node, deep=False):
        keys = [self.construct_object(key, deep=deep) for key, _ in node.value]
        if len(set(keys)) != len(keys):
            raise ValueError(f"duplicate YAML key at line {node.start_mark.line + 1}")
        return super().construct_mapping(node, deep=deep)


def load(path):
    with path.open(encoding="utf-8") as stream:
        return yaml.load(stream, Loader=FormLoader)


def check_form(path):
    form = load(path)
    for key in ("name", "description", "title"):
        if not isinstance(form[key], str) or not form[key].strip():
            raise ValueError(f"{key} must be nonempty text")
    fields = set()
    for item in form["body"]:
        kind = item["type"]
        attrs = item["attributes"]
        if kind == "markdown":
            if not attrs["value"].strip():
                raise ValueError("empty markdown block")
            continue
        if kind not in {"input", "textarea", "dropdown", "checkboxes"}:
            raise ValueError(f"unsupported field type {kind!r}")
        field = item["id"]
        if not re.fullmatch(r"[A-Za-z0-9_-]+", field) or field in fields:
            raise ValueError(f"invalid or repeated field id {field!r}")
        fields.add(field)
        if not attrs["label"].strip():
            raise ValueError(f"{field}: empty label")
        if "required" in item.get("validations", {}) and type(item["validations"]["required"]) is not bool:
            raise ValueError(f"{field}: required must be a YAML boolean")
        if kind == "dropdown" and (not attrs["options"] or len(set(attrs["options"])) != len(attrs["options"])):
            raise ValueError(f"{field}: dropdown options must be nonempty and distinct")
    if not fields:
        raise ValueError("form contains no input fields")


def check_config(path):
    config = load(path)
    if type(config["blank_issues_enabled"]) is not bool:
        raise ValueError("blank_issues_enabled must be a YAML boolean")
    for link in config["contact_links"]:
        for key in ("name", "url", "about"):
            if not isinstance(link[key], str) or not link[key].strip():
                raise ValueError(f"contact_links: {key} must be nonempty text")
        if not re.fullmatch(r"https://[^/\s]+(?:/\S*)?", link["url"]):
            raise ValueError("contact_links: expected an HTTPS URL")


def main():
    directory = Path(".github/ISSUE_TEMPLATE")
    config = directory / "config.yml"
    forms = sorted(path for path in directory.iterdir()
                   if path.suffix in {".yml", ".yaml"} and path != config)
    if not forms:
        sys.exit("No GitHub Issue Forms found")
    for path in [config, *forms]:
        try:
            if path == config:
                check_config(path)
            else:
                check_form(path)
        except (OSError, ValueError, KeyError, TypeError, AttributeError, yaml.YAMLError) as error:
            sys.exit(f"{path}: {error}")
    print(f"Checked {len(forms)} GitHub Issue Forms and contact links")


if __name__ == "__main__":
    main()
