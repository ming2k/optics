"""Render a single dated changelog entry for a stable GitHub release."""

import re
import sys
from datetime import date


def render(changelog, tag, repository):
    if not re.fullmatch(r"v(?:0|[1-9][0-9]*)(?:\.(?:0|[1-9][0-9]*)){2}", tag):
        raise ValueError(f"Invalid stable release tag: {tag}")
    heading = f"## [{tag[1:]}]"
    sections = re.split(r"(?m)(?=^## )", changelog)
    matches = [section for section in sections if section.startswith(heading)]
    if len(matches) != 1:
        raise ValueError(f"Expected one changelog entry for {tag}")
    title, _, body = matches[0].partition("\n")
    stamp = title.removeprefix(heading + " - ")
    if date.fromisoformat(stamp).isoformat() != stamp or not body.strip():
        raise ValueError(f"Missing release date or notes for {tag}")
    # GitHub releases have no repository-relative Markdown base.
    return re.sub(r"\]\((?=[A-Za-z0-9_.-]+(?:/|\)))",
                  f"]({repository}/blob/{tag}/", body.strip())


if __name__ == "__main__":
    print(render(sys.stdin.read(), *sys.argv[1:]))
