#!/usr/bin/env python3
"""Check local Markdown links, entry points and the public documentation boundary.

Scan inline links, images and reference definitions. Resolve Markdown
fragments against GitHub-style ATX headings, including duplicate titles.
"""

from __future__ import annotations

import re
import sys
from collections.abc import Iterable
from pathlib import Path
from urllib.parse import unquote, urlsplit

ROOT = Path(__file__).resolve().parents[1]
PUBLIC = {"tutorials", "how-to", "reference", "explanation"}
# Only project entry points are stable contracts. Each area owns its local navigation.
CHARTER = "docs/governance.md"
ROOT_DOCS = ("README.md", "CHANGELOG.md")
ROUTES = {
    ("README.md", CHARTER),
    (CHARTER, "docs/index.md"),
    (CHARTER, "docs/adr/index.md"),
    (CHARTER, "docs/dev/index.md"),
    ("docs/dev/index.md", "docs/dev/standards/README.md"),
} | {("docs/index.md", f"docs/{section}/index.md") for section in PUBLIC}
FENCE = re.compile(r"^ {0,3}(`{3,}|~{3,})(.*)")
CODE = re.compile(r"(?<!`)(`+)(?!`).*?(?<!`)\1(?!`)")
INLINE = re.compile(CODE.pattern + r"|<!--.*?(?:-->|$)")
LIST_ITEM = re.compile(r"^ {0,3}(?:[-+*]|[0-9]+[.)])\s+")
HEADING = re.compile(r"^ {0,3}#{1,6}\s+(.+)")
# A label may start on an earlier line. Definitions are checked at their source.
DESTINATION = re.compile(
    r"(?:\]\(|^ {0,3}\[[^\]\n]+\]:)[ \t]*(?:\n[ \t]*)?"
    r"(?:<([^>\n]+)>|((?:[^\s()]|\([^()\s]*\))+))",
    re.MULTILINE,
)


def prose(path: Path) -> str:
    """Blank code blocks and comments without changing source line numbers."""
    lines = path.read_text(encoding="utf-8").splitlines()
    fence = ""
    comment = False
    in_list = False
    for index, line in enumerate(lines):
        line = re.sub(r"^(?: {0,3}> ?)+", "", line)
        lines[index] = ""
        if comment:
            _, end, line = line.partition("-->")
            comment = not end
            if comment:
                continue
        if not fence and line and not line[0].isspace():
            in_list = bool(LIST_ITEM.match(line))
        match = FENCE.match(line.lstrip() if in_list else line)
        if fence:
            if match and match[1].startswith(fence) and not match[2].strip():
                fence = ""
            continue
        if match:
            fence = match[1]
            continue
        if not in_list and line.startswith(("    ", "\t")):
            continue
        # Comments can occur beside a real link. Literal markers in code
        # spans must not swallow subsequent paragraphs.
        parts = []
        start = 0
        for token in INLINE.finditer(line):
            if token[1] is None:
                parts.append(line[start:token.start()])
                start = token.end()
                comment = not token[0].endswith("-->")
        lines[index] = "".join(parts) + line[start:]
    return "\n".join(lines)


def headings(path: Path) -> set[str]:
    anchors = set()
    for line in prose(path).splitlines():
        match = HEADING.match(line)
        if not match:
            continue
        title = re.sub(r"\s+#+$", "", match[1].strip())
        title = re.sub(r"\[([^\]]+)\]\([^)]*\)", r"\1", title)
        base = re.sub(r"[^\w -]", "", title.lower()).replace(" ", "-")
        slug = base
        suffix = 0
        while slug in anchors:
            suffix += 1
            slug = f"{base}-{suffix}"
        anchors.add(slug)
    return anchors


def check_target(root: Path, source: Path, href: str, anchors: dict[Path, set[str]]) -> Path | None:
    url = urlsplit(href)
    if url.scheme == "file" or re.match(r"^[a-zA-Z]:", href):
        raise ValueError("expected a relative path within the repository")
    if url.scheme or url.netloc:
        return None

    path = unquote(url.path)
    if "\\" in path or re.match(r"^[a-zA-Z]:", path):
        raise ValueError("expected a relative path with forward slashes")
    target = (source.parent / path).resolve() if path else source
    if Path(path).is_absolute() or not target.is_relative_to(root):
        raise ValueError("expected a relative path within the repository")
    parts = source.relative_to(root).parts
    if parts[0] == "docs" and parts[1] in PUBLIC and target.is_relative_to(root / "docs/dev"):
        raise ValueError("public documentation must not link to docs/dev")
    if target.parent == root and target.suffix.lower() == ".md" and target.name not in ROOT_DOCS:
        raise ValueError("outside project documentation")
    if not target.exists():
        raise ValueError("missing target")
    if url.fragment and target.suffix == ".md":
        if target not in anchors:
            anchors[target] = headings(target)
        if unquote(url.fragment) not in anchors[target]:
            raise ValueError("missing heading")
    return target


def is_navigation(text: str, match: re.Match[str]) -> bool:
    """Images and unused reference definitions provide no route for readers."""
    if match[0].startswith("]("):
        label = text.rfind("[", 0, match.start())
        return label >= 0 and (label == 0 or text[label - 1] != "!")
    label = re.escape(match[0].split("]:", 1)[0].strip() + "]")
    return bool(re.search(rf"(?<![!\]])(?:\[[^\]]*\])?{label}(?!:)", text, re.I))


def check_links(root: Path, routes: Iterable[tuple[str, str]] = ()) -> list[str]:
    root = root.resolve()
    missing = set(routes)
    errors = []
    anchors = {}
    patterns = (*ROOT_DOCS, "docs/**/*.md", "examples/**/*.md", "tools/**/*.md")
    for source in sorted(path for pattern in patterns for path in root.glob(pattern)):
        name = source.relative_to(root).as_posix()
        text = CODE.sub("", prose(source))
        for match in DESTINATION.finditer(text):
            href = match[1] or match[2]
            try:
                target = check_target(root, source, href, anchors)
                if target is not None and missing:
                    route = name, target.relative_to(root).as_posix()
                    if route in missing and is_navigation(text, match):
                        missing.remove(route)
            except (OSError, ValueError, RuntimeError) as exc:
                number = text.count("\n", 0, match.start()) + 1
                errors.append(f"{name}:{number}: {href}: {exc}")
    for source, target in sorted(missing):
        errors.append(f"{source}: missing entry point link to {target}")
    return errors


if __name__ == "__main__":
    problems = check_links(ROOT, ROUTES)
    if problems:
        print("\n".join(problems), file=sys.stderr)
        sys.exit(1)
    print("Local documentation links, entry points and audience boundaries verified.")
