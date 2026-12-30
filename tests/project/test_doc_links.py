"""Check local Markdown links, entry points and the public documentation boundary.

Scan inline links, images and reference definitions. Resolve Markdown
fragments against GitHub-style ATX headings, including duplicate titles.
"""

from __future__ import annotations

import re
import unittest
from collections.abc import Iterable
from pathlib import Path
from tempfile import TemporaryDirectory
from urllib.parse import unquote, urlsplit

ROOT = Path(__file__).resolve().parents[2]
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
    patterns = (*ROOT_DOCS, "docs/**/*.md", "examples/**/*.md", "tools/**/*.md",
                "crates/*/README.md")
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


class RepositoryLinks(unittest.TestCase):
    def test_documentation(self):
        errors = check_links(ROOT, ROUTES)
        if errors:
            self.fail("\n".join(errors))


class LinkChecker(unittest.TestCase):
    def setUp(self):
        temp = TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.root = Path(temp.name).resolve()

    def write(self, name, content=""):
        path = self.root / name
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text(content, encoding="utf-8")

    def test_relative_links_and_heading_slugs(self):
        self.write("docs/adr/design notes.md", "# `One_two` — Three!\n## API\n## API\n")
        self.write("docs/assets/scene(2).png")
        self.write("docs/explanation/topic.md", """\
# Overview
[Here](#overview) and [details](<../adr/design notes.md#one_two--three>).
[Read the
decision](../adr/design%20notes.md?plain=1#api-1 "Duplicate heading").
![Scene](../assets/scene(2).png)
[Sources][adr] and [external](https://example.org/#unverified).
[adr]: ../adr/
""")
        self.assertEqual(check_links(self.root), [])

    def test_portable_paths_only(self):
        self.write("docs/topic.md", r"""[Drive](C:/tmp/guide.md)
[Local](file:///home/user/guide.md)
[Backslash](..\README.md)
[Encoded](..%5CREADME.md)
""")
        self.assertEqual(len(check_links(self.root)), 4)

    def test_required_routes_ignore_labels_and_unrelated_pages(self):
        self.write("docs/governance.md", "## Decisions")
        self.write("docs/topic.md", "[Policy](governance.md)")
        self.write("README.md", "[Current policy](docs/./governance.md#decisions)")
        self.write("CHANGELOG.md", "[Start][policy]\n\n[policy]: docs/governance.md")
        routes = {("README.md", CHARTER), ("CHANGELOG.md", CHARTER)}
        self.assertEqual(check_links(self.root, routes), [])
        for content in (
            "",
            "`[Start](docs/governance.md)`",
            "<!-- [Start](docs/governance.md) -->",
            "![Start](docs/governance.md)",
            "[policy]: docs/governance.md",
            "[Index](docs/topic.md)",
        ):
            with self.subTest(content=content):
                self.write("CHANGELOG.md", content)
                self.assertEqual(check_links(self.root, routes), [
                    "CHANGELOG.md: missing entry point link to docs/governance.md"
                ])

    def test_root_scan_is_limited_to_project_documents(self):
        self.write("NOTES.md", "[Private](missing.md)")
        self.write("CHANGELOG.md", "[Release](docs/missing.md)")
        self.write("README.md", "[Reference](NOTES.md#section)")
        self.assertEqual(check_links(self.root), [
            "CHANGELOG.md:1: docs/missing.md: missing target",
            "README.md:1: NOTES.md#section: outside project documentation",
        ])

    def test_list_continuations_and_inline_comments(self):
        self.write("docs/dev/guide.md")
        self.write("docs/tutorials/topic.md", """\
Ignore <!-- [retired](old.md) --> and `<!--`.
1. A list item
    [Internal](../dev/guide.md)

See <!-- hidden
[bad](old.md)
--> [other](gone.md).
""")
        errors = check_links(self.root)
        self.assertEqual(len(errors), 2)
        self.assertIn("topic.md:3: ../dev/guide.md: public", errors[0])
        self.assertIn("topic.md:7: gone.md: missing target", errors[1])

    def test_missing_files_and_anchors_at_source_lines(self):
        self.write("tools/README.md", "# Tools\n[Go](#gone) ![Image](missing.png)\n")
        self.write("examples/showcase/README.md", "[Ref][guide]\n[guide]: missing.md\n")
        self.write("README.md", "[Outside](../other-repo.md)\n")
        errors = check_links(self.root)
        self.assertEqual(len(errors), 4)
        for issue in (
            "README.md:2: #gone: missing heading",
            "missing.png: missing target",
            "README.md:2: missing.md: missing target",
            "other-repo.md: expected",
        ):
            self.assertTrue(any(issue in error for error in errors), errors)

    def test_normalized_public_destinations(self):
        self.write("docs/dev/internal.md")
        self.write("docs/dev/guide.md", "[Details](internal.md)")
        self.write("docs/index.md", "[Contributor guide](dev/guide.md)")
        for section in ("tutorials", "how-to", "reference", "explanation"):
            with self.subTest(section=section):
                page = f"docs/{section}/nested/topic.md"
                self.write(page, """\
[Private][p] [Folder](
  ../../dev/)
[p]:
  ../../adr/../%64ev/internal.md?view=1
""")
                errors = check_links(self.root)
                self.assertEqual(len(errors), 2)
                for error in errors:
                    self.assertIn("must not link to docs/dev", error)
                self.write(page, "[Allowed](../../index.md)")
        self.assertEqual(check_links(self.root), [])

    def test_skip_code_and_reject_headings_inside_it(self):
        self.write("docs/topic.md", """\
``a ` [link](missing.md)`` and `[other](missing.md)`

    [example](missing.md)

> ````md
> ```
> # Fake
> [snippet](missing.md)
> ````
<!--
[old page](missing.md)
-->
~~~
[ref]: missing.md
~~~
[Check](#fake)
""")
        errors = check_links(self.root)
        self.assertEqual(len(errors), 1)
        self.assertIn("#fake: missing heading", errors[0])


if __name__ == "__main__":
    unittest.main()
